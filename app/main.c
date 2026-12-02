#include <stdint.h>

#include <board.h>
#include <cache.h>
#include <clock.h>
#include <cm7.h>
#include <cronus/config.h>
#include <cronus/pinctrl.h>
#include <cronus/tasks.h>
#include <cronus/uart.h>
#include <dwt.h>
#include <fpu.h>
#include <imxrt1062.h>
#include <lpm.h>
#include <mpu.h>
#include <sleepsel.h>

#define PAD_IN_PULLDOWN  (PAD_HYS | PAD_PKE | PAD_PUE | PAD_PUS(0))   /* RM SW_PAD_CTL: PUS 00 = 100 k pull-down */
#define UART_OSR_921600  28u    /* RM LPUART_BAUD: 80 MHz / ((28 + 1) x 3) = 919 540 baud, -0.22 % */
#define UART_SBR_921600  3u

static uint32_t stack_cmd[512] __attribute__((aligned(32)));

static const struct pin_ctrl project_pins[] = {
  { .mux = &IOMUXC_MUX_AD_B1_02, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_02, .pad_val = PAD_OUT_FAST,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = MARK_PM },
  { .mux = &IOMUXC_MUX_AD_B1_07, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_07, .pad_val = PAD_OUT_FAST,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = MARK_SLEEP },
  { .mux = &IOMUXC_MUX_AD_B1_06, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_06, .pad_val = PAD_OUT_FAST,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = MARK_ISR },
  { .mux = &IOMUXC_MUX_AD_B1_01, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_01, .pad_val = PAD_OUT_FAST,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = MARK_DONE },
  { .mux = &IOMUXC_MUX_AD_B1_00, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_00, .pad_val = PAD_OUT_FAST,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = MARK_SYNC },
  { .mux = &IOMUXC_MUX_AD_B1_03, .mux_val = AD_B1_03_ALT_GPT2_CAPTURE1, .pad = &IOMUXC_PAD_AD_B1_03,
    .pad_val = PAD_IN_PULLDOWN, .daisy = &IOMUXC_GPT2_CAPIN1_SELECT_INPUT,
    .daisy_val = GPT2_CAPIN1_DAISY_AD_B1_03 },
};

static void uart_921600(void) {
  LPUART6_CTRL &= ~(LPUART6_CTRL_TE | LPUART6_CTRL_RE);
  LPUART6_BAUD = (UART_OSR_921600 << 24) | UART_SBR_921600;
  LPUART6_CTRL |= LPUART6_CTRL_TE | LPUART6_CTRL_RE;
}

int main(void) {
  switch_clock_600mhz();
  init_fpu();
  init_uart();
  uart_921600();
  init_dwt();
  init_mpu();
  icache_enable();
  dcache_enable();
  lpm_init();

  GPIO6_DR_CLEAR = MARK_ALL;
  GPIO6_GDIR |= MARK_ALL;
  pinctrl_apply(project_pins, sizeof(project_pins) / sizeof(project_pins[0]));

  uart_printf("\r\nCronus sleepsel %s\r\n", CRONUS_GIT);
  tasks_init();
  create_task(stack_cmd, console_task, 512, 1, "cmd");
  start_scheduler();
  while(1) {
  }
}
