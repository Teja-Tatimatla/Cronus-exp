#pragma once
#include <stdint.h>
/* ARM Cortex-M7 (ARMv7-M) core registers - System Control Space (0xE000_xxxx).
   Architectural: identical on any Cortex-M7, so they live in arch/, not bsp/. */


#define __itcm             __attribute__((section(".itcm.text")))

#define SCB_VTOR           (*(volatile uint32_t *)0xE000ED08)

/* Debug Exception and Monitor Control */
#define DEMCR              (*(volatile uint32_t *)0xE000EDFC)
#define DEMCR_TRCENA       (1u << 24)

/* Data Watchpoint and Trace - cycle counter */
#define DWT_CTRL           (*(volatile uint32_t *)0xE0001000)
#define DWT_CTRL_CYCCNTENA (1u << 0)
#define DWT_CYCCNT         (*(volatile uint32_t *)0xE0001004)

/* SysTick */
#define SYST_CSR           (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR           (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR           (*(volatile uint32_t *)0xE000E018)

#define SHPR3              (*(volatile uint32_t *)0xE000ED20)
#define SHCSR              (*(volatile uint32_t *)0xE000ED24)

#define SYST_CSR_ENABLE    (1u << 0)
#define SYST_CSR_TICKINT   (1u << 1)
#define SYST_CSR_CLKSOURCE (1u << 2)
#define SYST_CSR_COUNTFLAG (1u << 16)

/* NVIC Interrupt Set-Enabled Registers */
#define NVIC_ISER(n)       (*(volatile uint32_t *)(0xE000E100 + 4u*(n)))
/* NVIC Interrupt Clear Enable Register */
#define NVIC_ICER(n)       (*(volatile uint32_t *)(0xE000E180 + 4u*(n)))

/* Interrupt Priority Register
 * Byte Form no 4u*(n)
 * So to set priority for interrupt with IRQ 100
 * You can do NVIC_IPR(100) = priority
 */
#define NVIC_IPR(n)        (*(volatile uint8_t  *)(0xE000E400 + (n)))

/* GPC IRQ Masking Registers */
#define GPC_IMR(n)         (*(volatile uint32_t *)(0x400F4008 + 4u*(n)))

/* PendSV */
#define SCB_ICSR           (*(volatile uint32_t *)0xE000ED04)
#define ICSR_PENDSVSET     (1u << 28)
#define ICSR_PENDSTCLR     (1u << 25)
#define ICSR_ISRPENDING    (1u << 22)   /* ARMv7-M ARM - ICSR.ISRPENDING */
#define ICSR_VECTPENDING   (0x1FFu << 12)   /* ARMv7-M ARM - ICSR.VECTPENDING [20:12]: highest-priority pending enabled exception. PRIMASK not applied */
#define SCB_SCR            (*(volatile uint32_t *)0xE000ED10)  /* ARMv7-M ARM - SCR, SLEEPDEEP bit 2 */
#define SCB_SCR_SLEEPDEEP  (1u << 2)
#define NVIC_ICPR(n)       (*(volatile uint32_t *)(0xE000E280 + 4u*(n)))  /* ARMv7-M ARM - NVIC_ICPRn */

/* Cache Registers */
#define SCB_CCR             (*(volatile uint32_t *)0xE000ED14)
#define SCB_CCSIDR          (*(volatile uint32_t *)0xE000ED80)
#define SCB_CSSELR          (*(volatile uint32_t *)0xE000ED84)
#define SCB_ICIALLU         (*(volatile uint32_t *)0xE000EF50)
#define SCB_DCISW           (*(volatile uint32_t *)0xE000EF60)

#define SCB_CCR_DC          (1u << 16)
#define SCB_CCR_IC          (1u << 17)
#define CCSIDR_SETS(r)      (((r) >> 13) & 0x7FFFu)
#define DCACHE_WAYS         4u
#define DCISW_WAY_POS       30u
#define DCISW_SET_POS       5u

static inline uint32_t arch_get_msp(void) {
  uint32_t v;
  __asm volatile ("mrs %0, msp" : "=r"(v));
  return v;
}


/* BASEPRI operations for critical sections */
static inline void arch_set_basepri(uint32_t v) {
  __asm volatile ("msr basepri, %0" :: "r"(v): "memory");
  __asm volatile ("dsb" ::: "memory");
  __asm volatile ("isb" ::: "memory");
}

static inline uint32_t arch_get_basepri(void) {
  uint32_t v;
  __asm volatile ("mrs %0, basepri" :"=r"(v));
  return v;
}

static inline void arch_disable_irq(void) {
  __asm volatile ("cpsid i" ::: "memory");
}

static inline void arch_enable_irq(void)  {
  __asm volatile ("cpsie i" ::: "memory");
}
