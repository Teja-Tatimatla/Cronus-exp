#pragma once

#include <stdint.h>
#include <cronus/device.h>

#define SPI_XFER_POLL 0u
#define SPI_XFER_IRQ  1u
#define SPI_XFER_DMA  2u

#define SPI_ERR_NOT_DMA_SAFE  (-3)

struct spi_peripheral_config {
  uint32_t sck_hz;
  uint32_t cs_hold_ns;
  uint32_t cs_setup_ns;
  uint32_t word_gap_ns;
  uint8_t  mode;
  uint8_t  pcs;
  uint8_t  cs_active_high;
  uint8_t  fill_byte;
};

struct spi_driver_api {
  int (*spi_transceive)(const struct device* dev, const struct spi_peripheral_config* c,
                        const void* tx, uint32_t tx_len, void* rx, uint32_t rx_len);
  int (*spi_set_transport)(const struct device* dev, uint8_t transport, uint8_t rx_water);
  int (*spi_bus_lock)(const struct device* dev, uint32_t timeout);
  int (*spi_bus_unlock)(const struct device* dev);
};

static inline int spi_transceive(const struct device* dev, const struct spi_peripheral_config* c,
                                 const void* tx, uint32_t tx_len, void* rx, uint32_t rx_len) {
  if(!device_is_ready(dev) || dev->state->suspended || c == (const struct spi_peripheral_config*)0) {
    return -1;
  }

  return ((const struct spi_driver_api*)dev->api)->spi_transceive(dev, c, tx, tx_len, rx, rx_len);
}

static inline int spi_set_transport(const struct device* dev, uint8_t transport, uint8_t rx_water) {
  if(!device_is_ready(dev) || dev->state->suspended) {
    return -1;
  }

  return ((const struct spi_driver_api*)dev->api)->spi_set_transport(dev, transport, rx_water);
}

static inline int spi_bus_lock(const struct device* dev, uint32_t timeout) {
  if(!device_is_ready(dev) || dev->state->suspended) {
    return -1;
  }

  return ((const struct spi_driver_api*)dev->api)->spi_bus_lock(dev, timeout);
}

static inline int spi_bus_unlock(const struct device* dev) {
  if(!device_is_ready(dev) || dev->state->suspended) {
    return -1;
  }

  return ((const struct spi_driver_api*)dev->api)->spi_bus_unlock(dev);
}
