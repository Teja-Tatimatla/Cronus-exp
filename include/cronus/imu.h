#pragma once

#include <stdint.h>
#include <cronus/device.h>
#include <cronus/spi.h>
#include <cronus/sem.h>
#include <cm7.h>

#define ICM_XFER_MAX 32u

#define IMU_GYRO_FS_SEL     3u      /* DS: GYRO_FS_SEL = 3: =/-2000 dps */
#define IMU_ACCEL_FS_SEL    3u      /* DS: ACCEL_FS_SEL=3: +/-16 g */
#define IMU_MAG_UT_PER_LSB  0.15f   /* DS: Tbl 3 / AK09916 DS: fixed, no range setting */
#define IMU_SMPLRT_DIV      10u     /* DS: ODR = 1125 Hz / (1 + div) = 102.27 Hz */
#define IMU_SAMPLE_PERIOD_S ((1.0f + (float)IMU_SMPLRT_DIV) / 1125.0f) /* DS: Tbl 16 / Tbl 18: both bases 1125 Hz */

static inline float imu_gyro_lsb_per_dps(void) {
  static const float t[4] = { 131.0f, 65.5f, 32.8f, 16.4f }; /* DS: Tbl 1 */
  return t[IMU_GYRO_FS_SEL];
}

static inline float imu_accel_lsb_per_g(void) {
  static const float t[4] = { 16384.0f, 8192.0f, 4096.0f, 2048.0f }; /* DS: Tbl 2 */
  return t[IMU_ACCEL_FS_SEL];
}

#define IMU_GYRO_LSB_PER_DPS    (imu_gyro_lsb_per_dps())
#define IMU_ACCEL_LSB_PER_G     (imu_accel_lsb_per_g())

struct imu_sample {
  int16_t ax, ay, az;
  int16_t gx, gy, gz;
  int16_t temp;
  int16_t mx, my, mz;
  uint8_t mag_ok;
  uint8_t mag_ovf;
  uint8_t mag_skip;
};

int imu_whoami(const struct device* dev, uint8_t* out);
int imu_read(const struct device* dev, struct imu_sample* out);
int imu_wait_data(const struct device* dev, uint32_t timeout);
float imu_sample_period_s(const struct device* dev);

struct imu_xfer_buf {
  uint8_t tx[ICM_XFER_MAX];
  uint8_t rx[ICM_XFER_MAX];
};

struct imu_config {
  const struct device* bus;
  struct spi_peripheral_config spi;
  const struct device* int_port;
  uint32_t int_pin;
  struct imu_xfer_buf* buf;
};

struct imu_data {
  uint8_t bank;
  uint8_t mag_present;
  semaphore_t drdy;
  float period_s;
};

int imu_icm_init(const struct device* dev);

#define ICM20948_SPI(pcs_val)                   \
  {                                             \
    .sck_hz = 1000000u,                         \
    .cs_hold_ns = 530u,                         /* Table 8: tHD.CS 500 ns min, 530 for margin */ \
    .cs_setup_ns = 8u,                          \
    .word_gap_ns = 0u,                          \
    .mode = 0u,                                 \
    .fill_byte = 0xFFu,                         \
    .pcs = (pcs_val),                           \
  }

#define ICM20948_DEFINE(id, bus_id, pcs_val, int_id, int_pin_val, prio)         \
  DEVICE_DECLARE(bus_id);                                                       \
  DEVICE_DECLARE(int_id);                                                       \
  static struct imu_data id##_data;                                             \
  static struct imu_xfer_buf id##_xfer __attribute__((section(".ocram_dma")));  \
  static const struct imu_config id##_cfg = {                                   \
    .bus = DEVICE_REF(bus_id),                                                  \
    .spi = ICM20948_SPI(pcs_val),                                               \
    .int_port = DEVICE_REF(int_id),                                             \
    .int_pin = (int_pin_val),                                                   \
    .buf = &id##_xfer,                                                          \
  };                                                                            \
  static const struct device* const id##_deps[] =                               \
    { DEVICE_REF(bus_id), DEVICE_REF(int_id), 0, };                             \
  DEVICE_DEFINE(id, #id, &id##_data, &id##_cfg, 0, imu_icm_init,                \
                0, 0, id##_deps, DEVICE_LEVEL_POST_KERNEL, prio)
