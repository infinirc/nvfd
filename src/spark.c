#include <errno.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "spark.h"

#ifndef SPARK_DEVICE
#define SPARK_DEVICE "/sys/devices/platform/spark_ec_fan"
#endif

/* The hwmon number is not fixed, so look it up each time. */
static FILE *open_attr(const char *attr, const char *mode) {
    char pattern[128];
    glob_t found;
    FILE *f = NULL;

    snprintf(pattern, sizeof(pattern), "%s/hwmon/hwmon*/%s", SPARK_DEVICE, attr);
    if (glob(pattern, 0, NULL, &found) == 0)
        f = fopen(found.gl_pathv[0], mode);
    else
        errno = ENODEV;
    int saved = errno;
    globfree(&found);
    errno = saved;
    return f;
}

static int read_attr(const char *attr, int *value) {
    FILE *f = open_attr(attr, "r");
    if (!f)
        return -1;
    int ok = fscanf(f, "%d", value) == 1;
    fclose(f);
    return ok ? 0 : -1;
}

static int write_attr(const char *attr, int value) {
    FILE *f = open_attr(attr, "w");
    /* stdio writes on close, so that is where errors show up. */
    int ok = f && fprintf(f, "%d\n", value) > 0;
    if (f && fclose(f) != 0)
        ok = 0;
    if (!ok)
        fprintf(stderr, "Failed to write %s of spark_ec_fan: %s\n", attr, strerror(errno));
    return ok ? 0 : -1;
}

int spark_has_fans(nvmlDevice_t device) {
    unsigned int count = 0;
    return access(SPARK_DEVICE, F_OK) == 0 &&
           nvmlDeviceGetNumFans(device, &count) == NVML_SUCCESS && count == 0;
}

int spark_get_speed(void) {
    int pwm;
    if (read_attr("pwm1", &pwm) != 0)
        return -1;
    return (pwm * 100 + 127) / 255;
}

int spark_get_rpm(unsigned int fan) {
    char attr[24];
    int rpm;
    snprintf(attr, sizeof(attr), "fan%u_input", fan + 1);
    return read_attr(attr, &rpm) == 0 ? rpm : -1;
}

int spark_get_temperature(void) {
    int millidegrees;
    if (read_attr("temp1_input", &millidegrees) != 0)
        return -1;
    return (millidegrees + 500) / 1000;
}

int spark_set_speed(unsigned int speed) {
    if (write_attr("pwm1_enable", 1) != 0)
        return -1;
    return write_attr("pwm1", (int)(speed * 255 + 50) / 100);
}

int spark_reset_to_auto(void) {
    return write_attr("pwm1_enable", 2);
}

/* With only five speeds, small temperature changes would make the fans jump. */
int spark_steady_speed(int speed, int speed_with_margin) {
    static int last;
    if (last > speed_with_margin)
        last = speed_with_margin;
    if (last < speed)
        last = speed;
    return last;
}
