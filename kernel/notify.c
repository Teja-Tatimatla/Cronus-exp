#include <cm7.h>
#include <cronus/tasks.h>
#include <cronus/notify.h>

#include <stdint.h>
#include <cronus/critical.h>
#include <sys/types.h>
#include <systimer.h>
#include <cronus/config.h>
#include <kernel.h>

// task notifications - start
__itcm uint32_t notify_take_indexed(uint32_t slot, uint32_t time_out, int clear_on_exit) {
  if(slot >= CONFIG_NOTIFY_SLOTS) {
    return 0;
  }

  enter_critical();
    if(curr_task->notify_value[slot] == 0) {
      if(time_out == 0) {
        exit_critical();
        return 0;
      }

      curr_task->notify_state[slot] = NOTIFY_WAITING;
      unlink_task_from_list(curr_task);

      curr_task->state = TASK_BLOCKED;

      if(time_out != WAIT_FOREVER) {
        uint32_t now = get_tick_count();
        curr_task->wake = now + time_out;
        insert_delayed_task(curr_task, now);
      }

      exit_critical();
      yield();
      enter_critical();
    }

    uint32_t value = curr_task->notify_value[slot];
    if(value > 0) {
      curr_task->notify_value[slot] = clear_on_exit ? 0u : value - 1u;
    }
    curr_task->notify_state[slot] = NOTIFY_IDLE;

  exit_critical();
  return value;
}

__itcm uint32_t notify_wait_indexed(uint32_t slot, int clear_on_entry, int clear_on_exit, uint32_t* out, uint32_t time_out) {
  if(slot >= CONFIG_NOTIFY_SLOTS) {
    return 0;
  }

  enter_critical();
    if(curr_task->notify_state[slot] != NOTIFY_PENDING) {
      curr_task->notify_value[slot] &= ~clear_on_entry;

      if(time_out == 0) {
        exit_critical();
        return 0;
      }

      unlink_task_from_list(curr_task);
      curr_task->notify_state[slot] = NOTIFY_WAITING;

      curr_task->state = TASK_BLOCKED;

      if(time_out != WAIT_FOREVER) {
        uint32_t now = get_tick_count();
        curr_task->wake = now + time_out;
        insert_delayed_task(curr_task, now);
      }

      exit_critical();
      yield();
      enter_critical();
    }

    int got = (curr_task->notify_state[slot] == NOTIFY_PENDING);
    if(out) {
      *out = curr_task->notify_value[slot];
    }

    if(got) {
      curr_task->notify_value[slot] &= ~clear_on_exit;
    }
    curr_task->notify_state[slot] = NOTIFY_IDLE;

  exit_critical();
  return got;
}

static __itcm int notify_wake_if_blocked(tcb_t* t, uint32_t slot) {
  if(t->notify_state[slot] == NOTIFY_WAITING && t->state == TASK_BLOCKED) {
    unlink_task_from_list(t);
    t->state = TASK_READY;
    insert_ready_task(t);

    return (t->priority > curr_task->priority);
  }

  return 0;
}

static __itcm int notify_apply(tcb_t* t, uint32_t slot, uint32_t value, notify_action_e action, int* preempt) {
  int delivered = 1;
  switch (action) {
    case NOTIFY_SET_BITS:
      t->notify_value[slot] |= value;
      break;

    case NOTIFY_INCREMENT:
      t->notify_value[slot]++;
      break;

    case NOTIFY_SET_VALUE_OVERWRITE:
      t->notify_value[slot] = value;
      break;

    case NOTIFY_SET_VALUE_NO_OVERWRITE:
      if(t->notify_state[slot] == NOTIFY_PENDING) {
        delivered = 0;
      } else {
        t->notify_value[slot] = value;
      }
      break;

    case NOTIFY_NO_ACTION:
    default:
      break;
  }

  if(delivered) {
    /* This order is important
     * wakes, may yield caller ...THEN sets the latch
    */
    t->notify_state[slot] = NOTIFY_PENDING;
    *preempt = notify_wake_if_blocked(t, slot);
  }

  return delivered;
}

__itcm int notify_indexed(task_handle_t h, uint32_t slot, uint32_t value, notify_action_e action) {
  if(slot >= CONFIG_NOTIFY_SLOTS) {
    return -1;
  }

  enter_critical();
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL) {
      exit_critical();
      return -1;
    }

    int preempt = 0;
    int delivered = notify_apply(t, slot, value, action, &preempt);

  exit_critical();
  if(preempt) {
    yield();
  }

  return delivered;
}

__itcm uint32_t notify_indexed_from_isr(task_handle_t h, uint32_t slot, uint32_t value, notify_action_e action) {
  if(slot >= CONFIG_NOTIFY_SLOTS) {
    return 0;
  }

  uint32_t bpr = enter_critical_isr();
    tcb_t* t = resolve_task_handle(h);
    if(t == NULL) {
      exit_critical_isr(bpr);
      return 0;
    }

    int preempt = 0;
    (void)notify_apply(t, slot, value, action, &preempt);

  exit_critical_isr(bpr);
  return preempt;
}
// task notifications - end
