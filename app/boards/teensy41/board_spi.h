#pragma once

#define SPI3_PCS_IMU  0u

_Static_assert(SPI3_PCS_IMU < 4u, "LPSPI PCS field is 2 bits");
