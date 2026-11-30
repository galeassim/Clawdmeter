#include "hal/imu_hal.h"

// Weak default: boards without an IMU (or that don't share readings).
__attribute__((weak)) bool imu_hal_accel(float* ax, float* ay, float* az) {
    (void)ax; (void)ay; (void)az;
    return false;
}
