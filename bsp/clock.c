#include <stdint.h>

#include <clock.h>
#include <imxrt1062.h>
#include <cm7.h>

#define ARM_PLL_DIV_600  100u      /* RM CCM_ANALOG_PLL_ARM: Fout = 24 MHz x DIV_SELECT / 2 = 1200 MHz; CCM_CACRR ARM_PODF /2 = 600 MHz */
#define IDLE_AHB_PODF    3u        /* NXP SDK specific.c LowSpeedRun: PLL2 528 MHz / 4 = 132 MHz */
#define IDLE_IPG_PODF    0u
#define SPINS            2000000u

static uint32_t run_ahb_ipg;
#define RUN_IPG_PODF 3u

static __itcm int spin_clear(volatile uint32_t* reg, uint32_t mask) {
  for(uint32_t i = 0; i < SPINS; i++) {
    if((*reg & mask) == 0u) {
      return 0;
    }
  }
  return -1;
}

static __itcm int spin_set(volatile uint32_t* reg, uint32_t mask) {
  for(uint32_t i = 0; i < SPINS; i++) {
    if((*reg & mask) == mask) {
      return 0;
    }
  }
  return -1;
}

__itcm int clock_vdd_soc_set(uint32_t trg) {
  CCM_CCGR6 |= CCM_CCGR6_DCDC;
  DCDC_REG3 &= ~DCDC_REG3_DISABLE_STEP;
  DCDC_REG3 = (DCDC_REG3 & ~DCDC_REG3_TRG_MASK) | (trg & DCDC_REG3_TRG_MASK);
  return spin_set(&DCDC_REG0, DCDC_REG0_STS_DC_OK);
}

static __itcm int periph_sel(uint32_t clk2) {
  if(clk2) {
    CCM_CBCDR |= PERIPH_CLK_SEL;
  } else {
    CCM_CBCDR &= ~PERIPH_CLK_SEL;
  }
  return spin_clear(&CCM_CDHIPR, CCM_CDHIPR_PERIPH_CLK_SEL_BUSY);
}

static __itcm int ahb_podf(uint32_t field) {
  CCM_CBCDR = (CCM_CBCDR & ~CCM_CBCDR_AHB_PODF_MASK) | (field & CCM_CBCDR_AHB_PODF_MASK);
  return spin_clear(&CCM_CDHIPR, CCM_CDHIPR_AHB_PODF_BUSY);
}

void switch_clock_600mhz(void) {
  /*
  CCM_CBCDR |= PERIPH_CLK_SEL;
  // DIV_SELECT = first 7 bits (valid 54-108); 100 -> PLL 1200 -> /2 -> 600 MHz
  CCM_ANALOG_PLL_ARM = ((CCM_ANALOG_PLL_ARM & ~0x7Fu) | (100u & 0x7Fu));
  // Wait for PLL lock (bit 31, set by hardware once phase-locked).
  while ((CCM_ANALOG_PLL_ARM & (1u << 31)) == 0) {
    __asm volatile ("nop");
  }
  CCM_CBCDR &= ~PERIPH_CLK_SEL;
  */

  clock_vdd_soc_set(VDD_SOC_RUN_TRG);
  CCM_CBCMR &= ~CCM_CBCMR_PERIPH_CLK2_SEL_MASK;
  CCM_CBCDR &= ~CCM_CBCDR_PERIPH_CLK2_PODF_MASK;
  periph_sel(1u);
  CCM_ANALOG_PLL_ARM = (CCM_ANALOG_PLL_ARM & ~PLL_ARM_DIV_SELECT_MASK) | ARM_PLL_DIV_600;
  CCM_CBCDR = (CCM_CBCDR & ~CCM_CBCDR_IPG_PODF_MASK) | CCM_CBCDR_IPG_PODF(RUN_IPG_PODF);
  spin_set(&CCM_ANALOG_PLL_ARM, PLL_ARM_LOCK);
  //CCM_CBCMR = (CCM_CBCMR & ~CCM_CBCMR_PRE_PERIPH_MASK) | CCM_CBCMR_PRE_PERIPH_PLL1;
  periph_sel(0u);
  run_ahb_ipg = CCM_CBCDR & (CCM_CBCDR_AHB_PODF_MASK | CCM_CBCDR_IPG_PODF_MASK);
}

__itcm int clock_core_idle132(void) {
  int rc = 0;
  CCM_CBCMR &= ~CCM_CBCMR_PERIPH_CLK2_SEL_MASK;
  CCM_CBCDR &= ~CCM_CBCDR_PERIPH_CLK2_PODF_MASK;
  rc |= periph_sel(1u);
  CCM_CBCMR = (CCM_CBCMR & ~CCM_CBCMR_PRE_PERIPH_MASK) | CCM_CBCMR_PRE_PERIPH_PLL2;
  rc |= periph_sel(0u);
  rc |= ahb_podf(CCM_CBCDR_AHB_PODF(IDLE_AHB_PODF));
  CCM_CBCDR = (CCM_CBCDR & ~CCM_CBCDR_IPG_PODF_MASK) | CCM_CBCDR_IPG_PODF(IDLE_IPG_PODF);
  return rc;
}

__itcm int clock_core_run600(void) {
  int rc = 0;
  CCM_CBCDR = (CCM_CBCDR & ~CCM_CBCDR_IPG_PODF_MASK) | (run_ahb_ipg & CCM_CBCDR_IPG_PODF_MASK);
  rc |= ahb_podf(run_ahb_ipg);
  rc |= periph_sel(1u);
  CCM_CBCMR = (CCM_CBCMR & ~CCM_CBCMR_PRE_PERIPH_MASK) | CCM_CBCMR_PRE_PERIPH_PLL1;
  rc |= periph_sel(0u);
  return rc;
}

__itcm void clock_arm_pll_off(void) {
  CCM_ANALOG_PLL_ARM = PLL_ARM_POWERDOWN;
}

__itcm int clock_arm_pll_on(void) {
  CCM_ANALOG_PLL_ARM = (CCM_ANALOG_PLL_ARM & ~PLL_ARM_BYPASS_CLK_SRC_MASK) | PLL_ARM_BYPASS;
  CCM_ANALOG_PLL_ARM = (CCM_ANALOG_PLL_ARM & ~(PLL_ARM_DIV_SELECT_MASK | PLL_ARM_POWERDOWN))
                       | PLL_ARM_ENABLE | ARM_PLL_DIV_600;
  int rc = spin_set(&CCM_ANALOG_PLL_ARM, PLL_ARM_LOCK);
  CCM_ANALOG_PLL_ARM &= ~PLL_ARM_BYPASS;
  return rc;
}
