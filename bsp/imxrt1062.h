#pragma once
#include <stdint.h>
/* i.MX RT1062 peripheral registers (RM addresses) - CCM / IOMUXC / GPIO.
   Chip-specific, so they live in bsp/, not arch/. */

/* CCM - clocking */
#define CCM_CCGR0           (*(volatile uint32_t *)0x400FC068)
#define CCM_CBCDR           (*(volatile uint32_t *)0x400FC014)
#define CCM_ANALOG_PLL_ARM  (*(volatile uint32_t *)0x400D8000)
#define PERIPH_CLK_SEL      (1u << 25)

#define CCM_CCGR3           (*(volatile uint32_t *)0x400FC074)
#define CCM_CCGR1           (*(volatile uint32_t *)0x400FC06C)
#define CCM_CCGR2           (*(volatile uint32_t *)0x400FC070)

#define CCM_CSCDR1          (*(volatile uint32_t *)0x400FC024)

#define CCM_CLPCR           (*(volatile uint32_t *)0x400FC054)

/* IOMUX - pin mux/pad for pin 0 (GPIO_AD_B0_03)*/
#define IOMUXC_MUX_AD_B0_03 (*(volatile uint32_t *)0x401F80C8)
#define IOMUXC_PAD_AD_B0_03 (*(volatile uint32_t *)0x401F82B8)

/* IOMUX LPUART Rx select daisy register */
#define IOMUXC_LPUART6_RX_DAISY_REGISTER  (*(volatile uint32_t *)0x401F8550)
#define IOMUXC_LPUART6_SET_DAISY_AD_B0_03 (1u << 0)

/* IOMUX - pin mux/pad for pin 1 (GPIO_AD_B0_02)*/
#define IOMUXC_MUX_AD_B0_02 (*(volatile uint32_t *)0x401F80C4)
#define IOMUXC_PAD_AD_B0_02 (*(volatile uint32_t *)0x401F82B4)

/* IOMUXC - pin mux/pad for pin 13 (GPIO_B0_03) */
#define IOMUXC_MUX_B0_03    (*(volatile uint32_t *)0x401F8148)
#define IOMUXC_PAD_B0_03    (*(volatile uint32_t *)0x401F8338)

/* IOMUX - pin mux/pad fro pin 14 (GPIO_AD_B1_02) */
#define IOMUXC_MUX_AD_B1_02  (*(volatile uint32_t *)0x401F8104)
#define IOMUXC_PAD_AD_B1_02  (*(volatile uint32_t *)0x401F82F4)

/* IOMUX - pin mux/pad fro pin 16 (GPIO_AD_B1_07) */
#define IOMUXC_MUX_AD_B1_07  (*(volatile uint32_t *)0x401F8118)
#define IOMUXC_PAD_AD_B1_07  (*(volatile uint32_t *)0x401F8308)

/* IOMUX - pin mux/pad fro pin 17 (GPIO_AD_B1_06) */
#define IOMUXC_MUX_AD_B1_06  (*(volatile uint32_t *)0x401F8114)
#define IOMUXC_PAD_AD_B1_06  (*(volatile uint32_t *)0x401F8304)

/* GPIO2 */
#define GPIO2_GDIR          (*(volatile uint32_t *)0x401BC004)
#define GPIO2_DR            (*(volatile uint32_t *)0x401BC000)

/* GPIO 6 */
#define GPIO6_GDIR          (*(volatile uint32_t *)0x42000004)
#define GPIO6_DR            (*(volatile uint32_t *)0x42000000)
#define IOMUXC_GPR_GPR26    (*(volatile uint32_t *)0x400AC068)

/* Partition Registers */
#define IOMUXC_GPR_GPR16_ADDR      0x400AC040
#define IOMUXC_GPR_GPR17_ADDR      0x400AC044
#define IOMUXC_GPR_GPR16           (*(volatile uint32_t *)(uintptr_t)IOMUXC_GPR_GPR16_ADDR)
#define IOMUXC_GPR_GPR17           (*(volatile uint32_t *)(uintptr_t)IOMUXC_GPR_GPR17_ADDR)
#define GPR16_FLEXRAM_BANK_CFG_SEL (1u << 2)
#define FLEXRAM_BANK_CFG           0xAAAAFFFF

/* LPSPI */
#define LPSPI3_BASE                0x4039C000u
#define LPSPI3_IRQ                 34u
#define LPSPI4_BASE                0x403A0000u
#define LPSPI4_IRQ                 35u

#define LPSPI_PARAM                0x04u
#define LPSPI_CR                   0x10u
#define LPSPI_SR                   0x14u
#define LPSPI_IER                  0x18u
#define LPSPI_DER                  0x1Cu
#define LPSPI_CFGR1                0x24u
#define LPSPI_CCR                  0x40u
#define LPSPI_FCR                  0x58u
#define LPSPI_FSR                  0x5Cu
#define LPSPI_TCR                  0x60u
#define LPSPI_TDR                  0x64u
#define LPSPI_RSR                  0x70u
#define LPSPI_RDR                  0x74u

#define LPSPI_CR_MEN               (1u << 0)
#define LPSPI_CR_RST               (1u << 1)
#define LPSPI_CR_RTF               (1u << 8)
#define LPSPI_CR_RRF               (1u << 9)

#define LPSPI_SR_TDF               (1u << 0)
#define LPSPI_SR_RDF               (1u << 1)
#define LPSPI_SR_TCF               (1u << 10)
#define LPSPI_SR_MBF               (1u << 24)

#define LPSPI_IER_TDIE             (1u << 0)
#define LPSPI_IER_RDIE             (1u << 1)

#define LPSPI_DER_TDDE             (1u << 0)
#define LPSPI_DER_RDDE             (1u << 1)

#define LPSPI_CFGR1_MASTER         (1u << 0)
#define LPSPI_CFGR1_PCSPOL(x)      (((uint32_t)(x) & 0xFu) << 8)  /* RM CFGR1[PCSPOL] bits 11:8, 1 = active-high */

#define LPSPI_CCR_SCKDIV(x)        (((uint32_t)(x) & 0xFFu) << 0)
#define LPSPI_CCR_DBT(x)           (((uint32_t)(x) & 0xFFu) << 8)
#define LPSPI_CCR_PCSSCK(x)        (((uint32_t)(x) & 0xFFu) << 16)
#define LPSPI_CCR_SCKPCS(x)        (((uint32_t)(x) & 0xFFu) << 24)

#define LPSPI_FCR_TXWATER(x)       (((uint32_t)(x) & 0xFu) << 0)
#define LPSPI_FCR_RXWATER(x)       (((uint32_t)(x) & 0xFu) << 16)

#define LPSPI_FSR_TXCOUNT(r)       ((r) & 0x1Fu)
#define LPSPI_FSR_RXCOUNT(r)       (((r) >> 16) & 0x1Fu)

#define LPSPI_TCR_CPOL             (1u << 31)
#define LPSPI_TCR_CPHA             (1u << 30)
#define LPSPI_TCR_PRESCALE(x)      (((uint32_t)(x) & 7u) << 27)
#define LPSPI_TCR_PCS(x)           (((uint32_t)(x) & 3u) << 24)
#define LPSPI_TCR_CONT             (1u << 21)
#define LPSPI_TCR_CONTC            (1u << 20)
#define LPSPI_TCR_FRAMESZ(bits)    (((uint32_t)(bits) - 1u) & 0xFFFu)

#define LPSPI_RSR_RXEMPTY          (1u << 1)

static inline volatile uint32_t* lpspi_reg(uintptr_t base, uint32_t off) {
  return (volatile uint32_t*)(base + off);
}

/* eDMA */
#define DMAMUX_BASE                 0x400EC000u
#define DMAMUX_CHCFG(n)             (*(volatile uint32_t *)(DMAMUX_BASE + 4u*(n)))
#define DMAMUX_ENBL                 (1u << 31)

#define EDMA_BASE                   0x400E8000u
#define EDMA_CR                     (*(volatile uint32_t *)(EDMA_BASE + 0x00u))
#define EDMA_ES                     (*(volatile uint32_t *)(EDMA_BASE + 0x04u))

#define EDMA_SEEI                   (*(volatile uint8_t *)(EDMA_BASE + 0x19u))
#define EDMA_CERQ                   (*(volatile uint8_t *)(EDMA_BASE + 0x1Au))
#define EDMA_SERQ                   (*(volatile uint8_t *)(EDMA_BASE + 0x1Bu))
#define EDMA_CDNE                   (*(volatile uint8_t *)(EDMA_BASE + 0x1Cu))
#define EDMA_CERR                   (*(volatile uint8_t *)(EDMA_BASE + 0x1Eu))
#define EDMA_CINT                   (*(volatile uint8_t *)(EDMA_BASE + 0x1Fu))

#define EDMA_INT                    (*(volatile uint32_t *)(EDMA_BASE + 0x24u))
#define EDMA_ERR                    (*(volatile uint32_t *)(EDMA_BASE + 0x2Cu))

typedef struct {
  volatile uint32_t SADDR;
  volatile uint16_t SOFF;
  volatile uint16_t ATTR;
  volatile uint32_t NBYTES;
  volatile int32_t  SLAST;
  volatile uint32_t DADDR;
  volatile uint16_t DOFF;
  volatile uint16_t CITER;
  volatile int32_t  DLASTSGA;
  volatile uint16_t CSR;
  volatile uint16_t BITER;
} edma_tcd_t;

#define EDMA_TCD(n)                ((edma_tcd_t*)(EDMA_BASE + 0x1000u + 0x20u*(n)))

#define EDMA_CSR_START             (1u << 0)
#define EDMA_CSR_INTMAJOR          (1u << 1)
#define EDMA_CSR_DREQ              (1u << 3)
#define EDMA_CSR_ESG               (1u << 4)

#define EDMA_ATTR_SSIZE_8          (0u << 8)
#define EDMA_ATTR_DSIZE_8          (0u << 0)
#define EDMA_ATTR_SSIZE_32         (2u << 8)   /* RM TCDn_ATTR: SSIZE 010 = 32-bit */
#define EDMA_ATTR_DSIZE_32         (2u << 0)   /* RM TCDn_ATTR: DSIZE 010 = 32-bit */

#define EDMA_ITER_MAX              32767u   /* RM TCDn_CITER: ELINK bit 15, count [14:0] when ELINK = 0 */

#define DMAMUX_SRC_LPSPI3_RX       15u    /* RM Tbl 4-3 DMA MUX mapping */
#define DMAMUX_SRC_LPSPI3_TX       16u    /* RM Tbl 4-3 */
#define DMAMUX_SRC_LPSPI4_RX       17u
#define DMAMUX_SRC_LPSPI4_TX       18u
#define DMAMUX_SRC_LPUART6_TX      70u    /* RM Tbl 4-3 | 66 is LPUART2 TX, not this */

#define CCM_CCGR5                  (*(volatile uint32_t *)0x400FC07Cu)

#define CCM_CCGR1_LPSPI3           (3u << 4)  /* RM CCM_CCGR1: CG2 = lpspi3_clk_enable */
#define CCM_CCGR1_LPSPI4           (3u << 6)
#define CCM_CCGR5_EDMA             (3u << 6)  /* RM CCM_CCGR5: CG3 = dma_clk_enable */

#define CCM_CBCMR                  (*(volatile uint32_t *)0x400FC018u)  /* RM CCM_CBCMR: 400F_C000 + 18h */
#define CCM_CBCMR_LPSPI_CLK_SEL(x) (((uint32_t)(x) & 3u) << 4)   /* RM CBCMR[5:4]: 00 PLL3 PFD1, 01 PLL3 PFD0, 10 PLL2, 11 PLL2 PFD2 */
#define CCM_CBCMR_LPSPI_PODF(x)    (((uint32_t)(x) & 7u) << 26)  /* RM CBCMR[28:26]: divide by value + 1 */
#define CCM_CBCMR_LPSPI_MASK       (CCM_CBCMR_LPSPI_CLK_SEL(3u) | CCM_CBCMR_LPSPI_PODF(7u))
#define CCM_ANALOG_PLL_SYS         (*(volatile uint32_t *)0x400D8030u)  /* RM CCM_ANALOG_PLL_SYS: 400D_8000 + 30h */
#define CCM_ANALOG_PLL_SYS_LOCK         (1u << 31)  /* RM PLL_SYS[31] LOCK */
#define CCM_ANALOG_PLL_SYS_BYPASS       (1u << 16)  /* RM PLL_SYS[16] BYPASS */
#define CCM_ANALOG_PLL_SYS_POWERDOWN    (1u << 12)  /* RM PLL_SYS[12] POWERDOWN */
#define CCM_ANALOG_PLL_SYS_DIV_SELECT   (1u << 0)   /* RM PLL_SYS[0] DIV_SELECT: 1 = 22 x 24 MHz */
#define CCM_CCGR1_LPSPI1           (3u << 0)  /* RM CCM_CCGR1: CG0 = lpspi1_clk_enable */
#define CCM_CCGR1_LPSPI2           (3u << 2)  /* RM CCM_CCGR1: CG1 = lpspi2_clk_enable */
#define PLL2_HZ                    528000000u /* RM PLL_SYS DIV_SELECT 1: 22 x 24 MHz */
#define LPSPI_CLK_ROOT_SEL         2u         /* RM CBCMR[LPSPI_CLK_SEL]: 10 = PLL2 */
#define LPSPI_CLK_ROOT_PODF        3u         /* RM CBCMR[LPSPI_PODF]: 3 = divide by 4 */
#define LPSPI_CLK_ROOT_HZ          (PLL2_HZ / (LPSPI_CLK_ROOT_PODF + 1u))

#define CR_STR_(x)                 #x
#define CR_STR(x)                  CR_STR_(x)

/* Daisy Register */
#define IOMUXC_MUX_AD_B1_04        (*(volatile uint32_t *)0x401F810C)
#define IOMUXC_PAD_AD_B1_04        (*(volatile uint32_t *)0x401F82FC)
#define IOMUXC_MUX_AD_B1_05        (*(volatile uint32_t *)0x401F8110)
#define IOMUXC_PAD_AD_B1_05        (*(volatile uint32_t *)0x401F8300)
#define IOMUXC_MUX_AD_B1_12        (*(volatile uint32_t *)0x401F812C)
#define IOMUXC_PAD_AD_B1_12        (*(volatile uint32_t *)0x401F831C)
#define IOMUXC_MUX_AD_B1_13        (*(volatile uint32_t *)0x401F8130)
#define IOMUXC_PAD_AD_B1_13        (*(volatile uint32_t *)0x401F8320)
#define IOMUXC_MUX_AD_B1_14        (*(volatile uint32_t *)0x401F8134)
#define IOMUXC_PAD_AD_B1_14        (*(volatile uint32_t *)0x401F8324)
#define IOMUXC_MUX_AD_B1_15        (*(volatile uint32_t *)0x401F8138)
#define IOMUXC_PAD_AD_B1_15        (*(volatile uint32_t *)0x401F8328)

#define IOMUXC_LPSPI3_SDI_SELECT_INPUT (*(volatile uint32_t *)0x401F8514)
#define LPSPI3_SDI_DAISY_AD_B1_13   1u    /* RM 1 = AD_B1_13 ALT2, 0 = AD_B0_02 ALT7 */

/* Power management: clock tree, ARM PLL, DCDC, GPC, GPT2, markers */
#define CCM_CACRR                  (*(volatile uint32_t *)0x400FC010u)  /* RM CCM_CACRR: 400F_C000 + 10h */
#define CCM_CSCMR1                 (*(volatile uint32_t *)0x400FC01Cu)  /* RM CCM_CSCMR1: 400F_C000 + 1Ch */
#define CCM_CDHIPR                 (*(volatile uint32_t *)0x400FC048u)  /* RM CCM_CDHIPR: 400F_C000 + 48h */
#define CCM_CGPR                   (*(volatile uint32_t *)0x400FC064u)  /* RM CCM_CGPR: 400F_C000 + 64h */
#define CCM_CCGR4                  (*(volatile uint32_t *)0x400FC078u)  /* RM CCM_CCGR4: 400F_C000 + 78h */
#define CCM_CCGR6                  (*(volatile uint32_t *)0x400FC080u)  /* RM CCM_CCGR6: 400F_C000 + 80h */

#define CCM_CBCDR_IPG_PODF_MASK    (3u << 8)    /* RM CBCDR[9:8] */
#define CCM_CBCDR_IPG_PODF(x)      (((uint32_t)(x) & 3u) << 8)
#define CCM_CBCDR_AHB_PODF_MASK    (7u << 10)   /* RM CBCDR[12:10] */
#define CCM_CBCDR_AHB_PODF(x)      (((uint32_t)(x) & 7u) << 10)
#define CCM_CBCDR_PERIPH_CLK2_PODF_MASK (7u << 27)  /* RM CBCDR[29:27] */
#define CCM_CBCMR_PERIPH_CLK2_SEL_MASK  (3u << 12)  /* RM CBCMR[13:12]: 00 pll3_sw_clk, 01 osc_clk, 10 pll2_bypass_clk */
#define CCM_CBCMR_PRE_PERIPH_MASK  (3u << 18)   /* RM CBCMR[19:18] */
#define CCM_CBCMR_PRE_PERIPH_PLL2  (0u << 18)   /* RM CBCMR[19:18]: 00 PLL2 */
#define CCM_CBCMR_PRE_PERIPH_PLL1  (3u << 18)   /* RM CBCMR[19:18]: 11 divided PLL1 */
#define CCM_CDHIPR_AHB_PODF_BUSY   (1u << 1)    /* RM CDHIPR[1] */
#define CCM_CDHIPR_PERIPH_CLK_SEL_BUSY (1u << 5) /* RM CDHIPR[5] */
#define CCM_CSCMR1_FLEXSPI_CLK_SEL_MASK (3u << 29) /* RM CSCMR1[30:29]: 00 semc_clk_root_pre, 01 pll3_sw_clk, 10 PLL2 PFD2, 11 PLL3 PFD0 */
#define CCM_CSCMR1_PERCLK_PODF_MASK (0x3Fu << 0) /* RM CSCMR1[5:0]: divide by value + 1 */
#define CCM_CSCMR1_PERCLK_CLK_SEL_OSC (1u << 6) /* RM CSCMR1[6]: 1 osc_clk, 0 ipg_clk_root */
#define CCM_CGPR_INT_MEM_CLK_LPM   (1u << 17)   /* RM CGPR[17] */
#define CCM_CCGR0_GPT2             ((3u << 24) | (3u << 26))  /* RM CCGR0: CG12 gpt2_bus, CG13 gpt2_serial */
#define CCM_CCGR6_DCDC             (3u << 6)    /* RM CCGR6: CG3 dcdc */

#define CCM_CLPCR_LPM_MASK         (3u << 0)    /* RM CLPCR[1:0]: 00 RUN, 01 WAIT, 10 STOP */
#define CCM_CLPCR_LPM_WAIT         (1u << 0)
#define CCM_CLPCR_ARM_CLK_DIS_ON_LPM (1u << 5)  /* RM CLPCR[5] */
#define CCM_CLPCR_STBY_COUNT_MASK  (3u << 9)    /* RM CLPCR[10:9] */
#define CCM_CLPCR_BYPASS_LPM_HS1   (1u << 19)   /* RM CLPCR[19] */
#define CCM_CLPCR_BYPASS_LPM_HS0   (1u << 21)   /* RM CLPCR[21] */
#define CCM_CLPCR_MASK_SCU_IDLE    (1u << 26)   /* RM CLPCR[26] */
#define CCM_CLPCR_MASK_L2CC_IDLE   (1u << 27)   /* RM CLPCR[27] */

#define CCM_ANALOG_PLL_USB1        (*(volatile uint32_t *)0x400D8010u)  /* RM CCM_ANALOG_PLL_USB1: 400D_8000 + 10h */
#define CCM_ANALOG_PFD_480         (*(volatile uint32_t *)0x400D80F0u)  /* RM CCM_ANALOG_PFD_480: 400D_8000 + F0h */
#define CCM_ANALOG_PFD_528         (*(volatile uint32_t *)0x400D8100u)  /* RM CCM_ANALOG_PFD_528: 400D_8000 + 100h */
#define PMU_REG_CORE               (*(volatile uint32_t *)0x400D8140u)  /* RM PMU_REG_CORE: 400D_8000 + 140h */
#define PMU_MISC0                  (*(volatile uint32_t *)0x400D8150u)  /* RM PMU_MISC0: 400D_8000 + 150h */
#define USB_ANALOG_DIGPROG         (*(volatile uint32_t *)0x400D8260u)  /* RM USB_ANALOG_DIGPROG: 400D_8000 + 260h */
#define PLL_ARM_DIV_SELECT_MASK    0x7Fu        /* RM PLL_ARM[6:0] */
#define PLL_ARM_POWERDOWN          (1u << 12)   /* RM PLL_ARM[12] */
#define PLL_ARM_ENABLE             (1u << 13)   /* RM PLL_ARM[13] */
#define PLL_ARM_BYPASS_CLK_SRC_MASK (3u << 14)  /* RM PLL_ARM[15:14]: 00 REF_CLK_24M */
#define PLL_ARM_BYPASS             (1u << 16)   /* RM PLL_ARM[16] */
#define PLL_ARM_LOCK               (1u << 31)   /* RM PLL_ARM[31] */

#define DCDC_REG0                  (*(volatile uint32_t *)0x40080000u)  /* RM DCDC_REG0: 4008_0000 + 0h */
#define DCDC_REG1                  (*(volatile uint32_t *)0x40080004u)
#define DCDC_REG2                  (*(volatile uint32_t *)0x40080008u)
#define DCDC_REG3                  (*(volatile uint32_t *)0x4008000Cu)  /* RM DCDC_REG3: 4008_0000 + Ch */
#define DCDC_REG0_STS_DC_OK        (1u << 31)   /* RM DCDC_REG0[31] */
#define DCDC_REG3_TRG_MASK         0x1Fu        /* RM DCDC_REG3[4:0]: 0.8 V + 25 mV x TRG */
#define DCDC_REG3_DISABLE_STEP     (1u << 30)   /* RM DCDC_REG3[30] */

#define GPC_IMR5                   (*(volatile uint32_t *)0x400F4034u)  /* RM GPC_IMR5: 400F_4000 + 34h */
#define IOMUXC_GPR_GPR1            (*(volatile uint32_t *)0x400AC004u)  /* RM IOMUXC_GPR_GPR1 */
#define IOMUXC_GPR_GPR1_GINT       (1u << 12)   /* RM GPR1[12] GINT, IMXRT1060CE ERR050143 */
#define GPR_IRQ                    41u          /* RM CM7 interrupt table: GPR_IRQ; MIMXRT1062.h GPR_IRQ_IRQn */

#define GPT2_BASE                  0x401F0000u  /* RM GPT2: 401F_0000 */
#define GPT2_CR                    (*(volatile uint32_t *)(GPT2_BASE + 0x00u))
#define GPT2_PR                    (*(volatile uint32_t *)(GPT2_BASE + 0x04u))
#define GPT2_SR                    (*(volatile uint32_t *)(GPT2_BASE + 0x08u))
#define GPT2_IR                    (*(volatile uint32_t *)(GPT2_BASE + 0x0Cu))
#define GPT2_OCR1                  (*(volatile uint32_t *)(GPT2_BASE + 0x10u))
#define GPT2_ICR1                  (*(volatile uint32_t *)(GPT2_BASE + 0x1Cu))
#define GPT2_CNT                   (*(volatile uint32_t *)(GPT2_BASE + 0x24u))
#define GPT2_IRQ                   101u         /* RM CM7 interrupt table: GPT2; MIMXRT1062.h GPT2_IRQn */
#define GPT_CR_EN                  (1u << 0)    /* RM GPT_CR[0] */
#define GPT_CR_ENMOD               (1u << 1)
#define GPT_CR_WAITEN              (1u << 3)
#define GPT_CR_DOZEEN              (1u << 4)
#define GPT_CR_STOPEN              (1u << 5)
#define GPT_CR_CLKSRC_PERIPH       (1u << 6)    /* RM GPT_CR[8:6]: 001 peripheral clock, PERCLK_CLK_ROOT */
#define GPT_CR_CLKSRC_24M          (5u << 6)    /* RM GPT_CR[8:6]: 101 crystal oscillator */
#define GPT_CR_FRR                 (1u << 9)
#define GPT_CR_EN_24M              (1u << 10)
#define GPT_CR_SWR                 (1u << 15)
#define GPT_CR_IM1_MASK            (3u << 16)   /* RM GPT_CR[17:16] */
#define GPT_CR_IM1_RISING          (1u << 16)   /* RM GPT_CR[17:16]: 01 rising edge */
#define GPT_PR_PRESCALER24M(x)     (((uint32_t)(x) & 0xFu) << 12)  /* RM GPT_PR[15:12]: divide by value + 1 */
#define GPT_PR_PRESCALER(x)        (((uint32_t)(x) & 0xFFFu) << 0)  /* RM GPT_PR[11:0]: divide by value + 1 */
#define GPT_SR_OF1                 (1u << 0)    /* RM GPT_SR[0] */
#define GPT_SR_IF1                 (1u << 3)    /* RM GPT_SR[3] */
#define GPT_SR_ALL                 0x3Fu        /* RM GPT_SR[5:0] */
#define GPT_IR_OF1IE               (1u << 0)    /* RM GPT_IR[0] */
#define GPT_IR_IF1IE               (1u << 3)    /* RM GPT_IR[3] */

#define IOMUXC_MUX_AD_B1_00        (*(volatile uint32_t *)0x401F80FCu)
#define IOMUXC_PAD_AD_B1_00        (*(volatile uint32_t *)0x401F82ECu)
#define IOMUXC_MUX_AD_B1_01        (*(volatile uint32_t *)0x401F8100u)
#define IOMUXC_PAD_AD_B1_01        (*(volatile uint32_t *)0x401F82F0u)
#define IOMUXC_MUX_AD_B1_03        (*(volatile uint32_t *)0x401F8108u)
#define IOMUXC_PAD_AD_B1_03        (*(volatile uint32_t *)0x401F82F8u)
#define IOMUXC_GPT2_CAPIN1_SELECT_INPUT (*(volatile uint32_t *)0x401F8764u)  /* RM IOMUXC_GPT2_IPP_IND_CAPIN1_SELECT_INPUT */
#define GPT2_CAPIN1_DAISY_AD_B1_03 1u           /* RM: 1 = GPIO_AD_B1_03 ALT8 */
#define AD_B1_03_ALT_GPT2_CAPTURE1 8u           /* RM IOMUXC_SW_MUX_CTL_PAD_GPIO_AD_B1_03: ALT8 */

#define GPIO6_DR_SET               (*(volatile uint32_t *)0x42000084u)  /* RM GPIO_DR_SET: base + 84h */
#define GPIO6_DR_CLEAR             (*(volatile uint32_t *)0x42000088u)  /* RM GPIO_DR_CLEAR: base + 88h */
