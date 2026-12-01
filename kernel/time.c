#include <cm7.h>
#include <cronus/tasks.h>

#include <stdint.h>
#include <cronus/critical.h>
#include <sys/types.h>
#include <systimer.h>
#include <cronus/config.h>
#include <kernel.h>

static tcb_t* delayed_list = NULL;
static tcb_t* delayed_list_overflow = NULL;

#if CONFIG_USE_TICKLESS_IDLE
__itcm uint32_t get_next_wake(void) {
  if(delayed_list != NULL) {
    int32_t delta = delayed_list->wake - get_tick_count();
    if(delta > 0) {
      return (uint32_t)delta;
    } else {
      return 0u;
    }
  }

  /* Current epoch empty, but sleepers wait in the NEXT epoch — their wake
       wrapped below 'now', so they sit on the overflow list. Ticks until the
       soonest of them = (ticks until the counter wraps to 0) + (its wrapped wake). */
  if(delayed_list_overflow != NULL) {
    uint32_t delta = (uint32_t)(0u - get_tick_count()) + delayed_list_overflow->wake;
    return delta;
  }

  return 0xFFFFFFFFu;
}
#endif

__itcm void remove_delayed_task(tcb_t* t) {
  tcb_t** pp = &delayed_list;
  while(*pp && *pp != t) {
    pp = &(*pp)->next;
  }

  if(!*pp) {
    pp = &delayed_list_overflow;
    while(*pp && *pp != t) {
      pp = &(*pp)->next;
    }
  }

  if(*pp) {
    *pp = t->next;
    t->next = NULL;
  }
}

static __itcm void insert_delayed_into(tcb_t** list, tcb_t* t) {
  tcb_t** pp = list;
  while(*pp && t->wake >= (*pp)->wake) {
    pp = &(*pp)->next;
  }

  t->next = *pp;
  *pp = t;
}

__itcm void insert_delayed_task(tcb_t* t, uint32_t now) {
  if(t->wake < now) {
    insert_delayed_into(&delayed_list_overflow, t);
  } else {
    insert_delayed_into(&delayed_list, t);
  }
}

__itcm void task_delay(uint32_t ms) {
  if(ms == 0) {
    yield();
    return;
  }

  enter_critical();
    uint32_t now = get_tick_count();
    unlink_task_from_list(curr_task);
    curr_task->wake = now + ms;
    curr_task->state = TASK_SLEEP;
    insert_delayed_task(curr_task, now);
  exit_critical();

  yield();
}

/* drift resistant delay */
__itcm void task_delay_until(uint32_t* last_wake, uint32_t ms) {
  if(ms == 0) {
    yield();
    return;
  }
  if(last_wake == NULL) {
    task_delay(ms);
    return;
  }

  enter_critical();
  uint32_t now = get_tick_count();
  uint32_t wake = *last_wake + ms;
  *last_wake = wake;
  if((int32_t)(wake - now) > 0) {
    unlink_task_from_list(curr_task);
    curr_task->wake = wake;
    curr_task->state = TASK_SLEEP;
    insert_delayed_task(curr_task, now);
    exit_critical();
    yield();
  } else {
    exit_critical();
  }
}

__itcm void kernel_tick(uint32_t now) {
  static uint32_t last_now = 0;

  if(scheduler_suspended) {
    return;
  }

  if(last_now > now) {
    while(delayed_list != NULL) {
      tcb_t* t = delayed_list;
      delayed_list = t->next;
      t->next = t->prev = NULL;

      if(t->state == TASK_BLOCKED && t->wait_head != NULL) {
        wait_abort(t);
      }

      t->state = TASK_READY;
      insert_ready_task(t);
    }

    delayed_list = delayed_list_overflow;
    delayed_list_overflow = NULL;
  }

  while(delayed_list != NULL && delayed_list->wake <= now) {
    tcb_t* t = delayed_list;
    delayed_list = t->next;
    t->next = t->prev = NULL;

    if(t->state == TASK_BLOCKED && t->wait_head != NULL) {
      wait_abort(t);
    }

    t->state = TASK_READY;
    insert_ready_task(t);
  }

  last_now = now;
}
