#include <stdint.h>

#include <cronus/device.h>
#include <cronus/pinctrl.h>
#include <cronus/dma.h>
#include <cronus/spi.h>
#include <cronus/imu.h>
#include <cronus/fusion.h>
#include <cronus/sem.h>
#include <cronus/tasks.h>
#include <cronus/config.h>
#include <cronus/cstrings.h>
#include <cronus/gpio.h>
#include <cronus/uart.h>
#include <board.h>
#include <board_spi.h>
#include <board_imu.h>
#include <imxrt1062.h>
#include <cm7.h>
#include <clock.h>
#include <lpm.h>
#include <fpu.h>
#include <dwt.h>
#include <mpu.h>
#include <cache.h>
#include <gpt.h>
#include <cronus/timer.h>

#define DEMO 9

extern void uart_dma_init(void);
extern int uart_write_dma(const void* buf, uint32_t len);


#define STACK_SIZE 256
#define FUSION_STACK_SIZE 512

static uint32_t stack_td[CONFIG_TIMER_TASK_STACK] __attribute__((aligned(32)));
static uint32_t stack_mon[STACK_SIZE] __attribute__((aligned(32)));
static uint32_t stack_init[STACK_SIZE] __attribute__((aligned(32)));
#if DEMO == 6 || DEMO == 9 || DEMO == 10
static uint32_t stack_a[FUSION_STACK_SIZE] __attribute__((aligned(32)));
#else
static uint32_t stack_a[STACK_SIZE] __attribute__((aligned(32)));
#endif
static uint32_t stack_b[STACK_SIZE] __attribute__((aligned(32)));
static uint32_t stack_c[STACK_SIZE] __attribute__((aligned(32)));
#if DEMO == 8
static uint32_t stack_d[STACK_SIZE] __attribute__((aligned(32)));
#endif

static void monitor_task(void) {
  while(1) {
    task_reporter();
    task_delay(1000);
  }
}

static void start_demo(void);

static void devinit_task(void) {
  int failed = init_device(DEVICE_LEVEL_POST_KERNEL);
  uart_printf("post-kernel init done, %d failed/skipped\r\n", failed);
  start_demo();
  task_delete(get_task_handle());
}

static void u32_dec(char* out, uint32_t v) {
  char tmp[11];
  uint32_t n = 0;
  do {
    tmp[n++] = (char)('0' + (v % 10u));
    v /= 10u;
  } while(v);
  uint32_t i = 0;
  while(n) {
    out[i++] = tmp[--n];
  }
  out[i] = 0;
}

#if DEMO == 6 || DEMO == 10

static void fixed_dec(char* out, float v, uint32_t places) {
  uint32_t unit = 1u;
  for(uint32_t p = 0; p < places; p++) {
    unit *= 10u;
  }
  float a = v < 0.0f ? -v : v;
  uint32_t whole = (uint32_t)a;
  uint32_t frac = (uint32_t)((a - (float)whole) * (float)unit + 0.5f);
  if(frac >= unit) {
    whole++;
    frac -= unit;
  }
  uint32_t n = 0;
  if(v < 0.0f && (whole != 0u || frac != 0u)) {
    out[n++] = '-';
  }
  u32_dec(&out[n], whole);
  n += cr_strlen(&out[n]);
  if(places > 0u) {
    out[n++] = '.';
    for(uint32_t p = unit / 10u; p > 0u; p /= 10u) {
      out[n++] = (char)('0' + (frac / p) % 10u);
    }
  }
  out[n] = 0;
}

#endif

static const struct spi_peripheral_config imu_spi = ICM20948_SPI(SPI3_PCS_IMU);

#if DEMO == 6 || DEMO == 9

static void apply_board_accel_cal(struct fusion* f) {
  static const float off[3] = BOARD_ACCEL_OFFSET_G;
  static const float scale[3] = BOARD_ACCEL_SCALE;
  if(fusion_set_accel_cal(f, off, scale)) {
    uart_printf("board_imu.h accelerometer constants refused as implausible; running uncalibrated\r\n");
  }
}

#endif

#if DEMO == 1

static volatile uint32_t d1_count[2];

static void d1_cb(const struct device* dev, uint32_t pin, void* arg) {
  (void)dev;
  (void)arg;
  d1_count[pin - 20u]++;
}

static void d1_task(void) {
  const struct device* g1 = get_device("gpio1");
  const struct device* g6 = get_device("gpio6");
  gpio_pin_configure(g6, 23, GPIO_DIR_OUTPUT);
  gpio_pin_configure(g1, 20, GPIO_DIR_INPOT);
  gpio_pin_configure(g1, 21, GPIO_DIR_INPOT);
  gpio_pin_set_callback(g1, 20, d1_cb, 0);
  gpio_pin_set_callback(g1, 21, d1_cb, 0);
  gpio_pin_interrupt_configure(g1, 20, GPIO_INT_EDGE_RISING);
  gpio_pin_interrupt_configure(g1, 21, GPIO_INT_EDGE_RISING);
  uart_printf("refusal on gpio2: rc=%d\r\n",
              gpio_pin_interrupt_configure(get_device("gpio2"), 3, GPIO_INT_EDGE_RISING));
  for(int i = 0; i < 5; i++) {
    gpio_pin_set(g6, 23, 1);
    task_delay(50);
    gpio_pin_set(g6, 23, 0);
    task_delay(50);
  }
  uart_printf("edges=5 pin40=%u pin41=%u (one port IRQ, two callbacks each edge)\r\n",
              (unsigned)d1_count[0], (unsigned)d1_count[1]);
  while(1) {
    task_delay(10000);
  }
}

#elif DEMO == 2

static void d2_task(void) {
  const struct device* spi = get_device("spi3");
  spi_set_transport(spi, SPI_XFER_POLL, 0u);
  uart_printf("PARAM=%u (fifo depths, read not guessed)\r\n",
              (unsigned)*lpspi_reg(LPSPI3_BASE, LPSPI_PARAM));
  uint8_t tx[2] = { 0x80u, 0xFFu };
  uint8_t rx[2] = { 0, 0 };
  spi_transceive(spi, &imu_spi, tx, 2u, rx, 2u);
  uart_printf("WHO_AM_I=%u (expect 234) \r\n",
              (unsigned)rx[1]);
  while(1) {
    task_delay(10000);
  }
}

#elif DEMO == 3 || DEMO == 4

DMA_SAFE(d34_tx, 13u);
DMA_SAFE(d34_rx, 13u);
#if DEMO == 4
DMA_SAFE(d4_big, 40000u);
#endif

static void d34_task(void) {
  const struct device* spi = get_device("spi3");
  d34_tx[0] = 0x80u | 0x00u; /* DS-000189 §8.1: bank 0 WHO_AM_I */
  for(int i = 1; i < 13; i++) {
    d34_tx[i] = 0xFFu;
  }
  for(int pass = 0; pass < 2; pass++) {
    spi_set_transport(spi, (DEMO == 3) ? SPI_XFER_IRQ : SPI_XFER_DMA,
                      (pass == 0) ? 1u : 0u);
    uint32_t t0 = DWT_CYCCNT;
    for(int n = 0; n < 100; n++) {
      spi_transceive(spi, &imu_spi, d34_tx, 13u, d34_rx, 13u);
    }
    uint32_t cyc = DWT_CYCCNT - t0;
    uart_printf("%s 100x13B: %u cycles, WHO_AM_I=%u\r\n",
                pass ? "water auto" : "water 1  ", (unsigned)cyc, (unsigned)d34_rx[1]);
  }
#if DEMO == 4
  uint8_t stack_buf[4];
  uart_printf("stack buffer under DMA policy: rc=%d (outside .ocram_dma: refused, bus untouched)\r\n",
              spi_transceive(spi, &imu_spi, 0, 0u, stack_buf, 4u));
  uint32_t t0 = DWT_CYCCNT;
  int rc = spi_transceive(spi, &imu_spi, d34_tx, 1u, d4_big, 40000u);
  uint32_t dt = DWT_CYCCNT - t0;
  uart_printf("40000B zero-copy read: rc=%d in %u us (rx = 2 TCDs engine-chained)\r\n",
              rc, (unsigned)(dt / 600u));
#endif
  while(1) {
    task_delay(10000);
  }
}

#elif DEMO == 5

DMA_SAFE(d5_tx, 13u);
DMA_SAFE(d5_rx, 13u);

static void d5_task(void) {
  const struct device* spi = get_device("spi3");
  static const char* names[3] = { "poll      ", "irq       ", "dma       " };
  uint32_t cyc[3];
  d5_tx[0] = 0x80u | 0x2Du;
  for(int i = 1; i < 13; i++) {
    d5_tx[i] = 0xFFu;
  }
  for(uint8_t t = 0; t < 3; t++) {
    spi_set_transport(spi, t, 0u);
    uint32_t t0 = DWT_CYCCNT;
    for(int n = 0; n < 100; n++) {
      spi_transceive(spi, &imu_spi, d5_tx, 13u, d5_rx, 13u);
    }
    cyc[t] = (DWT_CYCCNT - t0) / 100u;
  }
  static char table[256];
  uint32_t pos = 0;
  const char* hdr = "transport cycles/xfer\r\n";
  cr_memcpy(&table[pos], hdr, cr_strlen(hdr));
  pos += cr_strlen(hdr);
  for(int t = 0; t < 3; t++) {
    char num[12];
    uint32_t len = cr_strlen(names[t]);
    cr_memcpy(&table[pos], names[t], len);
    pos += len;
    u32_dec(num, cyc[t]);
    len = cr_strlen(num);
    cr_memcpy(&table[pos], num, len);
    pos += len;
    table[pos++] = '\r';
    table[pos++] = '\n';
  }
  uart_write_dma(table, pos);
  while(1) {
    task_delay(10000);
  }
}

#elif DEMO == 6

static volatile uint32_t d6_stress;

static void fpu_stress(void) {
  float x = 1.0001f;
  while(1) {
    for(int i = 0; i < 400; i++) {
      x = x * 1.0000091f + 0.00001f;
      if(x > 2.0f) {
        x -= 1.0f;
      }
    }
    d6_stress++;
    task_delay(3);
  }
}

static void d6_task(void) {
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
  apply_board_accel_cal(&fus);
  struct imu_sample smp;
  uint32_t n = 0;
  while(1) {
    imu_wait_data(imu, WAIT_FOREVER);
    GPIO6_DR ^= SCOPE_PIN_16;
    imu_read(imu, &smp);
    fusion_update(&fus, &smp, imu_sample_period_s(imu));
    if(++n % 100u == 0u) {
      float roll, pitch, yaw;
      fusion_euler(&fus, &roll, &pitch, &yaw);
      char r[16], p[16];
      fixed_dec(r, roll, 2u);
      fixed_dec(p, pitch, 2u);
      uart_printf("roll=%s pitch=%s yaw=%d gcal=%u bias=%d,%d,%d mdps stress=%u\r\n",
                  r, p, (int)yaw, (unsigned)fus.gyro_cal,
                  (int)(fus.gyro_bias[0] * 1000.0f), (int)(fus.gyro_bias[1] * 1000.0f),
                  (int)(fus.gyro_bias[2] * 1000.0f), (unsigned)d6_stress);
    }
  }
}

#elif DEMO == 7

#define D7_LOOPS 6u
_Static_assert(D7_LOOPS >= 3u, "the last descriptor is rewritten two loops ahead");

DMA_SAFE(sg_buf_a, 32u);
DMA_SAFE(sg_buf_b, 32u);
static edma_tcd_t sg_ring[2] __attribute__((aligned(EDMA_TCD_ALIGN), section(".ocram_dma")));
static volatile uint32_t sg_done;

static void sg_cb(uint8_t ch, void* arg) {
  (void)ch;
  (void)arg;
  if(++sg_done == D7_LOOPS - 2u) {
    edma_tcd_t* last = &sg_ring[(D7_LOOPS - 1u) & 1u];
    last->CSR = (uint16_t)((last->CSR & ~EDMA_CSR_ESG) | EDMA_CSR_DREQ); /* RM TCDn_CSR[ESG]=0, [DREQ]=1: final descriptor loads nothing and clears ERQ */
    __asm volatile ("dsb" ::: "memory");
  }
}

static void d7_task(void) {
  const char* a = "ring: buffer A on the wire\r\n";
  const char* b = "ring: buffer B on the wire\r\n";
  cr_memcpy(sg_buf_a, a, cr_strlen(a));
  cr_memcpy(sg_buf_b, b, cr_strlen(b));
  struct dma_cfg ca = {
    .saddr = (uint32_t)sg_buf_a, .daddr = (uint32_t)&LPUART6_DATA,
    .soff = 1, .doff = 0, .nbytes = 1u, .iter = (uint16_t)cr_strlen(a),
    .dmamux_slot = DMAMUX_SRC_LPUART6_TX, .int_major = 1u,
  };
  struct dma_cfg cb = ca;
  cb.saddr = (uint32_t)sg_buf_b;
  cb.iter = (uint16_t)cr_strlen(b);
  dma_build_tcd(&sg_ring[0], &ca, (int32_t)(uint32_t)&sg_ring[1], EDMA_CSR_ESG);
  dma_build_tcd(&sg_ring[1], &cb, (int32_t)(uint32_t)&sg_ring[0], EDMA_CSR_ESG);
  dma_set_callback(7u, sg_cb, 0);
  dma_chain_load(7u, &sg_ring[0]);
  __asm volatile ("dsb" ::: "memory");
  dma_route(7u, DMAMUX_SRC_LPUART6_TX);
  LPUART6_BAUD |= (1u << 23);
  dma_start(7u);
  while(sg_done < D7_LOOPS) {
    task_delay(10);
  }
  EDMA_CERQ = 7u;
  LPUART6_BAUD &= ~(1u << 23);
  uart_printf("%u major loops, CPU touched once per buffer, TCDs reloaded by the engine\r\n", (unsigned)sg_done);
  while(1) {
    task_delay(10000);
  }
}

#elif DEMO == 8

#define D8_MID_BURN_CYCLES (10700u * (CORE_HZ / 1000000u))

static volatile uint32_t d8_max_wait;
static volatile uint32_t d8_hi_reads;
static volatile uint32_t d8_hi_contended;
static volatile uint32_t d8_lo_reads;
static volatile int d8_lo_rc;
static uint8_t d8_scratch[64];

static void hi_task(void) {
  const struct device* spi = get_device("spi3");
  const struct device* imu = get_device("imu0");
  uint8_t tx[2] = { 0x80u, 0xFFu };
  uint8_t rx[2];
  if(!device_is_ready(imu)) {
    uart_printf("imu0 not ready: hi has no data-ready clock to run on\r\n");
    while(1) {
      task_delay(10000);
    }
  }
  while(1) {
    imu_wait_data(imu, WAIT_FOREVER);
    uint32_t t0 = DWT_CYCCNT;
    if(spi_bus_lock(spi, 0u) != 1) {
      d8_hi_contended++;
      spi_bus_lock(spi, WAIT_FOREVER);
    }
    spi_transceive(spi, &imu_spi, tx, 2u, rx, 2u);
    spi_bus_unlock(spi);
    uint32_t dt = DWT_CYCCNT - t0;
    d8_hi_reads++;
    if(dt > d8_max_wait) {
      d8_max_wait = dt;
    }
  }
}

static void lo_task(void) {
  const struct device* spi = get_device("spi3");
  while(1) {
    d8_lo_rc = spi_transceive(spi, &imu_spi, 0, 0u, d8_scratch, 64u);
    d8_lo_reads++;
    task_delay(2);
  }
}

static void mid_task(void) {
  while(1) {
    task_delay(1);
    uint32_t t0 = DWT_CYCCNT;
    while((DWT_CYCCNT - t0) < D8_MID_BURN_CYCLES) {
    }
  }
}

static void d8_report(void) {
  const struct device* spi = get_device("spi3");
  spi_set_transport(spi, SPI_XFER_IRQ, 0u);
  create_task(stack_d, hi_task, STACK_SIZE, 6, "hi");
  create_task(stack_b, lo_task, STACK_SIZE, 2, "lo");
  create_task(stack_c, mid_task, STACK_SIZE, 4, "mid");
  while(1) {
    task_delay(2000);
    uart_printf("hi max wait+xfer: %u cycles  hi reads=%u  bus held by lo=%u  lo reads=%u  lo rc=%d\r\n",
                (unsigned)d8_max_wait, (unsigned)d8_hi_reads, (unsigned)d8_hi_contended,
                (unsigned)d8_lo_reads, d8_lo_rc);
    d8_max_wait = 0;
    d8_hi_reads = 0;
    d8_hi_contended = 0;
    d8_lo_reads = 0;
  }
}

#elif DEMO == 9

static void d9_task(void) {
  const struct device* spi = get_device("spi3");
  const struct device* imu = get_device("imu0");
  spi_set_transport(spi, SPI_XFER_IRQ, 0u);
  static struct fusion fus;
  fusion_init(&fus, FUSION_9AXIS);
  apply_board_accel_cal(&fus);
  struct imu_sample smp;
  uint32_t n = 0;
  while(1) {
    imu_wait_data(imu, WAIT_FOREVER);
    imu_read(imu, &smp);
    fusion_update(&fus, &smp, imu_sample_period_s(imu));
    if(++n % 50u == 0u) {
      float roll, pitch, yaw;
      fusion_euler(&fus, &roll, &pitch, &yaw);
      uart_printf("yaw=%d roll=%d pitch=%d mcal=%u ell=%u off=%d,%d,%d r=%d ok=%u ovf=%u skip=%u\r\n",
                  (int)yaw, (int)roll, (int)pitch, (unsigned)fus.mag_cal, (unsigned)fus.mag_ellipsoid,
                  (int)fus.mag_offset[0], (int)fus.mag_offset[1], (int)fus.mag_offset[2],
                  (int)fus.mag_radius, (unsigned)smp.mag_ok,
                  (unsigned)smp.mag_ovf, (unsigned)smp.mag_skip);
    }
  }
}

#elif DEMO == 10

static void d10_print_define(const char* name, const float v[3]) {
  char x[20], y[20], z[20];
  fixed_dec(x, v[0], 6u);
  fixed_dec(y, v[1], 6u);
  fixed_dec(z, v[2], 6u);
  uart_printf("#define %s{ %sf, %sf, %sf }\r\n", name, x, y, z);
}

static void d10_print_faces(const char* label, uint8_t faces) {
  uart_printf("%s +X -X +Y -Y +Z -Z: %u %u %u %u %u %u\r\n", label,
              (unsigned)(faces & 1u), (unsigned)((faces >> 1) & 1u), (unsigned)((faces >> 2) & 1u),
              (unsigned)((faces >> 3) & 1u), (unsigned)((faces >> 4) & 1u), (unsigned)((faces >> 5) & 1u));
}

static void d10_task(void) {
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
    fusion_update(&fus, &smp, imu_sample_period_s(imu));
    if(fus.acal_have != shown) {
      shown = fus.acal_have;
      d10_print_faces("faces", shown);
    }
    if(shown == 0x3Fu) {
      rc = fusion_accel_cal_finish(&fus, off, scale);
      uart_printf("fusion_accel_cal_finish rc=%d\r\n", rc);
      if(rc == -1) {
        d10_print_faces("tilted over 5 deg, hold again", (uint8_t)(0x3Fu & ~fus.acal_have));
        shown = fus.acal_have;
      }
    }
  }
  if(rc == -2) {
    uart_printf("refused as implausible and not applied; values shown for inspection only\r\n");
  }
  d10_print_define("BOARD_ACCEL_OFFSET_G  ", off);
  d10_print_define("BOARD_ACCEL_SCALE     ", scale);
  while(1) {
    task_delay(10000);
  }
}

#endif

static void start_demo(void) {
#if DEMO == 1
  create_task(stack_a, d1_task, STACK_SIZE, 4, "d1");
#elif DEMO == 2
  create_task(stack_a, d2_task, STACK_SIZE, 4, "d2");
#elif DEMO == 3 || DEMO == 4
  create_task(stack_a, d34_task, STACK_SIZE, 4, "d34");
#elif DEMO == 5
  create_task(stack_a, d5_task, STACK_SIZE, 4, "d5");
#elif DEMO == 6
  create_task(stack_a, d6_task, FUSION_STACK_SIZE, 5, "d6");
  create_task(stack_b, fpu_stress, STACK_SIZE, 3, "stress");
#elif DEMO == 7
  create_task(stack_a, d7_task, STACK_SIZE, 4, "d7");
#elif DEMO == 8
  create_task(stack_a, d8_report, STACK_SIZE, 1, "d8");
#elif DEMO == 9
  create_task(stack_a, d9_task, FUSION_STACK_SIZE, 4, "d9");
#elif DEMO == 10
  create_task(stack_a, d10_task, FUSION_STACK_SIZE, 4, "d10");
#endif
}

int main(void) {
  switch_clock_600mhz();
  init_fpu();
  init_uart();
  init_dwt();
  init_mpu();
  icache_enable();
  dcache_enable();
  lpm_init();
  pinctrl_apply(board_pins, board_pin_count);
  GPIO6_GDIR |= SCOPE_PIN_14 | SCOPE_PIN_16 | SCOPE_PIN_17;
  uart_printf("Cronus online - P2-7 SPI/DMA/IMU, DEMO %d\r\n", DEMO);
  uart_printf("CBCMR=%p PLL_SYS=%p PFD_480=%p PFD_528=%p\r\n",
              (void*)(uintptr_t)(*(volatile uint32_t*)0x400FC018u),  /* RM CCM_CBCMR */
              (void*)(uintptr_t)(*(volatile uint32_t*)0x400D8030u),  /* RM CCM_ANALOG_PLL_SYS */
              (void*)(uintptr_t)(*(volatile uint32_t*)0x400D80F0u),  /* RM CCM_ANALOG_PFD_480 */
              (void*)(uintptr_t)(*(volatile uint32_t*)0x400D8100u)); /* RM CCM_ANALOG_PFD_528 */
  int pre_failed = init_device(DEVICE_LEVEL_PRE_KERNEL);
  uart_printf("pre-kernel init done, %d failed/skipped\r\n", pre_failed);
  uart_dma_init();
  init_timer_daemon(stack_td);
  //create_task(stack_mon, monitor_task, STACK_SIZE, 1, "monitor");
  create_task(stack_init, devinit_task, STACK_SIZE, 9, "devinit");
  gpt_init();
  start_scheduler();
  while(1) {
  }
}
