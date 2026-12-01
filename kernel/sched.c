#include <cm7.h>
#include <cronus/tasks.h>

#include <stdint.h>
#include <cronus/critical.h>
#include <sys/types.h>
#include <systimer.h>
#include <cronus/config.h>
#include <cronus/uart.h>
#include <mpu.h>
#include <kernel.h>

#define SW_CANARY_WIDTH 4u

tcb_t* curr_task;
tcb_t* idle_task_tcb;

static uint32_t ready_bits = 0;
static tcb_t* ready_lists[MAX_PRIO] = {0};

static uint32_t idle_stack[128] __attribute__((aligned(32)));
void unlink_task_from_list(tcb_t* t);

volatile uint32_t scheduler_suspended = 0;

__itcm void yield(void) {
  SCB_ICSR = ICSR_PENDSVSET;
  __asm volatile ("dsb" ::: "memory");
  __asm volatile ("isb" ::: "memory");
}

__itcm void insert_ready_task(tcb_t* t) {
  if(t == NULL) {
    return;
  }

  uint8_t p = t->priority;
  if(ready_lists[p] == NULL) {
    ready_lists[p] = t;
    t->next = t->prev = t;
  } else {
    /* Insert t between head and tail */
    tcb_t* head = ready_lists[p];
    tcb_t* tail = head->prev;
    t->next = head;
    t->prev = tail;

    tail->next = t;
    head->prev = t;
  }

  ready_bits |= (1u << p);
}

static __itcm void remove_ready_task(tcb_t* t) {
  if(t == NULL) {
    return;
  }

  uint8_t p = t->priority;
  if(t->next == t) {
    ready_lists[p] = NULL;
    ready_bits &= ~(1u << p);
  } else {
    if(ready_lists[p] == t) {
      ready_lists[p] = t->next;
    }

    t->next->prev = t->prev;
    t->prev->next = t->next;
  }

  t->next = t->prev = NULL;
}

__itcm void task_set_priority(tcb_t* t, uint32_t new_p) {
  if(t == NULL || new_p > MAX_PRIO || t->priority == new_p) {
    return;
  }

  switch(t->state) {
    case TASK_RUNNING:
    case TASK_READY:
      unlink_task_from_list(t);
      t->priority = new_p;
      insert_ready_task(t);
      break;

    case TASK_BLOCKED:
      if(t->wait_head != NULL) {
       wait_reprioritize(t, new_p);
      } else {
        t->priority = new_p;
      }
      break;

    default:
      t->priority = new_p;
      break;
  }
}

__itcm void unlink_task_from_list(tcb_t* t) {
  switch (t->state) {
    case TASK_RUNNING:
    case TASK_READY:
      remove_ready_task(t);
      break;

    case TASK_BLOCKED:
      wait_abort(t);
      remove_delayed_task(t);
      break;
    case TASK_SLEEP:
      remove_delayed_task(t);
      break;

    default:
    break;
  }
}

__itcm int sched_has_work(void) {
  return (ready_bits & ~1u) != 0u;
}

static __itcm tcb_t* pick_next_task() {
  if(ready_bits == 0) {
    return NULL;
  }

  uint32_t high_p = 31 - __builtin_clz(ready_bits);
  tcb_t* t = ready_lists[high_p];
  ready_lists[high_p] = t->next;

  return t;
}

__attribute__((weak))
void stack_overflow_hook(const tcb_t* t) {
  uart_printf("Stack overflowed: Task %s, Priority: %u, Task @ %p\r\n", t->name, t->priority, t);
  for(;;) {
    __asm volatile ("nop");
  }
}

__attribute__((used))
static int stack_overflowed(const tcb_t* t) {
#if SW_STACK_GUARD_MODE
  /* MODE 1: is the sentinel band disturbed? */
  for(uint32_t i = 0; i < SW_CANARY_WIDTH; i++) {
    if(t->stack_base[i] != STACK_FILL) {
      return 1;
    }
  }
#endif

#if SW_STACK_GUARD_MODE > 1
  /* MODE 2 just check if the sp passde the stack_base */
  if(t->sp < t->stack_base) {
    return 1;
  }
#endif

  return 0;
}

void suspend_all_tasks(void) {
  enter_critical();
    scheduler_suspended++;
  exit_critical();
}

void resume_all_tasks(void) {
  enter_critical();
    if (scheduler_suspended > 0 && --scheduler_suspended == 0) {
      kernel_tick(get_tick_count());
    }
  exit_critical();
  yield();
  return;
}

__itcm void scheduler(void) {
  if(scheduler_suspended) {
    return;
  }

  if(curr_task == NULL) {
    return;
  }

#if !STACK_GUARD
  if(stack_overflowed(curr_task)) {
    stack_overflow_hook(curr_task);
  }
#endif

  if(curr_task->state == TASK_RUNNING) {
   curr_task->state = TASK_READY;
  }
  curr_task = pick_next_task();
  if(curr_task == NULL) {
    curr_task = idle_task_tcb;
  }
  curr_task->state = TASK_RUNNING;

#if STACK_GUARD
  set_mpu_stack_guard(curr_task->stack_base);
#endif
}

void start_scheduler(void) {
  create_task(idle_stack, idle_task, 128, 0, "Idle");
  idle_task_tcb = &tcbs[num_tasks - 1];

  SHPR3 = (SHPR3 & ~(0xFFu << 16)) | (0xFFu << 16);
  curr_task = pick_next_task();
  if(curr_task == NULL) {
    return;
  }
  curr_task->state = TASK_RUNNING;

  systimer_start();
  __asm volatile ("svc 0");
}
