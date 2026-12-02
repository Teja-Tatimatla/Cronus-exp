//#include <gpt.h>
#include <stdint.h>

#include <cm7.h>
#include <cronus/config.h>
#include <cronus/critical.h>
#include <cronus/pm.h>
#include <cronus/tasks.h>
#include <kernel.h>

// #include <cronus/critical.h>
// //#include <systick.h>
// #include <systimer.h>
// #include <cronus/config.h>
// #include <lpm.h>
// #include <imxrt1062.h>
// #include <board.h>
// #include <kernel.h>
//
// __attribute__((weak))
// void idle_hook() {}
//
// #if CONFIG_USE_TICKLESS_IDLE
// static __itcm void tickless_sleep(uint32_t idle_ticks) {
//   uint32_t per_tick = (GPT_CLK_HZ/TICK_HZ);                   /* 24000 GPT clocks / 1 ms */
//   /*
//    * max_ticks = 0xFFFFFFFF / 24000 = 178956, so interval can reach 4,294,944,000 —
//    * only 23,296 counts below the uint32_t ceiling, and the carry can approach 24,000.
//    * Adding them wraps. Cheap fix:
//    * uint32_t max_ticks = (0xFFFFFFFFu / per_tick) - 2u;
//    * instead of:
//    * uint32_t max_ticks = 0xFFFFFFFFu / per_tick;
//    */
//   uint32_t max_ticks = (0xFFFFFFFFu / per_tick) - 2u;
//   static uint32_t tickless_rem = 0;
//
//   if(idle_ticks > max_ticks) {
//     idle_ticks = max_ticks;
//   }
//   uint32_t interval = idle_ticks * per_tick;
//
//   uint32_t cvr = SYST_CVR;
//   tickless_rem += (SYST_RVR - cvr) * (GPT_CLK_HZ / SYSTICK_REF_HZ);
//   systick_set_tickless(1);
//   SYST_CSR = 0;             /* stop 1 ms tick; GPT keeps time */
//
//   gpt_start(interval);
//   lpm_wait_config();
//   //GPIO6_DR ^= SCOPE_PIN_17;
//   __asm volatile ("dsb" ::: "memory");
//   __asm volatile ("wfi" ::: "memory");
//   //GPIO6_DR ^= SCOPE_PIN_17;
//   lpm_run_config();
//
//   uint32_t elapsed = gpt_stop_return_elapsed() + tickless_rem;
//   uint32_t slept_ticks = elapsed / per_tick;
//   tickless_rem = elapsed % per_tick;
//   advance_tick_count(slept_ticks);
//
//   /* restore 1 ms tick */
//   SYST_CSR = 0;
//   SYST_RVR = (SYSTICK_REF_HZ / TICK_HZ) - 1u;
//   SYST_CSR = SYST_CSR_TICKINT | SYST_CSR_ENABLE;
//
//   /* The long interval's expiry left a SysTick exception pending; drop it.
//    * and run the SysTick_Handler manually wihtout the tick_count++
//    * because we already advanced the right number of ticks
//    */
//   SCB_ICSR = ICSR_PENDSTCLR;
//   systick_set_tickless(0);
//
//   kernel_tick(get_tick_count());
//   SCB_ICSR = ICSR_PENDSVSET;
// }
// #endif
//
// __itcm void idle_task() {
//   while(1) {
// #if CONFIG_USE_IDLE_HOOK
//     idle_hook();
// #endif
// #if CONFIG_USE_TICKLESS_IDLE
//   if(get_next_wake() > TICKLESS_THRESHOLD) {
//     /*
//      * We use PRIMASK here because BASEPRI will ignore all interrups
//      * that are below MAX_SYSCALL_PRIO so the system will not wake for
//      * systick exception.
//      *
//      * When PRIMASK is set to 1 (interrupts disabled), the CPU will still
//      * wake up from a WFI instruction when an eligible interrupt arrives.
//      *
//      * However, instead of jumping straight to the Interrupt Service Routine (ISR),
//      * the CPU bypasses the handler and resumes execution at the very next line
//      * of code following the WFI instruction. Which is what we want.
//      * We want the code to continue execution after __asm volatile ("wfi");
//      * in tickless_sleep.
//      */
//     enter_critical_primask();
//       // because a tick may've fired
//       uint32_t delta = get_next_wake();
//       if(delta > TICKLESS_THRESHOLD) {
//         tickless_sleep(delta);
//       }
//    exit_critical_primask();
//   }
// #else
//   __asm volatile ("wfi");
// #endif
//   }
// }

__attribute__((weak)) __itcm void idle_hook() {}

__itcm void idle_task() {
  while(1) {
#if CONFIG_USE_IDLE_HOOK
    idle_hook();
#endif

    enter_critical_primask();
    if(!sched_has_work() && (SCB_ICSR & (ICSR_PENDSVSET | ICSR_VECTPENDING)) == 0u) {
#if CONFIG_PM
    pm_idle();
#else
    __asm volatile ("dsb" ::: "memory");
    __asm volatile ("wfi" ::: "memory");
#endif
    }

    exit_critical_primask();
  }
}
