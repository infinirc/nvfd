// SPDX-License-Identifier: GPL-2.0-only
/*
 * hwmon driver for the two fans of the NVIDIA DGX Spark (GB10).
 *
 * The embedded controller (EC) runs the fans in five duty steps and picks one
 * from the SoC temperature that the firmware reports to it every three seconds.
 * EC 3.13.7 takes no duty or RPM setting, so this driver asks for a step by
 * reporting the temperature that selects it.
 *
 * A report is never below the hottest ACPI thermal zone, so the fans never run
 * below the EC's own curve for the current temperature. When this driver stops
 * reporting, the next report from the firmware puts the EC back on that curve.
 *
 * The EC protocol was worked out by spark_chill (GPL-2.0):
 * https://github.com/darshwizard/spark_chill
 */
#include <linux/acpi.h>
#include <linux/arm_ffa.h>
#include <linux/delay.h>
#include <linux/dmi.h>
#include <linux/hwmon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/unaligned.h>
#include <linux/uuid.h>
#include <linux/workqueue.h>

#define DRV_NAME		"spark_ec_fan"

#define EC_OP_WRITE_BYTE	9
#define EC_OP_WRITE		11
#define EC_OP_READ		12

#define EC_STATUS		0x06000504	/* a write here rings the doorbell */
#define EC_STATUS_BUSY		0x03
#define EC_FANS			0x06000704
#define EC_VERSION		0x06000760
#define EC_MAILBOX		0x06000800

#define EC_MSG_SOC_TEMP		0x10
#define EC_MSG_LEN		8

#define TICK			(HZ / 2)
#define TICKS_PER_CHECK		4

#define EC_TEMP(celsius)	(2730 + 10 * (celsius))	/* decikelvin, as the EC rounds it */

struct spark_step {
	int duty;
	int temp;
};

static const struct spark_step steps[] = {
	{  30, 0 },			/* idle, the EC follows its own curve */
	{  40, EC_TEMP(83) },
	{  54, EC_TEMP(91) },
	{  75, EC_TEMP(97) },
	{ 100, EC_TEMP(101) },
};

static const u8 supported_ec[3] = { 3, 13, 7 };

static const uuid_t ec_service = UUID_INIT(0x884a63a0, 0x3285, 0x4120, 0x83, 0xaa,
					   0xee, 0xc0, 0x08, 0xa0, 0xa5, 0x46);

struct spark_fan {
	struct device *dev;
	struct ffa_device *ec;
	struct mutex lock;		/* serializes EC messages and guards the fields below */
	struct delayed_work work;
	bool manual;
	bool reported;			/* the EC got the last report */
	int step;			/* step the EC is kept on, 0 to leave it alone */
	bool dip;
	int last_duty;
	unsigned int ticks;
	int failures;
	int nzones;
	acpi_handle zones[16];
};

struct spark_fan_state {
	int rpm[2];
	int duty;
};

union ec_msg {
	struct ffa_send_direct_data2 ffa;
	u8 b[sizeof(struct ffa_send_direct_data2)];
};

static int spark_call(struct spark_fan *sf, const union ec_msg *req, union ec_msg *rsp)
{
	int i, ret = -EBUSY;

	for (i = 0; i < 6 && (ret == -EBUSY || ret == -EAGAIN); i++) {
		if (i)
			usleep_range(3000, 6000);
		*rsp = *req;
		ret = sf->ec->ops->msg_ops->sync_send_receive2(sf->ec, &rsp->ffa);
	}
	return ret;
}

static int spark_read(struct spark_fan *sf, u32 addr, void *buf, u32 len)
{
	union ec_msg req = { .b = { EC_OP_READ } }, rsp;
	int ret;

	put_unaligned_le32(addr, req.b + 1);
	put_unaligned_le32(len, req.b + 5);
	ret = spark_call(sf, &req, &rsp);
	if (!ret)
		memcpy(buf, rsp.b, len);
	return ret;
}

static int spark_write_mailbox(struct spark_fan *sf, const u8 *msg)
{
	union ec_msg req = { .b = { EC_OP_WRITE } }, rsp;

	put_unaligned_le32(EC_MAILBOX, req.b + 1);
	put_unaligned_le32(EC_MSG_LEN, req.b + 5);
	memcpy(req.b + 9, msg, EC_MSG_LEN);
	return spark_call(sf, &req, &rsp);
}

static int spark_ring_doorbell(struct spark_fan *sf)
{
	union ec_msg req = { .b = { EC_OP_WRITE_BYTE } }, rsp;

	put_unaligned_le32(EC_STATUS, req.b + 1);
	req.b[5] = EC_MSG_SOC_TEMP;
	return spark_call(sf, &req, &rsp);
}

/* 0 if the mailbox holds @msg, -EAGAIN if the firmware has replaced it. */
static int spark_check_mailbox(struct spark_fan *sf, const u8 *msg)
{
	u8 now[EC_MSG_LEN];
	int ret = spark_read(sf, EC_MAILBOX, now, sizeof(now));

	if (!ret && memcmp(now, msg, sizeof(now)))
		ret = -EAGAIN;
	return ret;
}

static int spark_send(struct spark_fan *sf, const u8 *msg)
{
	u8 status;
	int ret;

	ret = spark_read(sf, EC_STATUS, &status, 1);
	if (!ret && (status & EC_STATUS_BUSY))
		ret = -EBUSY;
	if (!ret)
		ret = spark_write_mailbox(sf, msg);
	if (!ret)
		ret = spark_check_mailbox(sf, msg);
	if (!ret)
		ret = spark_ring_doorbell(sf);
	/*
	 * The mailbox is shared with the firmware and the EC does not look at the
	 * message type, so a message that got in before the doorbell was taken as
	 * a temperature and has to be corrected right away.
	 */
	if (!ret)
		ret = spark_check_mailbox(sf, msg);
	return ret;
}

static int spark_report(struct spark_fan *sf, int temp)
{
	u8 msg[EC_MSG_LEN] = { EC_MSG_SOC_TEMP };
	int i, ret;

	put_unaligned_le32(temp, msg + 4);

	/* Still there means nobody has reported anything else since. */
	ret = sf->reported ? spark_check_mailbox(sf, msg) : -EAGAIN;
	for (i = 0; i < 20 && (ret == -EAGAIN || ret == -EBUSY); i++) {
		if (ret == -EBUSY)
			usleep_range(5000, 10000);
		ret = spark_send(sf, msg);
	}
	sf->reported = !ret;
	return ret;
}

/* Hottest zone in decikelvin. Fails unless every zone can be read. */
static int spark_hottest(struct spark_fan *sf)
{
	unsigned long long temp;
	int i, max = -ENODATA;

	for (i = 0; i < sf->nzones; i++) {
		if (ACPI_FAILURE(acpi_evaluate_integer(sf->zones[i], "_TMP", NULL, &temp)))
			return -EIO;
		if (temp < EC_TEMP(-20) || temp > EC_TEMP(150))
			return -ERANGE;
		max = max_t(int, max, temp);
	}
	return max;
}

static int spark_get_state(struct spark_fan *sf, struct spark_fan_state *st)
{
	u8 b[16];
	int ret = spark_read(sf, EC_FANS, b, sizeof(b));

	if (ret)
		return ret;
	st->rpm[0] = get_unaligned_le16(b);
	st->rpm[1] = get_unaligned_le16(b + 2);
	st->duty = get_unaligned_le16(b + 12);
	return 0;
}

static int spark_update(struct spark_fan *sf, int step)
{
	int temp = spark_hottest(sf);

	if (temp < 0)
		return temp;
	return spark_report(sf, max(temp, steps[step].temp));
}

/* The firmware takes over within seconds, even if this last report fails. */
static void spark_release(struct spark_fan *sf)
{
	if (sf->step)
		spark_update(sf, 0);
	sf->step = 0;
}

static int spark_request(struct spark_fan *sf, int step)
{
	int ret;

	if (step == sf->step)
		return 0;
	if (!step) {
		spark_release(sf);
		return 0;
	}

	sf->dip = step < sf->step;
	sf->last_duty = 0;
	ret = spark_update(sf, sf->dip ? 0 : step);
	if (ret) {
		spark_release(sf);
		return ret;
	}
	sf->step = step;
	sf->failures = 0;
	schedule_delayed_work(&sf->work, TICK);
	return 0;
}

/*
 * The EC leaves a step only after a report 10 to 30 C below it, so as long as the
 * fans stay above the new step it gets the real temperature, until they slow down.
 */
static int spark_check_duty(struct spark_fan *sf)
{
	struct spark_fan_state st;
	int ret = spark_get_state(sf, &st);

	if (ret)
		return ret;
	sf->dip = st.duty > steps[sf->step].duty && st.duty >= sf->last_duty;
	sf->last_duty = st.duty;
	return 0;
}

static void spark_tick(struct work_struct *work)
{
	struct spark_fan *sf = container_of(to_delayed_work(work), struct spark_fan, work);
	int ret = 0;

	guard(mutex)(&sf->lock);
	if (!sf->step)
		return;

	if (++sf->ticks % TICKS_PER_CHECK == 0)
		ret = spark_check_duty(sf);
	if (!ret)
		ret = spark_update(sf, sf->dip ? 0 : sf->step);

	sf->failures = ret ? sf->failures + 1 : 0;
	if (sf->failures == 10) {
		dev_err(sf->dev, "lost the EC (%d), leaving the fans on the stock curve\n", ret);
		sf->step = 0;
		sf->manual = false;
		return;
	}
	schedule_delayed_work(&sf->work, TICK);
}

/* The step closest to @duty. */
static int spark_find_step(int duty)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(steps) - 1; i++)
		if (2 * duty < steps[i].duty + steps[i + 1].duty)
			break;
	return i;
}

static umode_t spark_is_visible(const void *data, enum hwmon_sensor_types type,
				u32 attr, int channel)
{
	return type == hwmon_pwm ? 0644 : 0444;
}

static int spark_hwmon_read(struct device *dev, enum hwmon_sensor_types type,
			    u32 attr, int channel, long *val)
{
	struct spark_fan *sf = dev_get_drvdata(dev);
	struct spark_fan_state st;
	int ret;

	guard(mutex)(&sf->lock);

	if (type == hwmon_pwm && attr == hwmon_pwm_enable) {
		*val = sf->manual ? 1 : 2;
		return 0;
	}
	if (type == hwmon_temp) {
		ret = spark_hottest(sf);
		if (ret < 0)
			return ret;
		*val = (ret - 2732) * 100;
		return 0;
	}

	ret = spark_get_state(sf, &st);
	if (ret)
		return ret;
	*val = type == hwmon_fan ? st.rpm[channel] : DIV_ROUND_CLOSEST(st.duty * 255, 100);
	return 0;
}

static int spark_hwmon_write(struct device *dev, enum hwmon_sensor_types type,
			     u32 attr, int channel, long val)
{
	struct spark_fan *sf = dev_get_drvdata(dev);

	guard(mutex)(&sf->lock);

	if (attr == hwmon_pwm_enable) {
		if (val != 1 && val != 2)
			return -EINVAL;
		sf->manual = val == 1;
		if (!sf->manual)
			spark_release(sf);
		return 0;
	}

	if (val < 0 || val > 255)
		return -EINVAL;
	if (!sf->manual)
		return -EOPNOTSUPP;
	return spark_request(sf, spark_find_step(DIV_ROUND_CLOSEST(val * 100, 255)));
}

static const struct hwmon_ops spark_hwmon_ops = {
	.is_visible = spark_is_visible,
	.read = spark_hwmon_read,
	.write = spark_hwmon_write,
};

static const struct hwmon_channel_info * const spark_hwmon_info[] = {
	HWMON_CHANNEL_INFO(fan, HWMON_F_INPUT, HWMON_F_INPUT),
	HWMON_CHANNEL_INFO(pwm, HWMON_PWM_INPUT | HWMON_PWM_ENABLE),
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT),
	NULL
};

static const struct hwmon_chip_info spark_hwmon_chip = {
	.ops = &spark_hwmon_ops,
	.info = spark_hwmon_info,
};

static int spark_suspend(struct device *dev)
{
	struct spark_fan *sf = dev_get_drvdata(dev);

	cancel_delayed_work_sync(&sf->work);
	guard(mutex)(&sf->lock);
	if (sf->step)
		spark_update(sf, 0);
	return 0;
}

static int spark_resume(struct device *dev)
{
	struct spark_fan *sf = dev_get_drvdata(dev);

	guard(mutex)(&sf->lock);
	if (sf->step)
		schedule_delayed_work(&sf->work, 0);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(spark_pm_ops, spark_suspend, spark_resume);

static void spark_stop(void *data)
{
	struct spark_fan *sf = data;

	scoped_guard(mutex, &sf->lock)
		spark_release(sf);
	cancel_delayed_work_sync(&sf->work);
}

static void spark_shutdown(struct platform_device *pdev)
{
	spark_stop(platform_get_drvdata(pdev));
}

static void spark_put_ec(void *data)
{
	put_device(data);
}

static int spark_match_ec(struct device *dev, const void *data)
{
	return uuid_equal(&to_ffa_dev(dev)->uuid, data);
}

static acpi_status spark_add_zone(acpi_handle handle, u32 level, void *context, void **ret)
{
	struct spark_fan *sf = context;

	if (sf->nzones == ARRAY_SIZE(sf->zones))
		return AE_LIMIT;
	sf->zones[sf->nzones++] = handle;
	return AE_OK;
}

static int spark_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device *ec, *hwmon;
	struct spark_fan *sf;
	acpi_status status;
	u8 ver[3];
	int ret;

	sf = devm_kzalloc(dev, sizeof(*sf), GFP_KERNEL);
	if (!sf)
		return -ENOMEM;
	sf->dev = dev;
	mutex_init(&sf->lock);
	INIT_DELAYED_WORK(&sf->work, spark_tick);
	platform_set_drvdata(pdev, sf);

	ec = bus_find_device(&ffa_bus_type, NULL, &ec_service, spark_match_ec);
	if (!ec)
		return dev_err_probe(dev, -ENODEV, "EC service not found\n");
	ret = devm_add_action_or_reset(dev, spark_put_ec, ec);
	if (ret)
		return ret;
	sf->ec = to_ffa_dev(ec);

	/* NVIDIA's own driver only relays ACPI; any other owner is a fan tool. */
	if (ec->driver && strcmp(ec->driver->name, "nvidia-ffa-ec"))
		return dev_err_probe(dev, -EBUSY, "EC is in use by %s\n", ec->driver->name);

	ret = spark_read(sf, EC_VERSION, ver, sizeof(ver));
	if (ret)
		return dev_err_probe(dev, ret, "cannot read the EC firmware version\n");
	if (memcmp(ver, supported_ec, sizeof(ver)))
		return dev_err_probe(dev, -ENODEV, "EC firmware %u.%u.%u is not supported\n",
				     ver[0], ver[1], ver[2]);

	status = acpi_walk_namespace(ACPI_TYPE_THERMAL, ACPI_ROOT_OBJECT, ACPI_UINT32_MAX,
				     spark_add_zone, NULL, sf, NULL);
	ret = ACPI_FAILURE(status) ? -ENODEV : spark_hottest(sf);
	if (ret < 0)
		return dev_err_probe(dev, ret, "cannot read the thermal zones\n");

	ret = devm_add_action_or_reset(dev, spark_stop, sf);
	if (ret)
		return ret;
	hwmon = devm_hwmon_device_register_with_info(dev, DRV_NAME, sf, &spark_hwmon_chip, NULL);
	return PTR_ERR_OR_ZERO(hwmon);
}

static struct platform_driver spark_driver = {
	.driver = {
		.name = DRV_NAME,
		.pm = pm_sleep_ptr(&spark_pm_ops),
	},
	.shutdown = spark_shutdown,
};

static const struct dmi_system_id spark_dmi[] = {
	{
		.matches = {
			DMI_EXACT_MATCH(DMI_BOARD_VENDOR, "NVIDIA"),
			DMI_EXACT_MATCH(DMI_BOARD_NAME, "P4242"),
		},
	},
	{ }
};
MODULE_DEVICE_TABLE(dmi, spark_dmi);

static struct platform_device *spark_pdev;

static int __init spark_init(void)
{
	if (!dmi_check_system(spark_dmi))
		return -ENODEV;
	spark_pdev = platform_create_bundle(&spark_driver, spark_probe, NULL, 0, NULL, 0);
	return PTR_ERR_OR_ZERO(spark_pdev);
}
module_init(spark_init);

static void __exit spark_exit(void)
{
	platform_device_unregister(spark_pdev);
	platform_driver_unregister(&spark_driver);
}
module_exit(spark_exit);

MODULE_DESCRIPTION("NVIDIA DGX Spark fan control through the embedded controller");
MODULE_AUTHOR("Infinirc");
MODULE_LICENSE("GPL");
