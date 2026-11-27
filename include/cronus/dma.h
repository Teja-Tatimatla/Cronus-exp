#pragma once

#include <stdint.h>
#include <cm7.h>
#include <imxrt1062.h>

#define NUM_DMA_CH 32u

typedef void (*dma_cb_fn)(uint8_t ch, void* arg);

struct dma_cfg {
  uint32_t saddr;
  uint32_t daddr;
  int16_t soff;
  int16_t doff;
  uint32_t nbytes;
  uint16_t iter;
  uint8_t dmamux_slot;
  uint8_t int_major;
};

int dma_configure(uint8_t ch, const struct dma_cfg* c);
void dma_start(uint8_t ch);
int dma_set_callback(uint8_t ch, dma_cb_fn fn, void* arg);
void dma_build_tcd(edma_tcd_t* t, const struct dma_cfg* c, int32_t dlastsga, uint16_t csr_extra);
int dma_chain_load(uint8_t ch, const edma_tcd_t* first);
void dma_route(uint8_t ch, uint8_t dmamux_slot);

#define EDMA_TCD_ALIGN 32u  /* RM eDMA TCD: DLASTSGA[4:0] are zero, so software descriptors are 32-byte aligned */

#define DMA_SAFE(name, sz)  \
  static uint8_t name[sz] __attribute__((section(".ocram_dma")))

extern uint8_t __ocram_dma_start, __ocram_dma_end;

static inline int dma_resident(const void* p, uint32_t len) {
  if(p == (const void*)0) {
    return 1;
  }
  uintptr_t a = (uintptr_t)p;
  return a >= (uintptr_t)&__ocram_dma_start && (a + len) <= (uintptr_t)&__ocram_dma_end;
}
