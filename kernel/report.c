#include <cronus/tasks.h>

#include <stdint.h>
#include <sys/types.h>
#include <cronus/config.h>
#include <cronus/uart.h>
#include <kernel.h>

int task_free_words(const tcb_t* t) {
  int free_words = 0;
  for (uint32_t* p = t->stack_base; p < t->stack_base + t->stack_size; p++) {
    if (*p == STACK_FILL) {
      free_words++;
    }
    else {
      break;
    }
  }
  return free_words;
}

static const char* task_state_as_str(const tcb_t* t) {
  switch (t->state) {
    case TASK_RUNNING:
      return "running";

    case TASK_READY:
      return "ready";

    case TASK_SLEEP:
      return "sleeping";

    case TASK_SUSPEND:
      return "suspended";

    case TASK_DEAD:
      return "dead";

    case TASK_BLOCKED:
      if(t->wait_head != NULL) {
        return "blocked";
      }

      for(uint32_t s = 0; s < CONFIG_NOTIFY_SLOTS; s++) {
        if(t->notify_state[s] == NOTIFY_WAITING) {
          return "blocked:notify";
        }
      }
      break;

    default:
      return "???";
  }

  return "???";
}

void task_hwm(const tcb_t* t) {
  uart_printf("Task: %s, free stack: %d words, task state: %s, priority: %u(%u)\r\n",
    t->name, (unsigned)task_free_words(t), task_state_as_str(t), (unsigned)t->priority, (unsigned)t->base_priorty);
}

void task_reporter() {
  for (uint32_t i = 0; i  < num_tasks; i++) {
#if STACK_GUARD
    /*
     * Skip the current task because, on STACK_GUARD, MPU is armed
     * and reading the stake_base with task_hwm will trigger
     * stack overflow.
     */
    if(&tcbs[i] == curr_task) {
      continue;
    }
#endif
    task_hwm(&tcbs[i]);
  }
}
