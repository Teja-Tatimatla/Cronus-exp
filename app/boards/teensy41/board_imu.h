#pragma once

/*
#define BOARD_ACCEL_OFFSET_G    { 0.0f, 0.0f, 0.0f }
#define BOARD_ACCEL_SCALE       { 1.0f, 1.0f, 1.0f }
*/

/* The Offset and scale were obtained from below

  static void acal_print_define(const char* name, const float v[3]) {
    char x[20], y[20], z[20];
    fixed_dec(x, v[0], 6u);
    fixed_dec(y, v[1], 6u);
    fixed_dec(z, v[2], 6u);
    uart_printf("#define %s{ %sf, %sf, %sf }\r\n", name, x, y, z);
  }

  static void acal_print_faces(const char* label, uint8_t faces) {
    uart_printf("%s +X -X +Y -Y +Z -Z: %u %u %u %u %u %u\r\n", label,
                (unsigned)(faces & 1u), (unsigned)((faces >> 1) & 1u), (unsigned)((faces >> 2) & 1u),
                (unsigned)((faces >> 3) & 1u), (unsigned)((faces >> 4) & 1u), (unsigned)((faces >> 5) & 1u));
  }

  static void acal_task(void) {
    const struct device* spi = get_device("spi3");
    const struct device* imu = get_device("imu0");
    spi_set_transport(spi, SPI_XFER_IRQ, 0u);
    if(!device_is_ready(imu)) {
      uart_printf("imu0 not ready — check wiring, rerun D2\r\n");
      while(1) {
        task_delay(10000);
      }
    }
    static struct fusion fus;
    fusion_init(&fus, FUSION_6AXIS);
    fusion_accel_cal_start(&fus);
    uart_printf("six-face calibration: rest the board still on each face in turn, 3 s per face\r\n");
    struct imu_sample smp;
    uint8_t shown = 0u;
    float off[3], scale[3];
    int rc = -1;
    while(rc == -1) {
      imu_wait_data(imu, WAIT_FOREVER);
      imu_read(imu, &smp);
      fusion_update(&fus, &smp, IMU_SAMPLE_PERIOD_S);
      if(fus.acal_have != shown) {
        shown = fus.acal_have;
        acal_print_faces("faces", shown);
      }
      if(shown == 0x3Fu) {
        rc = fusion_accel_cal_finish(&fus, off, scale);
        uart_printf("fusion_accel_cal_finish rc=%d\r\n", rc);
        if(rc == -1) {
          acal_print_faces("tilted over 5 deg, hold again", (uint8_t)(0x3Fu & ~fus.acal_have));
          shown = fus.acal_have;
        }
      }
    }
    if(rc == -2) {
      uart_printf("refused as implausible and not applied; values shown for inspection only\r\n");
    }
    acal_print_define("BOARD_ACCEL_OFFSET_G  ", off);
    acal_print_define("BOARD_ACCEL_SCALE     ", scale);
    while(1) {
      task_delay(10000);
    }
  }
 */

#define BOARD_ACCEL_OFFSET_G  { -0.001247f, -0.029424f, 0.002403f }
#define BOARD_ACCEL_SCALE     { 0.998380f, 1.000663f, 1.012763f }
