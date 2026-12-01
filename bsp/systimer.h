#pragma once

#include <stdint.h>
#include <cronus/config.h>

#define SYSTIMER_HZ        (24000000u / CONFIG_SYSTIMER_DIV24M)
#define SYSTIMER_IRQ_PRIO  0xFFu

typedef void (*systimer_capture_fn)(uint32_t at, void* arg);

void systimer_start(void);
uint32_t get_tick_count(void);
uint32_t systimer_now(void);
uint32_t systimer_status(void);
uint32_t systimer_tick_at(uint32_t ticks_ahead);
uint32_t systimer_tick_to_count(uint32_t tick);
void systimer_wake_at(uint32_t at);
void systimer_capture_start(systimer_capture_fn fn, void* arg);
void systimer_capture_stop(void);
