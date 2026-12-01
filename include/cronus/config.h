#pragma once
/* Cronus kernel configuration - the knobs. */

#include <stdint.h>

#define CORE_HZ   600000000u   /* core clock after switch_clock_600mhz() */
#define TICK_HZ   1000u
_Static_assert(CORE_HZ % TICK_HZ == 0,
               "TICK_HZ must divide CORE_HZ evenly, or the tick rate drifts");
_Static_assert((CORE_HZ / TICK_HZ) - 1u <= 0xFFFFFFu,
               "reload exceeds SysTick's 24-bit RVR");

#define CONFIG_MAX_TASKS 8

#define CONFIG_USE_IDLE_HOOK 1
#define CONFIG_USE_TICKLESS_IDLE 1

#define CONFIG_PM 1
#define CONFIG_PM_MAX_SLEEP_TICKS 1000u
#define CONFIG_SYSTIMER_DIV24M 1u
#define CONFIG_PM_GATE_ARM 1

#define WAIT_FOREVER 0xFFFFFFFFu

/*
 * Tsis is from
 * Chapter 13 Clock and Power Management
 * The 24 MHz XTALOSC can be the external clock source
 * of SYSTICK. Hardware devides this down to 100KHz
 * before it reaches SYSTICK.
 */
#define SYSTICK_REF_HZ  100000u   /* 100KHz i.MX RT SysTick external ref: 24 MHz XTALOSC / 240 */

#define STACK_GUARD 1
#define SW_STACK_GUARD_MODE 2

#define CONFIG_NOTIFY_SLOTS 5

#define CONFIG_MUTEX_PRIORITY_INHERITANCE 1
#define CONFIG_MUTEX_CHAIN_MAX CONFIG_MAX_TASKS

#define CONFIG_USE_SOFTWARE_TIMERS  1
#define CONFIG_TIMER_TASK_PRIORITY  7
#define CONFIG_TIMER_TASK_STACK     256
#define CONFIG_TIMER_CMD_QUEUE_LEN  8

#define CONFIG_SPI4                 0
#define CONFIG_GPIO1_INTERRUPTS     1
#define CONFIG_GPIO2_INTERRUPTS     0
#define CONFIG_GPIO3_INTERRUPTS     0
#define CONFIG_GPIO4_INTERRUPTS     0
#define CONFIG_GPIO5_INTERRUPTS     0
#define CONFIG_GPIO6_INTERRUPTS     0
#define CONFIG_GPIO7_INTERRUPTS     0
#define CONFIG_GPIO8_INTERRUPTS     0
#define CONFIG_GPIO9_INTERRUPTS     0

#define CONFIG_SPI_DMA_SEGS 16
