#include <cronus/imu.h>
#include <board_spi.h>

ICM20948_DEFINE(imu0, spi3, SPI3_PCS_IMU, gpio1, 20u, 40);
