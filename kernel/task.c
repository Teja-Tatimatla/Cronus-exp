#include <cm7.h>
#include <cronus/tasks.h>

#include <stdint.h>
#include <cronus/critical.h>
#include <sys/types.h>
#include <systimer.h>
#include <cronus/config.h>
#include <kernel.h>

#define HANDLE_IDX_BITS 16u
#define HANDLE_IDX_MASK ((1u << HANDLE_IDX_BITS) - 1u)

uint32_t num_tasks = 0;

tcb_t tcbs[CONFIG_MAX_TASKS];

static inline task_handle_t make_handle(uint16_t gen, uint32_t idx) {
  return ((task_handle_t)gen << HANDLE_IDX_BITS) | (idx & HANDLE_IDX_MASK);
}

extern uint32_t* init_task(uint32_t* stack_top, void (*entry)(void), void (*task_return)(void));

/* Resolve a handle to a LIVE TCB, or NULL if it's stale/invalid.  Three rejects:
 *   1. index out of range      -> never allocated
 *   2. slot is TASK_DEAD        -> task died, slot not yet reused
 *   3. generation mismatch      -> slot WAS reused since the handle was minted (the ABA case)
 * All three collapse "is this handle still meaningful?" into one cheap check.             */
__itcm tcb_t* resolve_task_handle(task_handle_t h) {
  if(h == NULL_TASK_HANDLE) {
    return NULL;
  }

  uint16_t gen = (uint16_t)(h >> HANDLE_IDX_BITS);
  uint16_t idx = h & HANDLE_IDX_MASK;

  if(idx >= num_tasks) {
    return NULL;
  }

  tcb_t* t = &tcbs[idx];
  if(t->state == TASK_DEAD) {
    return NULL;
  }

  if(t->generation != gen) {
    return NULL;
  }

  return t;
}

__itcm task_handle_t get_task_handle(void) {
  if(curr_task == NULL) {
    return NULL_TASK_HANDLE;
  }

  return make_handle(curr_task->generation, (uint32_t)(curr_task - tcbs));
}

void task_delete(task_handle_t h) {
  enter_critical();
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL || t == idle_task_tcb) {
      exit_critical();
      return;
    }
    unlink_task_from_list(t);
    t->state = TASK_DEAD;

    if(t == curr_task) {
      yield();
      exit_critical();
      /*
       * control never reaches here
       * just a guard
       */
      for (;;) {
        __asm volatile ("nop");
      }
    }
  exit_critical();
}

void task_return(void) {
  task_delete(get_task_handle()); // get_handle returns the current task's handle
  for(;;) {
    __asm volatile ("nop");
  }
}

__attribute__((unused))
static __itcm void task_cleaner(void) {
  /*
   * task_cleaner is just a place holder
   * for when a dynamic-stack is implemented.
   * It does nothing of value at the moment.
   */
}

__itcm uint8_t task_priority_self(void) {
  if(curr_task == NULL) {
    return 0;
  }
  return curr_task->priority;
}

__itcm void suspend_task(task_handle_t h) {
  enter_critical();
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL || t == idle_task_tcb) {
      exit_critical();
      return;
    }
    unlink_task_from_list(t);

    if(t->state == TASK_SLEEP) {
      int32_t left = (int32_t)(t->wake - get_tick_count());
      if(left > 0) {
        t->wake = left;
        t->resume_resleep = 1;
      } else {
        t->wake = 0u;
      }
    }

    t->state = TASK_SUSPEND;
    if(t == curr_task) {
      yield();
    }
  exit_critical();
}

__itcm void resume_task(task_handle_t h) {
  enter_critical();
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL || t->state != TASK_SUSPEND) {
      exit_critical();
      return;
    }

    if(t->resume_resleep) {
      t->resume_resleep = 0;
      uint32_t now = get_tick_count();
      t->wake += now;
      t->state = TASK_SLEEP;
      insert_delayed_task(t, now);
    } else {
      t->state = TASK_READY;
      insert_ready_task(t);

      if(t->priority > curr_task->priority) {
        yield();
      }
    }

  exit_critical();
}

/* Returns 1 if a higher-priority task was readied -> caller should pend PendSV.            */
__itcm int resume_task_isr(task_handle_t h) {
  uint32_t bpr = enter_critical_isr();
    int yield = 0;
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL || t->state != TASK_SUSPEND) {
      exit_critical_isr(bpr);
      return yield;
    }

    t->state = TASK_READY;
    t->resume_resleep = 0;
    insert_ready_task(t);
    if(t->priority > curr_task->priority) {
      yield = 1;
    }
  exit_critical_isr(bpr);
  return yield;
}

task_handle_t create_task(uint32_t* stack, void (*entry)(void), uint32_t stack_size, uint8_t priority, const char* name) {
  if(stack_size < 2 || !stack || !entry || priority >= MAX_PRIO) {
    return NULL_TASK_HANDLE;
  }

  enter_critical();

    tcb_t* t = NULL;
    uint32_t idx = 0;
    for(uint32_t i = idx; i < num_tasks; i++) {
      if(tcbs[i].state == TASK_DEAD) {
        t = &tcbs[i];
        idx = i;
        break;
      }
    }

    if(!t) {
      if(num_tasks >= CONFIG_MAX_TASKS) {
        exit_critical();
        return NULL_TASK_HANDLE;
      }
      idx = num_tasks++;
      t = &tcbs[idx];
    }

    t->generation++;

    t->resume_resleep = 0;
    t->wake = 0;
    t->wait_result = 0;
    t->wait_head = NULL;
    t->ev_next = t->ev_prev = NULL;
    t->blocking_mutex = NULL;
    t->held_mutexes = NULL;
    t->q_xfer = NULL;
    t->q_to_front = 0;

    for (uint32_t s = 0; s < CONFIG_NOTIFY_SLOTS; s++) {
      t->notify_value[s] = 0;
      t->notify_state[s] = NOTIFY_IDLE;
    }

    for (uint32_t i = 0; i < stack_size; i++) {
      stack[i] = STACK_FILL;
    }

    t->sp = init_task(stack + stack_size, entry, task_return);
    t->priority = priority;
    t->base_priorty = priority;
    t->state = TASK_READY;
    t->stack_base = stack;
    t->stack_size = stack_size;
    t->name = name;
    insert_ready_task(t);

    task_handle_t h = make_handle(t->generation, idx);
  exit_critical();
  return h;
}
