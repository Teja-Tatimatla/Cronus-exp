#include <stddef.h>
#include <stdint.h>

#include <systimer.h>
#include <imxrt1062.h>
#include <cm7.h>
#include <cronus/config.h>
#include <cronus/critical.h>
#include <cronus/irq.h>
#include <cronus/tasks.h>

#define COUNTS_PER_TICK  (SYSTIMER_HZ / TICK_HZ)
#define COMPARE_LEAD     (SYSTIMER_HZ / 500000u)

_Static_assert(SYSTIMER_HZ % TICK_HZ == 0u, "TICK_HZ must divide the systimer clock");
_Static_assert(CONFIG_SYSTIMER_DIV24M >= 1u && CONFIG_SYSTIMER_DIV24M <= 16u, "CONFIG_SYSTIMER_DIV24M must be 1..16");

static volatile uint32_t tick_count;
static volatile uint32_t tick_base;
static volatile systimer_capture_fn capture_fn;
static void* volatile capture_arg;

__itcm uint32_t get_tick_count(void) {
  return tick_count;
}

__itcm uint32_t systimer_now(void) {
  return GPT2_CNT;
}

__itcm uint32_t systimer_status(void) {
  return GPT2_SR;
}

__itcm uint32_t systimer_tick_at(uint32_t ticks_ahead) {
  return tick_base + ticks_ahead * COUNTS_PER_TICK;
}

__itcm uint32_t systimer_tick_to_count(uint32_t tick) {
  uint32_t bpr = enter_critical_isr();
    uint32_t at = tick_base + (tick - tick_count) * COUNTS_PER_TICK;
  exit_critical_isr(bpr);
  return at;
}

__itcm void systimer_wake_at(uint32_t at) {
  GPT2_OCR1 = at;
  uint32_t lead = COMPARE_LEAD;
  while((int32_t)(at - GPT2_CNT) < (int32_t)COMPARE_LEAD) {
    lead *= 2u;
    at = GPT2_CNT + lead;
    GPT2_OCR1 = at;
  }
}

static __itcm void catch_up(void) {
  uint32_t elapsed = (GPT2_CNT - tick_base) / COUNTS_PER_TICK;
  if(elapsed != 0u) {
    tick_base += elapsed * COUNTS_PER_TICK;
    tick_count += elapsed;
    kernel_tick(tick_count);
    SCB_ICSR = ICSR_PENDSVSET;
  }
  systimer_wake_at(tick_base + COUNTS_PER_TICK);
}

static __itcm void systimer_isr(void* arg) {
  (void)arg;
  uint32_t sr = GPT2_SR;
  if(sr & GPT_SR_IF1) {
    GPT2_SR = GPT_SR_IF1;
    uint32_t at = GPT2_ICR1;
    systimer_capture_fn fn = capture_fn;
    if(fn != NULL) {
      fn(at, capture_arg);
    }
  }
  if(sr & GPT_SR_OF1) {
    GPT2_SR = GPT_SR_OF1;
    catch_up();
  }
}

void systimer_start(void) {
  CCM_CCGR0 &= ~CCM_CCGR0_GPT2;   /* NXP SDK clock_config.c: GPT clocks gated while PERCLK changes */
  CCM_CSCMR1 = (CCM_CSCMR1 & ~CCM_CSCMR1_PERCLK_PODF_MASK) | CCM_CSCMR1_PERCLK_CLK_SEL_OSC;   /* RM CSCMR1[6:0]: PERCLK_CLK_ROOT = osc_clk / 1 */
  CCM_CCGR0 |= CCM_CCGR0_GPT2;
  GPT2_CR = 0;
  GPT2_CR = GPT_CR_SWR;
  while(GPT2_CR & GPT_CR_SWR) {
  }

  GPT2_PR = GPT_PR_PRESCALER(CONFIG_SYSTIMER_DIV24M - 1u);
  GPT2_CR = GPT_CR_CLKSRC_PERIPH | GPT_CR_ENMOD | GPT_CR_WAITEN
          | GPT_CR_DOZEEN | GPT_CR_STOPEN | GPT_CR_FRR;
  GPT2_SR = GPT_SR_ALL;
  GPT2_CR |= GPT_CR_EN;

  tick_base = GPT2_CNT;
  systimer_wake_at(tick_base + COUNTS_PER_TICK);
  GPT2_IR = GPT_IR_OF1IE;

  driver_irq_connect(GPT2_IRQ, systimer_isr, 0);
  driver_irq_enable(GPT2_IRQ, SYSTIMER_IRQ_PRIO);
}

void systimer_capture_start(systimer_capture_fn fn, void* arg) {
  uint32_t bpr = enter_critical_isr();
    capture_arg = arg;
    capture_fn = fn;
    GPT2_CR = (GPT2_CR & ~GPT_CR_IM1_MASK) | GPT_CR_IM1_RISING;
    GPT2_SR = GPT_SR_IF1;
    GPT2_IR |= GPT_IR_IF1IE;
  exit_critical_isr(bpr);
}

void systimer_capture_stop(void) {
  uint32_t bpr = enter_critical_isr();
    GPT2_IR &= ~GPT_IR_IF1IE;
    GPT2_CR &= ~GPT_CR_IM1_MASK;
    GPT2_SR = GPT_SR_IF1;
    capture_fn = NULL;
  exit_critical_isr(bpr);
}
