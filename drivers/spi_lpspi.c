#include <stdint.h>

#include <cronus/device.h>
#include <cronus/spi.h>
#include <cronus/dma.h>
#include <cronus/irq.h>
#include <cronus/sem.h>
#include <cronus/mutex.h>
#include <cronus/critical.h>
#include <cronus/config.h>
#include <cm7.h>
#include <imxrt1062.h>

#ifndef CONFIG_SPI_DMA_SEGS
#error "cronus/config.h must define CONFIG_SPI_DMA_SEGS"
#endif

_Static_assert(CONFIG_SPI_DMA_SEGS >= 1, "spi dma pool needs at least one descriptor");

#define SPI_FIFO_DEPTH          16u
#define SPI_TX_PRIME_MAX        8u
#define SPI_CMD_FIFO_MAX        (SPI_FIFO_DEPTH - 1u)
#define SPI_TX_WATER            (SPI_FIFO_DEPTH / 4u) /* RM: TDF when TX words <= TXWATER */
#define SPI_DELAY_MAX_CYC       256u  /* RM: 8-bit field, delay = (value+1) cyc */
#define SPI_XFER_TIMEOUT_PAD_MS 100u
#define SPI_FRAME_BITS          8u  /* RM: FRAMEZ min 8; transports are byte-wide */
#define SPI_DEFAULT_WATER       4u
#define SPI_DMA_SEG_MAX         EDMA_ITER_MAX

_Static_assert(SPI_TX_PRIME_MAX > SPI_TX_WATER, "prime must refill above the low-water mark");

struct spi_dma_scratch {
  uint32_t end_cmd;
  uint8_t fill;
  uint8_t sink;
};

struct spi_lpspi_config {
  uintptr_t base;
  uint16_t irq;
  uint8_t rx_ch;
  uint8_t tx_ch;
  uint8_t rx_dmamux_slot;
  uint8_t tx_dmamux_slot;
  volatile uint32_t* ccgr;
  uint32_t ccgr_mask;
  edma_tcd_t* rx_tcds;
  edma_tcd_t* tx_tcds;
  struct spi_dma_scratch* scratch;
};

struct spi_lpspi_data {
  mutex_t bus;
  semaphore_t done;
  const struct spi_peripheral_config* active;
  uint32_t tcr_template;
  uint8_t fill;
  uint8_t transport;
  uint8_t rx_water;
  uint8_t water_ceiling;
  volatile const uint8_t* tx_p;
  volatile uint8_t* rx_p;
  volatile uint32_t tx_left;
  volatile uint32_t rx_left;
  volatile uint32_t tx_data_left;
  volatile uint32_t rx_space_left;
};

struct spi_dma_run {
  uint32_t addr;
  uint32_t len;
  uint16_t step;
};

static __itcm void lpspi_arm_rx_water(const struct spi_lpspi_config* cfg, uint32_t remaining, uint32_t ceiling);
static int lpspi_delay_field(uint32_t ns, uint32_t clk_khz, uint32_t* field);

static __itcm void lpspi_tx_fill(const struct spi_lpspi_config* cfg, struct spi_lpspi_data* d) {
  while(d->tx_left && (LPSPI_FSR_TXCOUNT(*lpspi_reg(cfg->base, LPSPI_FSR)) < SPI_TX_PRIME_MAX)) {
    uint8_t b = d->fill;
    if(d->tx_data_left) {
      b = *d->tx_p++;
      d->tx_data_left--;
    }

    *lpspi_reg(cfg->base, LPSPI_TDR) = b;
    d->tx_left--;
    if(d->tx_left == 0u) {
      *lpspi_reg(cfg->base, LPSPI_TCR) = d->tcr_template;
    }
  }
}

static __itcm void lpspi_fifo_isr(void* arg) {
  const struct device* dev = arg;
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;

  while(LPSPI_FSR_RXCOUNT(*lpspi_reg(cfg->base, LPSPI_FSR)) && d->rx_left) {
    uint8_t b = (uint8_t)*lpspi_reg(cfg->base, LPSPI_RDR);
    if(d->rx_space_left) {
      *d->rx_p++ = b;
      d->rx_space_left--;
    }
    d->rx_left--;
  }

  lpspi_tx_fill(cfg, d);

  if(d->rx_left) {
    lpspi_arm_rx_water(cfg, d->rx_left, d->water_ceiling);
  }

  if(d->tx_left == 0u) {
    *lpspi_reg(cfg->base, LPSPI_IER) = LPSPI_IER_RDIE;
  }

  if(d->rx_left == 0u) {
    *lpspi_reg(cfg->base, LPSPI_IER) = 0;
    if(sem_give_from_isr(&d->done) == 1) {
      SCB_ICSR = ICSR_PENDSVSET;
    }
  }
}

static __itcm void lpspi_dma_done(uint8_t ch, void* arg) {
  (void)ch;
  const struct device* dev = arg;
  struct spi_lpspi_data* d = dev->data;
  if(sem_give_from_isr(&d->done) == 1) {
    SCB_ICSR = ICSR_PENDSVSET;
  }
}

static int lpspi_apply(const struct device* dev, const struct spi_peripheral_config* c) {
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;

  /* RM CCR[SCKDIV]: SCK period = (SCKDIV + 2) x 2^PRESCALE root cycles, so root / 2 max */
  if(c->sck_hz == 0u || c->sck_hz > LPSPI_CLK_ROOT_HZ / 2u || c->cs_hold_ns == 0u || c->mode > 3u || c->pcs > 3u) {
    return -1;
  }

  if(d->active == c) {
    return 0;
  }

  uint32_t p =0;
  uint32_t div = 0;
  for(p = 0; p < 8u; p++) {
    uint32_t step = (1u << p) * c->sck_hz;
    div = (LPSPI_CLK_ROOT_HZ + step - 1u) / step;
    if(div >= 2u && div <= 257u) {
      break;
    }
  }

  if(p == 8u) {
    return -1;
  }

  uint32_t clk_khz = (LPSPI_CLK_ROOT_HZ / (1u << p)) / 1000u;
  uint32_t half_ns = (500000000u + c->sck_hz - 1u) / c->sck_hz;
  uint32_t gap_ns = (c->word_gap_ns > half_ns) ? c->word_gap_ns : half_ns;
  uint32_t dbt, pcssck, sckpcs;
  if(lpspi_delay_field(gap_ns, clk_khz, &dbt)
     || lpspi_delay_field(c->cs_setup_ns, clk_khz, &pcssck)
     || lpspi_delay_field(c->cs_hold_ns, clk_khz, &sckpcs)) {
    return -1;
  }

  *lpspi_reg(cfg->base, LPSPI_CR) = 0;
  uint32_t cfgr1 = LPSPI_CFGR1_MASTER;

  if(c->cs_active_high) {
    cfgr1 |= LPSPI_CFGR1_PCSPOL(1u << c->pcs);
  }
  *lpspi_reg(cfg->base, LPSPI_CFGR1) = cfgr1;
  *lpspi_reg(cfg->base, LPSPI_CCR) = LPSPI_CCR_SCKDIV(div - 2u)
                                    | LPSPI_CCR_DBT(dbt) /* RM CCR[DBT]: CONT word gap, last SCK edge to next first, DBT+1 cyc */
                                    | LPSPI_CCR_PCSSCK(pcssck)
                                    | LPSPI_CCR_SCKPCS(sckpcs);
  uint32_t tcr = LPSPI_TCR_FRAMESZ(SPI_FRAME_BITS) | LPSPI_TCR_PRESCALE(p) | LPSPI_TCR_PCS(c->pcs);

  if(c->mode & 2u) {
    tcr |= LPSPI_TCR_CPOL;
  }
  if(c->mode & 1u) {
    tcr |= LPSPI_TCR_CPHA;
  }
  d->tcr_template = tcr;
  d->fill = c->fill_byte;
  cfg->scratch->fill = c->fill_byte;
  d->active = c;
  *lpspi_reg(cfg->base, LPSPI_CR) = LPSPI_CR_RTF | LPSPI_CR_RRF | LPSPI_CR_MEN;
  return 0;
}

static int lpspi_set_transport(const struct device* dev, uint8_t transport, uint8_t rx_water) {
  struct spi_lpspi_data* d = dev->data;
  if(transport > SPI_XFER_DMA) {
    return -1;
  }

  mutex_lock(&d->bus, WAIT_FOREVER);
  d->transport = transport;
  d->rx_water = rx_water;
  mutex_unlock(&d->bus);

  return 0;
}

static int lpspi_bus_lock(const struct device* dev, uint32_t timeout) {
  struct spi_lpspi_data* d = dev->data;
  return mutex_lock(&d->bus, timeout);
}

static int lpspi_bus_unlock(const struct device* dev) {
  struct spi_lpspi_data* d = dev->data;
  return mutex_unlock(&d->bus);
}

static int lpspi_delay_field(uint32_t ns, uint32_t clk_khz, uint32_t* field) {
  if(ns > (SPI_DELAY_MAX_CYC * 1000000u) / clk_khz) {
    return -1;
  }

  uint32_t cycles = ((ns * clk_khz) + 999999u) / 1000000u;
  if(cycles < 1u) {
    cycles = 1u;
  }

  *field = cycles - 1u;
  return 0;
}

static uint32_t lpspi_timeout_ms(uint32_t frames, uint32_t sck_hz) {
  uint32_t khz = sck_hz / 1000u;
  if(khz == 0u) {
    khz = 1u;
  }
  uint32_t wire_ms = (frames * SPI_FRAME_BITS) / khz;
  return 2u * wire_ms + SPI_XFER_TIMEOUT_PAD_MS;
}

static __itcm void lpspi_arm_rx_water(const struct spi_lpspi_config* cfg, uint32_t remaining, uint32_t ceiling) {
  uint32_t w = (remaining > ceiling) ? ceiling : (remaining - 1u);
  *lpspi_reg(cfg->base, LPSPI_FCR) = LPSPI_FCR_RXWATER(w) | LPSPI_FCR_TXWATER(SPI_TX_WATER);
}

static void lpspi_cmd(const struct spi_lpspi_config* cfg, uint32_t tcr) {
  while(LPSPI_FSR_TXCOUNT(*lpspi_reg(cfg->base, LPSPI_FSR)) >= SPI_CMD_FIFO_MAX) {
  }
  *lpspi_reg(cfg->base, LPSPI_TCR) = tcr;
}

static int lpspi_xfer_poll(const struct device* dev, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;
  uint32_t frames = (tx_len > rx_len) ? tx_len : rx_len;
  uint32_t sent = 0;
  uint32_t got = 0;
  *lpspi_reg(cfg->base, LPSPI_FCR) = 0;
  lpspi_cmd(cfg, d->tcr_template | LPSPI_TCR_CONT);

  while(got < frames) {
    if(sent < frames && LPSPI_FSR_TXCOUNT(*lpspi_reg(cfg->base, LPSPI_FSR)) < SPI_TX_PRIME_MAX) {
      *lpspi_reg(cfg->base, LPSPI_TDR) = (sent < tx_len) ? tx[sent] : d->fill;
      sent++;
      if(sent == frames) {
        lpspi_cmd(cfg, d->tcr_template);
      }
    }

    if(LPSPI_FSR_RXCOUNT(*lpspi_reg(cfg->base, LPSPI_FSR))) {
      uint8_t b = (uint8_t)*lpspi_reg(cfg->base, LPSPI_RDR);
      if(got < rx_len) {
        rx[got] = b;
      }
      got++;
    }
  }

  while(*lpspi_reg(cfg->base, LPSPI_SR) & LPSPI_SR_MBF) {
  }

  return 0;
}

static void lpspi_abort(const struct spi_lpspi_config* cfg, struct spi_lpspi_data* d) {
  *lpspi_reg(cfg->base, LPSPI_IER) = 0;
  *lpspi_reg(cfg->base, LPSPI_DER) = 0;
  EDMA_CERQ = cfg->rx_ch;
  EDMA_CERQ = cfg->tx_ch;
  EDMA_CINT = cfg->rx_ch;
  *lpspi_reg(cfg->base, LPSPI_CR) = LPSPI_CR_RST; /* RM LPSPI CR[RST]: resets logic and all registers except CR */
  *lpspi_reg(cfg->base, LPSPI_CR) = 0;
  sem_take(&d->done, 0u);
  d->active = (const struct spi_peripheral_config*)0;
}

static int lpspi_xfer_irq(const struct device* dev, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;
  uint32_t frames = (tx_len > rx_len) ? tx_len : rx_len;
  d->tx_p = tx;
  d->rx_p = rx;
  d->tx_left = frames;
  d->rx_left = frames;
  d->tx_data_left = tx_len;
  d->rx_space_left = rx_len;
  d->water_ceiling = d->rx_water ? (uint8_t)(d->rx_water - 1u) : (uint8_t)(SPI_DEFAULT_WATER - 1u);

  lpspi_arm_rx_water(cfg, frames, d->water_ceiling);
  lpspi_cmd(cfg, d->tcr_template | LPSPI_TCR_CONT);
  lpspi_tx_fill(cfg, d);

  *lpspi_reg(cfg->base, LPSPI_IER) = LPSPI_IER_RDIE | (d->tx_left ? LPSPI_IER_TDIE : 0u);
  if(sem_take(&d->done, lpspi_timeout_ms(frames, d->active->sck_hz)) != 1) {
    lpspi_abort(cfg, d);
    return -1;
  }

  while(*lpspi_reg(cfg->base, LPSPI_SR) & LPSPI_SR_MBF) {
  }

  return 0;
}

static int lpspi_dma_chain(edma_tcd_t* t, const struct spi_dma_run* runs, uint32_t reg_addr, int is_rx) {
  uint32_t n_segs = 0;
  for(uint32_t r = 0; r < 2u; r++) {
    uint32_t cursor = runs[r].addr;
    uint32_t run_left = runs[r].len;

    while(run_left) {
      uint32_t seg_frames = (run_left > SPI_DMA_SEG_MAX) ? SPI_DMA_SEG_MAX : run_left;
      if(n_segs >= CONFIG_SPI_DMA_SEGS) {
        return -1;
      }

      struct dma_cfg c = {
        .saddr = is_rx ? reg_addr : cursor,
        .daddr = is_rx ? cursor : reg_addr,
        .soff = is_rx ? 0 : runs[r].step,
        .doff = is_rx ? runs[r].step : 0,
        .nbytes = 1u,
        .iter = (uint16_t)seg_frames,
        .int_major = 0u,
      };

      dma_build_tcd(&t[n_segs], &c, 0, 0u);
      n_segs++;
      if(runs[r].step) {
        cursor += seg_frames;
      }
      run_left -= seg_frames;
    }
  }

  for(uint32_t i = 0; i + 1u < n_segs; i++) {
    t[i].DLASTSGA = (int32_t)(uint32_t)&t[i + 1u];
    t[i].CSR |= (uint16_t)EDMA_CSR_ESG;
  }

  t[n_segs - 1u].CSR |= (uint16_t)EDMA_CSR_DREQ;
  if(is_rx) {
    t[n_segs - 1u].CSR |= (uint16_t)EDMA_CSR_INTMAJOR;
  }

  return (int)n_segs;
}

static int lpspi_dma_append_end(const struct spi_lpspi_config* cfg, struct spi_lpspi_data* d, int n) {
  if(n < 1 || (uint32_t)n >= CONFIG_SPI_DMA_SEGS) {
    return -1;
  }

  edma_tcd_t* t = cfg->tx_tcds;
  cfg->scratch->end_cmd = d->tcr_template;
  struct dma_cfg c = {
    .saddr = (uint32_t)(uintptr_t)&cfg->scratch->end_cmd,
    .daddr = (uint32_t)(cfg->base + LPSPI_TCR),
    .soff = 0,
    .doff = 0,
    .nbytes = 4u,
    .iter = 1u,
    .int_major = 0u,
  };

  dma_build_tcd(&t[n], &c, 0, (uint16_t)EDMA_CSR_DREQ);
  t[n].ATTR = (uint16_t)(EDMA_ATTR_SSIZE_32 | EDMA_ATTR_DSIZE_32);
  t[n - 1].DLASTSGA = (int32_t)(uint32_t)&t[n];
  t[n - 1].CSR = (uint16_t)((t[n - 1].CSR & ~(uint16_t)EDMA_CSR_DREQ) | EDMA_CSR_ESG);
  return n + 1;
}

static int lpspi_xfer_dma(const struct device* dev, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;
  uint32_t frames = (tx_len > rx_len) ? tx_len  : rx_len;

  if(!dma_resident(tx, tx_len) || !dma_resident(rx, rx_len)) {
    return SPI_ERR_NOT_DMA_SAFE;
  }

  struct spi_dma_run tx_runs[2] = {
    { .addr = (uint32_t)(uintptr_t)tx, .len = tx_len, .step = 1 },
    { .addr = (uint32_t)(uintptr_t)&cfg->scratch->fill, .len = frames - tx_len, .step = 0 },
  };
  struct spi_dma_run rx_runs[2] = {
    { .addr = (uint32_t)(uintptr_t)rx, .len = rx_len, .step = 1 },
    { .addr = (uint32_t)(uintptr_t)&cfg->scratch->sink, .len = frames - rx_len, .step = 0 },
  };

  int tn = lpspi_dma_chain(cfg->tx_tcds, tx_runs, (uint32_t)(cfg->base + LPSPI_TDR), 0);
  int rn = lpspi_dma_chain(cfg->rx_tcds, rx_runs, (uint32_t)(cfg->base + LPSPI_RDR), 1);
  if(tn < 0 || rn < 0 || lpspi_dma_append_end(cfg, d, tn) < 0) {
    return -1;
  }

  dma_set_callback(cfg->rx_ch, lpspi_dma_done, (void*)dev);
  dma_chain_load(cfg->rx_ch, &cfg->rx_tcds[0]);
  dma_chain_load(cfg->tx_ch, &cfg->tx_tcds[0]);
  __asm volatile ("dsb" ::: "memory");

  dma_route(cfg->rx_ch, cfg->rx_dmamux_slot);
  dma_route(cfg->tx_ch, cfg->tx_dmamux_slot);
  *lpspi_reg(cfg->base, LPSPI_FCR) = 0;
  lpspi_cmd(cfg, d->tcr_template | LPSPI_TCR_CONT);
  *lpspi_reg(cfg->base, LPSPI_DER) = LPSPI_DER_RDDE | LPSPI_DER_TDDE;
  dma_start(cfg->rx_ch);
  dma_start(cfg->tx_ch);
  int done = sem_take(&d->done, lpspi_timeout_ms(frames, d->active->sck_hz));
  *lpspi_reg(cfg->base, LPSPI_DER) = 0;

  if(done != 1) {
    lpspi_abort(cfg, d);
    return -1;
  }

  while(*lpspi_reg(cfg->base, LPSPI_SR) & LPSPI_SR_MBF) {
  }

  return 0;
}

static int lpspi_transceive(const struct device* dev, const struct spi_peripheral_config* c,
                            const void* tx, uint32_t tx_len, void* rx, uint32_t rx_len) {
  struct spi_lpspi_data* d = dev->data;
  if((tx_len == 0u && rx_len == 0u) || (tx == (const void*)0 && tx_len) || (rx == (void*)0 && rx_len)) {
    return -1;
  }

  mutex_lock(&d->bus, WAIT_FOREVER);
  if(lpspi_apply(dev, c)) {
    mutex_unlock(&d->bus);
    return -1;
  }

  int rc;
  if(d->transport == SPI_XFER_DMA) {
    rc = lpspi_xfer_dma(dev, tx, tx_len, rx, rx_len);
  } else if(d->transport == SPI_XFER_IRQ) {
    rc = lpspi_xfer_irq(dev, tx, tx_len, rx, rx_len);
  } else {
    rc = lpspi_xfer_poll(dev, tx, tx_len, rx, rx_len);
  }

  mutex_unlock(&d->bus);
  return rc;
}

static int lpspi_clock_root(void) {
  uint32_t pll = CCM_ANALOG_PLL_SYS & (CCM_ANALOG_PLL_SYS_LOCK | CCM_ANALOG_PLL_SYS_BYPASS
                                       | CCM_ANALOG_PLL_SYS_POWERDOWN | CCM_ANALOG_PLL_SYS_DIV_SELECT);
  if(pll != (CCM_ANALOG_PLL_SYS_LOCK | CCM_ANALOG_PLL_SYS_DIV_SELECT)) {
    return -1;
  }

  uint32_t want = CCM_CBCMR_LPSPI_CLK_SEL(LPSPI_CLK_ROOT_SEL) | CCM_CBCMR_LPSPI_PODF(LPSPI_CLK_ROOT_PODF);
  if((CCM_CBCMR & CCM_CBCMR_LPSPI_MASK) != want) {
    CCM_CCGR1 &= ~(CCM_CCGR1_LPSPI1 | CCM_CCGR1_LPSPI2 | CCM_CCGR1_LPSPI3 | CCM_CCGR1_LPSPI4);
    CCM_CBCMR = (CCM_CBCMR & ~CCM_CBCMR_LPSPI_MASK) | want;
  }

  return 0;
}

static int spi_lpspi_init(const struct device* dev) {
  const struct spi_lpspi_config* cfg = dev->config;
  struct spi_lpspi_data* d = dev->data;

  if(lpspi_clock_root()) {
    return -1;
  }

  *cfg->ccgr |= cfg->ccgr_mask;
  *lpspi_reg(cfg->base, LPSPI_CR) = LPSPI_CR_RST;
  *lpspi_reg(cfg->base, LPSPI_CR) = 0;
  *lpspi_reg(cfg->base, LPSPI_CFGR1) = LPSPI_CFGR1_MASTER;

  init_mutex_recursive(&d->bus);
  sem_init(&d->done, 0, 1);

  d->active = (const struct spi_peripheral_config*)0;
  d->transport = SPI_XFER_POLL;
  d->rx_water = 0u;
  driver_irq_connect(cfg->irq, lpspi_fifo_isr, (void*)dev);
  driver_irq_enable(cfg->irq, 0x80);

  return 0;
}

static const struct spi_driver_api spi_lpspi_api = {
  .spi_transceive = lpspi_transceive,
  .spi_set_transport = lpspi_set_transport,
  .spi_bus_lock = lpspi_bus_lock,
  .spi_bus_unlock = lpspi_bus_unlock,
};

static edma_tcd_t spi3_rx_tcds[CONFIG_SPI_DMA_SEGS] __attribute__((aligned(EDMA_TCD_ALIGN), section(".ocram_dma")));
static edma_tcd_t spi3_tx_tcds[CONFIG_SPI_DMA_SEGS] __attribute__((aligned(EDMA_TCD_ALIGN), section(".ocram_dma")));
static struct spi_dma_scratch spi3_scratch __attribute__((section(".ocram_dma")));

static const struct spi_lpspi_config spi3_cfg = {
  .base = LPSPI3_BASE,
  .irq = LPSPI3_IRQ,
  .rx_ch = 4u,
  .tx_ch = 5u,
  .rx_dmamux_slot = DMAMUX_SRC_LPSPI3_RX,
  .tx_dmamux_slot = DMAMUX_SRC_LPSPI3_TX,
  .ccgr = &CCM_CCGR1,
  .ccgr_mask = CCM_CCGR1_LPSPI3,
  .rx_tcds = spi3_rx_tcds,
  .tx_tcds = spi3_tx_tcds,
  .scratch = &spi3_scratch,
};

static struct spi_lpspi_data spi3_data;

DEVICE_DECLARE(edma0);
static const struct device* const spi3_deps[] = { DEVICE_REF(edma0), 0};

DEVICE_DEFINE(spi3, "spi3", &spi3_data, &spi3_cfg, &spi_lpspi_api, spi_lpspi_init,
              0, 0, spi3_deps, DEVICE_LEVEL_PRE_KERNEL, 31);

#if CONFIG_SPI4

static edma_tcd_t spi4_rx_tcds[CONFIG_SPI_DMA_SEGS] __attribute__((aligned(EDMA_TCD_ALIGN), section(".ocram_dma")));
static edma_tcd_t spi4_tx_tcds[CONFIG_SPI_DMA_SEGS] __attribute__((aligned(EDMA_TCD_ALIGN), section(".ocram_dma")));
static struct spi_dma_scratch spi4_scratch __attribute__((section(".ocram_dma")));

static const struct spi_lpspi_config spi4_cfg = {
  .base = LPSPI4_BASE,
  .irq = LPSPI4_IRQ,
  .rx_ch = 8u,
  .tx_ch = 9u,
  .rx_dmamux_slot = DMAMUX_SRC_LPSPI4_RX,
  .tx_dmamux_slot = DMAMUX_SRC_LPSPI4_TX,
  .ccgr = &CCM_CCGR1,
  .ccgr_mask = CCM_CCGR1_LPSPI4,
  .rx_tcds = spi4_rx_tcds,
  .tx_tcds = spi4_tx_tcds,
  .scratch = &spi4_scratch,
};

static struct spi_lpspi_data spi4_data;
static const struct device* const spi4_deps[] = { DEVICE_REF(edma0), 0};

DEVICE_DEFINE(spi4, "spi4", &spi4_data, &spi4_cfg, &spi_lpspi_api, spi_lpspi_init,
              0, 0, spi4_deps, DEVICE_LEVEL_PRE_KERNEL, 32);
#endif
