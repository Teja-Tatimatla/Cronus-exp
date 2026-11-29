#pragma once

#include "cronus/config.h"
#include <stdint.h>

typedef uint32_t task_handle_t;
#define NULL_TASK_HANDLE ((task_handle_t)0)

struct mutex;

typedef enum {
  TASK_READY,
  TASK_RUNNING,
  TASK_SLEEP,
  TASK_BLOCKED,
  TASK_SUSPEND,
  TASK_DEAD
} task_state_e;

typedef enum {
  NOTIFY_IDLE = 0,
  NOTIFY_WAITING,
  NOTIFY_PENDING
} notify_state_e;

typedef enum {
  NOTIFY_NO_ACTION = 0,
  NOTIFY_SET_BITS,
  NOTIFY_INCREMENT,
  NOTIFY_SET_VALUE_OVERWRITE,
  NOTIFY_SET_VALUE_NO_OVERWRITE
} notify_action_e;

typedef struct tcb {
  uint32_t*     sp;
  uint8_t       priority;
  uint8_t       base_priorty;
  uint32_t*     stack_base;
  uint32_t      stack_size;
  const char*   name;
  task_state_e  state;
  uint32_t      wake;
  uint16_t      generation;
  uint8_t       resume_resleep;
  struct tcb*   next;
  struct tcb*   prev;
  struct tcb*   ev_next;
  struct tcb*   ev_prev;
  struct tcb**  wait_head;
  int           wait_result;
  uint32_t      notify_value[CONFIG_NOTIFY_SLOTS];
  uint8_t       notify_state[CONFIG_NOTIFY_SLOTS];
  struct mutex* blocking_mutex;
  struct mutex* held_mutexes;
  void*         q_xfer;
  uint8_t       q_to_front;
} tcb_t;


void start_scheduler(void);
task_handle_t create_task(uint32_t* stack, void (*entry)(void), uint32_t stack_size, uint8_t priority, const char* name);
void kernel_tick(uint32_t now);
void task_delay(uint32_t ms);
void task_delay_until(uint32_t* last_wake, uint32_t ms);
void task_reporter();
void yield(void);

void unlink_task_from_list(tcb_t* t);
void insert_delayed_task(tcb_t* t, uint32_t now);
void insert_ready_task(tcb_t* t);

task_handle_t get_task_handle(void);
void suspend_task(task_handle_t h);
void resume_task(task_handle_t h);
int resume_task_isr(task_handle_t h);
void suspend_all_tasks(void);
void resume_all_tasks(void);
void task_delete(task_handle_t h);
void task_return(void);


void wait_insert(tcb_t** head, tcb_t* t);
tcb_t* wait_pop_highest(tcb_t** head);
void task_set_priority(tcb_t* t, uint32_t new_p);
uint8_t task_priority_self(void);
