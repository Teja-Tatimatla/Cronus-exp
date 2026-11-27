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
