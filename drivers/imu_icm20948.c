#include <stdint.h>

#include <cronus/device.h>
#include <cronus/imu.h>
#include <cronus/spi.h>
#include <cronus/sem.h>
#include <cronus/config.h>
#include <cronus/tasks.h>
#include <cm7.h>
#include <cronus/gpio.h>

/* ICM-20948 datasheet DS-000189 Rev 1.3 */
#define ICM_BANK_SEL            0x7Fu
#define ICM_B0_WHO_AM_I         0x00u
#define ICM_B0_USER_CTRL        0x03u
#define ICM_B0_PWR_MGMT_1       0x06u
#define ICM_B0_INT_PIN_CFG      0x0Fu
#define ICM_B0_INT_EN_1         0x11u
#define ICM_B0_ACCEL_XOUT_H     0x2Du
#define ICM_B0_EXT_SLV_DATA     0x3Bu
#define ICM_B1_TIMEBASE_PLL     0x28u   /* DS-000189 §9.13: TIMEBASE_CORRECTION_PLL, bank 1 */
#define ICM_B2_GYRO_SMPLRT      0x00u
#define ICM_B2_GYRO_CFG_1       0x01u
#define ICM_B2_ACCEL_SMPLRT_1   0x10u
#define ICM_B2_ACCEL_SMPLRT_2   0x11u
#define ICM_B2_ACCEL_CFG        0x14u
#define ICM_B3_MST_ODR          0x00u
#define ICM_B3_MST_CTRL         0x01u
#define ICM_B3_SLV0_ADDR        0x03u
#define ICM_B3_SLV0_REG         0x04u
#define ICM_B3_SLV0_CTRL        0x05u
#define ICM_B3_SLV0_DO          0x06u
#define ICM_WHOAMI_VAL          0xEAu
#define ICM_CFG(dlpf, fs)   ((uint8_t)(((dlpf) << 3) | ((fs) << 1) | 1u))
#define ICM_GYRO_CFG            ICM_CFG(2u, IMU_GYRO_FS_SEL)
#define ICM_ACCEL_CFG           ICM_CFG(2u, IMU_ACCEL_FS_SEL)
#define ICM_TIMEBASE_LSB        0.00079f /* DS-000189 §14.4: 0.079 % per LSB, signed; +12 reads 0.94 % fast */
#define ICM_STARTUP_MS          100u
#define ICM_GYRO_WAKE_MS        35u
/* AK09916 */
#define AK09916_ADDR            0x0Cu
#define AK09916_WIA1            0x00u
#define AK09916_WIA1_VAL        0x48u
#define AK09916_WIA2_VAL        0x09u
#define AK09916_CNTL2           0x31u
#define AK09916_MODE_PWRDN      0x00u
#define AK09916_MODE_CONT4      0x08u
#define AK09916_ST1             0x10u
#define AK09916_ST1_DRDY        0x01u
#define AK09916_ST1_DOR         0x02u
#define AK09916_ST2_HOFL        0x08u
#define AK_SETTLE_MS            20u
#define ICM_MST_ODR_EXP         3u  /* DS: I2C_MST_CYCLE=1 at reset, master ODR = 1.1 kHz / 2^3 = 137.5 Hz */

_Static_assert((1100u >> ICM_MST_ODR_EXP) * (1u + IMU_SMPLRT_DIV) > 1125u,
               "I2C master must copy the magnetometer more often than imu_read runs");

static int icm_bank(const struct device* dev, uint8_t bank) {
  const struct imu_config* cfg = dev->config;
  struct imu_data* d = dev->data;

  if(d->bank == bank) {
    return 0;
  }

  cfg->buf->tx[0] = ICM_BANK_SEL;
  cfg->buf->tx[1] = (uint8_t)(bank << 4);

  int rc = spi_transceive(cfg->bus, &cfg->spi, cfg->buf->tx, 2u, 0, 0u);
  d->bank = (rc == 0) ? bank : 0xFFu;

  return rc;
}

static int icm_write(const struct device* dev, uint8_t bank, uint8_t reg, uint8_t val) {
  const struct imu_config* cfg = dev->config;
  spi_bus_lock(cfg->bus, WAIT_FOREVER);

  if(icm_bank(dev, bank)) {
    spi_bus_unlock(cfg->bus);
    return -1;
  }

  cfg->buf->tx[0] = reg;
  cfg->buf->tx[1] = val;
  int rc = spi_transceive(cfg->bus, &cfg->spi, cfg->buf->tx, 2u, 0, 0u);
  spi_bus_unlock(cfg->bus);
  return rc;
}

static int icm_reset(const struct device* dev) {
  struct imu_data* d = dev->data;
  int rc = icm_write(dev, 0, ICM_B0_PWR_MGMT_1, 0x80u);
  d->bank = 0xFFu;

  if(rc == 0) {
    task_delay(ICM_STARTUP_MS);
  }

  return rc;
}

static int icm_read(const struct device* dev, uint8_t bank, uint8_t reg, const uint8_t** out, uint32_t n) {
  const struct imu_config* cfg = dev->config;
  if(n == 0u || n + 1u > sizeof(cfg->buf->rx)) {
    return -1;
  }

  spi_bus_lock(cfg->bus, WAIT_FOREVER);
  if(icm_bank(dev, bank)) {
    spi_bus_unlock(cfg->bus);
    return -1;
  }

  cfg->buf->tx[0] = (uint8_t)(reg | 0x80u);
  int rc = spi_transceive(cfg->bus, &cfg->spi, cfg->buf->tx, 1u, cfg->buf->rx, n + 1u);
  *out = &cfg->buf->rx[1];
  spi_bus_unlock(cfg->bus);

  return rc;
}

int imu_whoami(const struct device* dev, uint8_t* out) {
  if(!device_is_ready(dev) || dev->state->suspended) {
    return -1;
  }

  const struct imu_config* cfg = dev->config;
  const uint8_t* p;
  spi_bus_lock(cfg->bus, WAIT_FOREVER);

  int rc = icm_read(dev, 0, ICM_B0_WHO_AM_I, &p, 1u);
  if(rc == 0) {
    *out = p[0];
  }

  spi_bus_unlock(cfg->bus);
  return rc;
}

static __itcm void imu_int_cb(const struct device* port, uint32_t pin, void* arg) {
  (void)port;
  (void)pin;
  const struct device* dev = arg;
  struct imu_data* d = dev->data;

  if(sem_give_from_isr(&d->drdy) == 1) {
    SCB_ICSR = ICSR_PENDSVSET;
  }
}

int imu_wait_data(const struct device* dev, uint32_t timeout) {
  if(!device_is_ready(dev) || dev->state->suspended) {
    return -1;
  }
  struct imu_data* d = dev->data;

  return sem_take(&d->drdy, timeout);
}

int imu_read(const struct device* dev, struct imu_sample* out) {
  if(!device_is_ready(dev) || dev->state->suspended || out == (struct imu_sample*)0) {
    return -1;
  }

  const struct imu_config* cfg = dev->config;
  struct imu_data* d = dev->data;
  const uint8_t* b;
  spi_bus_lock(cfg->bus, WAIT_FOREVER);
  if(icm_read(dev, 0, ICM_B0_ACCEL_XOUT_H, &b, 23u)) {
    spi_bus_unlock(cfg->bus);
    return -1;
  }

  out->ax = (int16_t)((b[0] << 8) | b[1]);
  out->ay = (int16_t)((b[2] << 8) | b[3]);
  out->az = (int16_t)((b[4] << 8) | b[5]);

  out->gx = (int16_t)((b[6] << 8) | b[7]);
  out->gy = (int16_t)((b[8] << 8) | b[9]);
  out->gz = (int16_t)((b[10] << 8) | b[11]);

  out->temp = (int16_t)((b[12] << 8) | b[13]);

  out->mag_ok = (uint8_t)(d->mag_present && (b[14] & AK09916_ST1_DRDY));
  out->mag_skip = (uint8_t)(d->mag_present && (b[14] & AK09916_ST1_DOR));
  out->mag_ovf = (uint8_t)(d->mag_present && (b[22] & AK09916_ST2_HOFL));

  out->mx = (int16_t)((b[16] << 8) | b[15]);
  out->my = (int16_t)((b[18] << 8) | b[17]);
  out->mz = (int16_t)((b[20] << 8) | b[19]);

  spi_bus_unlock(cfg->bus);

  return 0;
}

static int icm_check_bank2(const struct device* dev) {
  const struct imu_config* cfg = dev->config;
  const uint8_t* g;
  const uint8_t* a;
  int bad = 0;

  spi_bus_lock(cfg->bus, WAIT_FOREVER);
  if(icm_read(dev, 2, ICM_B2_GYRO_SMPLRT, &g, 2u)
     || g[0] != (uint8_t)IMU_SMPLRT_DIV || g[1] != ICM_GYRO_CFG) {
    bad = 1;
  } else if(icm_read(dev, 2, ICM_B2_ACCEL_SMPLRT_1, &a, 5u)
            || a[0] != 0u || a[1] != (uint8_t)IMU_SMPLRT_DIV || a[4] != ICM_ACCEL_CFG) {
    bad = 1;
  }
  spi_bus_unlock(cfg->bus);

  return bad ? -1 : 0;
}

int imu_icm_init(const struct device* dev) {
  const struct imu_config* cfg = dev->config;
  struct imu_data* d = dev->data;
  d->bank = 0xFFu;
  d->mag_present = 0u;
  d->period_s = IMU_SAMPLE_PERIOD_S;

  sem_init(&d->drdy, 0, 1);
  if(icm_reset(dev)) {
    return -1;
  }

  if(icm_write(dev, 0, ICM_B0_USER_CTRL, 0x10u)) {
    return -1;
  }

  if(icm_write(dev, 0, ICM_B0_PWR_MGMT_1, 0x01u)) {
    return -1;
  }

  /* DS: 35ms gyro start-up from sleep. Here rather than at the end of init because
   * 11.1 clocks I2C master from the gyro ODR, so the magnetometer bring-up below cannot
   * post a transaction until the gyro is actually running.
   */
  task_delay(ICM_GYRO_WAKE_MS);
  const uint8_t* id;
  spi_bus_lock(cfg->bus, WAIT_FOREVER);

  int who = icm_read(dev, 0, ICM_B0_WHO_AM_I, &id, 1u);
  uint8_t id_val = who ? 0u : id[0];

  spi_bus_unlock(cfg->bus);
  if(who || id_val != ICM_WHOAMI_VAL) {
    return -2;
  }

  const uint8_t* tb;
  spi_bus_lock(cfg->bus, WAIT_FOREVER);

  int tb_rc = icm_read(dev, 1, ICM_B1_TIMEBASE_PLL, &tb, 1u);
  int8_t tb_code = tb_rc ? 0 : (int8_t)tb[0];

  spi_bus_unlock(cfg->bus);
  if(tb_rc) {
    return -3;
  }
  d->period_s = IMU_SAMPLE_PERIOD_S / (1.0f + ICM_TIMEBASE_LSB * (float)tb_code);

  int rc = 0;
  rc |= icm_write(dev, 2, ICM_B2_GYRO_SMPLRT, (uint8_t)IMU_SMPLRT_DIV); /* Tbl 16: 1125/(1+10) = 102.27Hz */
  rc |= icm_write(dev, 2, ICM_B2_GYRO_CFG_1, ICM_GYRO_CFG);
  rc |= icm_write(dev, 2, ICM_B2_ACCEL_SMPLRT_1, 0u);
  rc |= icm_write(dev, 2, ICM_B2_ACCEL_SMPLRT_2, (uint8_t)IMU_SMPLRT_DIV);
  rc |= icm_write(dev, 2, ICM_B2_ACCEL_CFG, ICM_ACCEL_CFG);
  if(rc || icm_check_bank2(dev)) {
    return -3;
  }

  int mrc = 0;
  mrc |= icm_write(dev, 0, ICM_B0_USER_CTRL, 0x30u);

  mrc |= icm_write(dev, 3, ICM_B3_MST_ODR, ICM_MST_ODR_EXP);
  mrc |= icm_write(dev, 3, ICM_B3_MST_CTRL, 0x07u);
  mrc |= icm_write(dev, 3, ICM_B3_SLV0_ADDR, 0x80u | AK09916_ADDR);
  mrc |= icm_write(dev, 3, ICM_B3_SLV0_REG, AK09916_WIA1);
  mrc |= icm_write(dev, 3, ICM_B3_SLV0_CTRL, 0x82u);

  task_delay(AK_SETTLE_MS);
  const uint8_t* wia;

  spi_bus_lock(cfg->bus, WAIT_FOREVER);
  if(mrc == 0 && icm_read(dev, 0, ICM_B0_EXT_SLV_DATA, &wia, 2u) == 0
    && wia[0] == AK09916_WIA1_VAL && wia[1] == AK09916_WIA2_VAL) {
      d->mag_present = 1u;
  }

  spi_bus_unlock(cfg->bus);
  if(d->mag_present) {
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_ADDR, AK09916_ADDR);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_REG, AK09916_CNTL2);
    /* AK09916 DS: power-down before any mode change, Twait 100 us min */
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_DO, AK09916_MODE_PWRDN);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_CTRL, 0x81u);

    task_delay(AK_SETTLE_MS);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_DO, AK09916_MODE_CONT4);

    task_delay(AK_SETTLE_MS);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_ADDR, 0x80u | AK09916_ADDR);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_REG, AK09916_ST1);
    mrc |= icm_write(dev, 3, ICM_B3_SLV0_CTRL, 0x89u);
    if(mrc) {
      d->mag_present = 0u;
    }
  }

  rc |= icm_write(dev, 0, ICM_B0_INT_PIN_CFG, 0x10u);
  rc |= icm_write(dev, 0, ICM_B0_INT_EN_1, 0x01u);
  if(rc) {
    return -3;
  }

  gpio_pin_configure(cfg->int_port, cfg->int_pin, GPIO_DIR_INPOT);
  gpio_pin_set_callback(cfg->int_port, cfg->int_pin, imu_int_cb, (void*)dev);
  gpio_pin_interrupt_configure(cfg->int_port, cfg->int_pin, GPIO_INT_EDGE_RISING);

  return 0;
}

float imu_sample_period_s(const struct device* dev) {
  if(!device_is_ready(dev)) {
    return IMU_SAMPLE_PERIOD_S;
  }

  const struct imu_data* d = dev->data;
  return d->period_s;
}
