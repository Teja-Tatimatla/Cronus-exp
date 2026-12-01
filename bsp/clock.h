#pragma once

#include <stdint.h>

#define VDD_SOC_RUN_TRG    0x13u  /* NXP SDK lpm.c LPM_Init: DCDC TRG 0x13 = 1.275 V */
#define VDD_SOC_SLEEP_TRG  0x0Eu  /* NXP SDK lpm.c LPM_AdjustSystemSettings: TRG 0xE = 1.15 V */

void switch_clock_600mhz(void);
int clock_vdd_soc_set(uint32_t trg);
int clock_core_idle132(void);
int clock_core_run600(void);
void clock_arm_pll_off(void);
int clock_arm_pll_on(void);
