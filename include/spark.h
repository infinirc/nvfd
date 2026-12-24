#ifndef NVFD_SPARK_H
#define NVFD_SPARK_H

#include "nvfd.h"

/* DGX Spark fans, controlled through the hwmon device of kmod/spark_ec_fan.c. */
#define SPARK_FAN_COUNT 2

/* In curve mode the fans slow down once it is this much cooler, in C. */
#define SPARK_CURVE_MARGIN 5

/* 1 if this is a DGX Spark with the kernel module loaded. */
int spark_has_fans(nvmlDevice_t device);

/* All of these return -1 on error. */
int spark_get_speed(void);
int spark_get_rpm(unsigned int fan);
int spark_get_temperature(void);
int spark_set_speed(unsigned int speed);
int spark_reset_to_auto(void);

/* Keeps the last curve speed while it is between speed and speed_with_margin. */
int spark_steady_speed(int speed, int speed_with_margin);

#endif /* NVFD_SPARK_H */
