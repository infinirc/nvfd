#include <stdio.h>
#include <string.h>
#include "fan.h"
#include "gpu.h"
#include "spark.h"

int fan_get_count(nvmlDevice_t device) {
    if (spark_has_fans(device))
        return SPARK_FAN_COUNT;

    unsigned int count = 0;
    nvmlReturn_t r = nvmlDeviceGetNumFans(device, &count);
    if (r != NVML_SUCCESS) {
        fprintf(stderr, "Failed to get fan count: %s\n", nvmlErrorString(r));
        return -1;
    }
    return (int)count;
}

int fan_get_speed(nvmlDevice_t device, unsigned int fan) {
    if (spark_has_fans(device))
        return spark_get_speed();

    unsigned int speed = 0;
    nvmlReturn_t r = nvmlDeviceGetFanSpeed_v2(device, fan, &speed);
    if (r != NVML_SUCCESS)
        return -1;
    return (int)speed;
}

int fan_get_rpm(nvmlDevice_t device, unsigned int fan) {
    if (spark_has_fans(device))
        return spark_get_rpm(fan);

    nvmlFanSpeedInfo_t info = { .version = nvmlFanSpeedInfo_v1, .fan = fan };
    if (!nvmlDeviceGetFanSpeedRPM ||
        nvmlDeviceGetFanSpeedRPM(device, &info) != NVML_SUCCESS)
        return -1;
    return (int)info.speed;
}

int fan_set_speed(nvmlDevice_t device, unsigned int fan, unsigned int speed) {
    if (speed < FAN_SPEED_MIN)
        speed = FAN_SPEED_MIN;
    if (speed > FAN_SPEED_MAX)
        speed = FAN_SPEED_MAX;
    nvmlReturn_t r = nvmlDeviceSetFanSpeed_v2(device, fan, speed);
    if (r != NVML_SUCCESS) {
        fprintf(stderr, "Failed to set fan %u speed: %s\n", fan, nvmlErrorString(r));
        return -1;
    }
    return 0;
}

int fan_set_gpu_speed(unsigned int gpu_index, unsigned int speed) {
    nvmlDevice_t device;
    if (gpu_get_handle(gpu_index, &device) != 0)
        return -1;

    if (spark_has_fans(device))
        return spark_set_speed((unsigned int)fan_speed_clamp(speed, NULL));

    int num_fans = fan_get_count(device);
    if (num_fans <= 0) {
        fprintf(stderr, "Error: No fans detected on GPU %u\n", gpu_index);
        char name[NVML_DEVICE_NAME_BUFFER_SIZE];
        if (gpu_get_name(device, name, sizeof(name)) == 0 && strstr(name, "GB10"))
            fprintf(stderr, "The DGX Spark needs the spark_ec_fan kernel module, "
                            "see the README\n");
        return -1;
    }

    int failures = 0;
    for (int i = 0; i < num_fans; i++) {
        if (fan_set_speed(device, (unsigned int)i, speed) != 0)
            failures++;
    }
    return failures;
}

int fan_set_all_speed(unsigned int speed) {
    int failures = 0;
    for (unsigned int i = 0; i < device_count; i++) {
        if (fan_set_gpu_speed(i, speed) != 0)
            failures++;
    }
    return failures;
}

int fan_reset_to_auto(unsigned int gpu_index) {
    nvmlDevice_t device;
    if (gpu_get_handle(gpu_index, &device) != 0)
        return -1;

    if (spark_has_fans(device))
        return spark_reset_to_auto();

    int num_fans = fan_get_count(device);
    if (num_fans < 0) {
        /* Cannot even enumerate the fans: report it rather than "reset" zero
         * of them and claim success. */
        fprintf(stderr, "Error: Cannot reset fans on GPU %u\n", gpu_index);
        return -1;
    }

    int failures = 0;
    for (int i = 0; i < num_fans; i++) {
        nvmlReturn_t r = nvmlDeviceSetDefaultFanSpeed_v2(device, (unsigned int)i);
        if (r != NVML_SUCCESS) {
            fprintf(stderr, "Failed to reset fan %d on GPU %u: %s\n",
                    i, gpu_index, nvmlErrorString(r));
            failures++;
        }
    }

    /* Also restore the driver's temperature-driven policy explicitly. */
    for (int i = 0; i < num_fans; i++) {
        nvmlReturn_t r = nvmlDeviceSetFanControlPolicy(device, (unsigned int)i,
                                          NVML_FAN_POLICY_TEMPERATURE_CONTINOUS_SW);
        if (r != NVML_SUCCESS) {
            fprintf(stderr, "Failed to restore auto fan policy for fan %d on GPU %u: %s\n",
                    i, gpu_index, nvmlErrorString(r));
            failures++;
        }
    }

    return failures;
}

int fan_reset_all_to_auto(void) {
    int failures = 0;
    for (unsigned int i = 0; i < device_count; i++) {
        if (fan_reset_to_auto(i) != 0)
            failures++;
    }
    return failures;
}
