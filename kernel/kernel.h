#pragma once

#include <stdint.h>
#include <cronus/config.h>
#include <cronus/tasks.h>

#define MAX_PRIO  32
#define STACK_FILL 0xA5A5A5A5u

extern uint32_t num_tasks;
extern tcb_t tcbs[CONFIG_MAX_TASKS];
extern tcb_t* curr_task;
extern tcb_t* idle_task_tcb;
extern volatile uint32_t scheduler_suspended;

tcb_t* resolve_task_handle(task_handle_t h);
void idle_task();
int sched_has_work(void);
void remove_delayed_task(tcb_t* t);
uint32_t get_next_wake(void);
void wait_abort(tcb_t* t);
void wait_reprioritize(tcb_t* t, uint32_t new_p);
