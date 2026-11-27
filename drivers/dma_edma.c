#include <stdint.h>

#include <cronus/device.h>
#include <cronus/dma.h>
#include <cronus/irq.h>
#include <cm7.h>
#include <imxrt1062.h>

_Static_assert(sizeof(edma_tcd_t) == 32u, "tcd layout");

struct dma_slot {
  dma_cb_fn fn;
  void* arg;
};

static volatile struct dma_slot dma_cbs[NUM_DMA_CH];

static __itcm void edma_isr(void* arg) {
  (void)arg;
  uint32_t ints = EDMA_INT;
  while(ints) {
    uint32_t ch = (uint32_t)__builtin_ctz(ints);
    EDMA_CINT = (uint8_t)ch;
    dma_cb_fn fn = dma_cbs[ch].fn;
    void* cbarg = dma_cbs[ch].arg;
    if(fn) {
      fn((uint8_t)ch, cbarg);
    }
    ints &= ints - 1u;
  }
}

void dma_build_tcd(edma_tcd_t* t, const struct dma_cfg* c, int32_t dlastsga, uint16_t csr_extra) {
  t->SADDR = c->saddr;
  t->SOFF = (uint16_t)c->soff;
  t->ATTR = (uint16_t)(EDMA_ATTR_SSIZE_8 | EDMA_ATTR_DSIZE_8);
  t->NBYTES = c->nbytes;
  t->SLAST = 0;
  t->DADDR = c->daddr;
  t->DOFF = (uint16_t)c->doff;
  t->CITER = c->iter;
  t->DLASTSGA = dlastsga;
  t->CSR = (uint16_t)((c->int_major ? EDMA_CSR_INTMAJOR : 0u) | csr_extra);
  t->BITER = c->iter;
}

int dma_configure(uint8_t ch, const struct dma_cfg* c) {
  if(ch >= NUM_DMA_CH || c == (const struct dma_cfg*)0 || c->iter > EDMA_ITER_MAX) {
    return -1;
  }

  DMAMUX_CHCFG(ch) = 0;
  EDMA_CERQ = ch;
  EDMA_CINT = ch;
  EDMA_CDNE = ch;
  edma_tcd_t t;
  dma_build_tcd(&t, c, 0, EDMA_CSR_DREQ);
  *EDMA_TCD(ch) = t;
  DMAMUX_CHCFG(ch) = DMAMUX_ENBL | c->dmamux_slot;
  return 0;
}

void dma_start(uint8_t ch) {
  EDMA_SERQ = ch;
}

void dma_route(uint8_t ch, uint8_t dmamux_slot) {
  DMAMUX_CHCFG(ch) = DMAMUX_ENBL | dmamux_slot;
}

int dma_set_callback(uint8_t ch, dma_cb_fn fn, void* arg) {
  if(ch >= NUM_DMA_CH) {
    return -1;
  }

  dma_cbs[ch].arg = arg;
  dma_cbs[ch].fn = fn;
  return 0;
}

int dma_chain_load(uint8_t ch, const edma_tcd_t* first) {
  if(ch >= NUM_DMA_CH || first == (const edma_tcd_t*)0) {
    return -1;
  }

  DMAMUX_CHCFG(ch) = 0;
  EDMA_CERQ = ch;
  EDMA_CINT = ch;
  EDMA_CDNE = ch;
  *EDMA_TCD(ch) = *first;
  return 0;
}

static int dma_edma_init(const struct device* dev) {
  (void)dev;
  CCM_CCGR5 |= CCM_CCGR5_EDMA;
  for(uint32_t irq = 0; irq < 16u; irq++) {
    driver_irq_connect(irq, edma_isr, 0);
    driver_irq_enable((uint32_t)irq, 0x80);
  }
  return 0;
}

DEVICE_DEFINE(edma0, "edma0", 0, 0, 0, dma_edma_init,
              0, 0, 0, DEVICE_LEVEL_PRE_KERNEL, 25);
