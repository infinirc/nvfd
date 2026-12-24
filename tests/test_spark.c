#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fan.h"
#include "gpu.h"
#include "spark.h"

#define HWMON SPARK_DEVICE "/hwmon/hwmon7"

unsigned int device_count = 1;

/* NVML as a GB10 answers it, apart from the fan count that some tests change. */
static unsigned int nvml_fans;
static unsigned int nvml_temp = 45;
static int nvml_fan_writes;

nvmlReturn_t nvmlInit_v2(void) { return NVML_SUCCESS; }
nvmlReturn_t nvmlShutdown(void) { return NVML_SUCCESS; }
const char *nvmlErrorString(nvmlReturn_t r) { (void)r; return "error"; }
nvmlReturn_t nvmlDeviceGetCount_v2(unsigned int *n) { *n = 1; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetHandleByIndex_v2(unsigned int i, nvmlDevice_t *d) { (void)i; *d = NULL; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetName(nvmlDevice_t d, char *name, unsigned int len) { (void)d; snprintf(name, len, "NVIDIA GB10"); return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetTemperature(nvmlDevice_t d, nvmlTemperatureSensors_t s, unsigned int *t) { (void)d; (void)s; *t = nvml_temp; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetTemperatureThreshold(nvmlDevice_t d, nvmlTemperatureThresholds_t type, unsigned int *t) {
    (void)d;
    *t = type == NVML_TEMPERATURE_THRESHOLD_GPU_MAX ? 99 :
         type == NVML_TEMPERATURE_THRESHOLD_SLOWDOWN ? 86 : 90;
    return NVML_SUCCESS;
}
nvmlReturn_t nvmlDeviceGetUtilizationRates(nvmlDevice_t d, nvmlUtilization_t *u) { (void)d; (void)u; return NVML_ERROR_UNKNOWN; }
nvmlReturn_t nvmlDeviceGetMemoryInfo(nvmlDevice_t d, nvmlMemory_t *m) { (void)d; (void)m; return NVML_ERROR_UNKNOWN; }
nvmlReturn_t nvmlDeviceGetPowerUsage(nvmlDevice_t d, unsigned int *p) { (void)d; (void)p; return NVML_ERROR_UNKNOWN; }
nvmlReturn_t nvmlDeviceGetEnforcedPowerLimit(nvmlDevice_t d, unsigned int *l) { (void)d; (void)l; return NVML_ERROR_UNKNOWN; }
nvmlReturn_t nvmlDeviceSetPersistenceMode(nvmlDevice_t d, nvmlEnableState_t m) { (void)d; (void)m; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetNumFans(nvmlDevice_t d, unsigned int *n) { (void)d; *n = nvml_fans; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceGetFanSpeed_v2(nvmlDevice_t d, unsigned int f, unsigned int *s) { (void)d; (void)f; *s = 61; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceSetFanSpeed_v2(nvmlDevice_t d, unsigned int f, unsigned int s) { (void)d; (void)f; (void)s; nvml_fan_writes++; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceSetDefaultFanSpeed_v2(nvmlDevice_t d, unsigned int f) { (void)d; (void)f; nvml_fan_writes++; return NVML_SUCCESS; }
nvmlReturn_t nvmlDeviceSetFanControlPolicy(nvmlDevice_t d, unsigned int f, nvmlFanControlPolicy_t p) { (void)d; (void)f; (void)p; return NVML_SUCCESS; }
/* nvmlDeviceGetFanSpeedRPM is left out on purpose, as in an older driver. */

static void put(const char *attr, const char *value) {
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", HWMON, attr);
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(value, f);
    assert(fclose(f) == 0);
}

static int get(const char *attr) {
    char path[128];
    int value;
    snprintf(path, sizeof(path), "%s/%s", HWMON, attr);
    FILE *f = fopen(path, "r");
    assert(f);
    assert(fscanf(f, "%d", &value) == 1);
    fclose(f);
    return value;
}

static void test_without_the_module(void) {
    assert(!spark_has_fans(NULL));
    assert(fan_get_count(NULL) == 0);
    assert(fan_set_gpu_speed(0, 60) != 0);
    assert(fan_reset_to_auto(0) == 0);
    assert(gpu_get_fan_temperature(NULL) == 45);
    assert(gpu_get_failsafe_temperature(NULL) == 96);
}

static void test_spark(void) {
    assert(spark_has_fans(NULL));
    assert(fan_get_count(NULL) == SPARK_FAN_COUNT);

    put("pwm1_enable", "2\n");
    put("pwm1", "138\n");
    put("fan1_input", "3015\n");
    put("fan2_input", "3142\n");
    assert(fan_get_speed(NULL, 0) == 54);
    assert(fan_get_rpm(NULL, 0) == 3015);
    assert(fan_get_rpm(NULL, 1) == 3142);

    /* The driver rounds pwm1 back to percent, so every value has to survive. */
    for (unsigned int speed = FAN_SPEED_MIN; speed <= FAN_SPEED_MAX; speed++) {
        assert(fan_set_gpu_speed(0, speed) == 0);
        assert(get("pwm1_enable") == 1);
        assert((get("pwm1") * 100 + 127) / 255 == (int)speed);
    }
    assert(fan_set_gpu_speed(0, 5) == 0);
    assert(get("pwm1") == 77); /* 30% */

    assert(fan_reset_to_auto(0) == 0);
    assert(get("pwm1_enable") == 2);
}

static void test_hottest_part_wins(void) {
    put("temp1_input", "81600\n");
    assert(gpu_get_temperature(NULL) == 45);
    assert(gpu_get_fan_temperature(NULL) == 82);
    put("temp1_input", "40000\n");
    assert(gpu_get_fan_temperature(NULL) == 45);
    put("temp1_input", "");
    assert(spark_get_temperature() == -1);
    assert(gpu_get_fan_temperature(NULL) == 45);
    assert(gpu_get_failsafe_temperature(NULL) == 83);
}

static void test_curve_ignores_small_drops(void) {
    assert(spark_steady_speed(57, 62) == 57);
    assert(spark_steady_speed(70, 80) == 70); /* up right away */
    assert(spark_steady_speed(66, 74) == 70);
    assert(spark_steady_speed(61, 69) == 69);
    assert(spark_steady_speed(40, 47) == 47); /* a big drop at once */
    assert(spark_steady_speed(60, 50) == 60); /* never below the curve */
}

static void test_errors_are_reported(void) {
    assert(unlink(HWMON "/pwm1") == 0);
    assert(symlink("/dev/full", HWMON "/pwm1") == 0);
    assert(fan_set_gpu_speed(0, 60) != 0);
    assert(unlink(HWMON "/pwm1") == 0);
    assert(fan_get_speed(NULL, 0) == -1);
    assert(fan_get_rpm(NULL, SPARK_FAN_COUNT) == -1);

    assert(rename(HWMON "/pwm1_enable", HWMON "/moved") == 0);
    assert(mkdir(HWMON "/pwm1_enable", 0755) == 0);
    assert(fan_reset_to_auto(0) != 0);
    assert(rmdir(HWMON "/pwm1_enable") == 0);
    assert(rename(HWMON "/moved", HWMON "/pwm1_enable") == 0);
}

static void test_card_with_its_own_fans(void) {
    nvml_fans = 1;
    assert(!spark_has_fans(NULL));
    assert(fan_get_count(NULL) == 1);
    assert(fan_get_speed(NULL, 0) == 61);
    assert(fan_get_rpm(NULL, 0) == -1);
    assert(fan_set_gpu_speed(0, 60) == 0);
    assert(nvml_fan_writes == 1);
    assert(gpu_get_failsafe_temperature(NULL) == 96);
}

int main(void) {
    char dir[] = "/tmp/nvfd-test-spark-XXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);

    test_without_the_module();
    assert(mkdir(SPARK_DEVICE, 0755) == 0);
    assert(mkdir(SPARK_DEVICE "/hwmon", 0755) == 0);
    assert(mkdir(HWMON, 0755) == 0);
    test_spark();
    test_hottest_part_wins();
    test_curve_ignores_small_drops();
    test_errors_are_reported();
    test_card_with_its_own_fans();

    static const char *const files[] = {
        "pwm1_enable", "fan1_input", "fan2_input", "temp1_input"
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char path[128];
        snprintf(path, sizeof(path), "%s/%s", HWMON, files[i]);
        assert(unlink(path) == 0);
    }
    assert(rmdir(HWMON) == 0 && rmdir(SPARK_DEVICE "/hwmon") == 0 && rmdir(SPARK_DEVICE) == 0);
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    puts("Spark fan tests passed");
    return 0;
}
