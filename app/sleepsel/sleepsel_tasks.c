/* The synthetic workload: three periodic tasks, the external-event task, and the small tasks the
   wake-timing runs use. */
#include <stddef.h>
#include <stdint.h>

#include <cm7.h>
#include <cronus/config.h>
#include <cronus/critical.h>
#include <cronus/sem.h>
#include <cronus/tasks.h>
#include <cronus/timer.h>
#include <imxrt1062.h>
#include <sleepsel.h>
#include <systimer.h>

#define STACK_WORDS 256u
/* One microsecond of GPT2 counts, the width of our shortest marker pulse. */
#define PULSE_COUNTS (SYSTIMER_HZ / 1000000u)

struct ptask ptasks[NUM_PTASKS];
struct ptask sporadic;

static uint32_t stk_p[NUM_PTASKS][STACK_WORDS] __attribute__((aligned(32)));
static uint32_t stk_s[STACK_WORDS] __attribute__((aligned(32)));
static uint32_t stk_w[STACK_WORDS] __attribute__((aligned(32)));

static semaphore_t gate[NUM_PTASKS];
static semaphore_t gate_w;
static semaphore_t ev_sem;

/* running says whether a run is on, and tick0 is the tick every task's first release lines up on, so each
   run starts with the tasks in the same phase. */
static volatile uint8_t running;
static volatile uint32_t tick0;
static volatile uint32_t ev_timeout = SEM_WAIT_FOREVER;
static volatile uint32_t wt_n;
static volatile uint8_t wt_done = 1u;
static uint32_t stk_td[CONFIG_TIMER_TASK_STACK] __attribute__((aligned(32)));
static timer_t tk_timer;
static uint16_t tk_seq;
static uint32_t tk_tick0;

/* The capture interrupt hands events to the event task through this ring. Each slot keeps the edge time,
   when the interrupt ran, when the task was made ready, and the state the board was sleeping in. */
static struct {
  uint32_t t_edge;
  uint32_t t_isr;
  uint32_t t_ready;
  uint8_t  state;
} ring[EV_RING];
static volatile uint32_t ev_head, ev_tail, ev_lost;
static volatile uint8_t lost_flag;

/* The synthetic work is an xorshift loop. Every iteration feeds the result, so the compiler cannot skip
   any of it, and comparing the result with the expected value tells us the job really ran. */
__itcm uint32_t compute(uint32_t iters, uint32_t seed) {
  uint32_t x = seed | 1u;
  uint32_t acc = 0;

  for(uint32_t i = 0; i < iters; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    acc += x ^ (acc >> 3);
  }

  return acc;
}

/* Body of p0, p1 and p2. Each one parks at its gate until a run starts, then releases itself every
   period_ms ticks, runs its busy loop and logs a job record. p0 also pulses SYNC as each of its jobs
   starts, which is how the logger keeps its clock in step with ours. */
static __itcm void periodic_body(uint32_t id) {
  struct ptask* p = &ptasks[id];
  uint32_t last = 0;
  uint16_t seq = 0;

  for(;;) {
    if(!running || !p->active) {
      sem_take(&gate[id], SEM_WAIT_FOREVER);
      /* Start one period early, so the first delay below lands exactly on tick0. */
      last = tick0 - p->period_ms;
      seq = 0;
      continue;
    }
    task_delay_until(&last, p->period_ms);
    if(!running) {
      continue;
    }
    uint32_t start = systimer_now();
    if(id == 0u) {
      mark_set(MARK_SYNC);
    }
    uint32_t rel = systimer_tick_to_count(last);
    /* The first job after a deep sleep runs with cold caches, and we flag it so the analysis can look at
       it separately. */
    uint8_t fl = trace_take_cold() ? JOB_COLD : 0u;
    mark_clr_after(MARK_SYNC, start, PULSE_COUNTS);
    uint32_t r = compute(p->iters, p->seed);
    uint32_t end = systimer_now();
    if(r == p->expect) {
      fl |= JOB_VALID;
    }
    trace_job((uint8_t)id, rel, start, end, seq++, fl);
  }
}

/* The three periodic tasks share one body and differ only in their index. */
static __itcm void p0_entry(void) { periodic_body(0); }
static __itcm void p1_entry(void) { periodic_body(1); }
static __itcm void p2_entry(void) { periodic_body(2); }

/* Runs in the GPT2 capture interrupt when an EVENT edge arrives, and at is the hardware capture of the
   edge itself. We note when the interrupt ran, queue the event and wake the event task. If the ring is
   full the event is counted as lost and the next one is flagged. */
static __itcm void on_capture(uint32_t at, void* arg) {
  (void)arg;
  uint32_t t_isr = GPT2_CNT;
  mark_set(MARK_ISR);

  uint32_t h = ev_head;
  uint32_t next = (h + 1u) % EV_RING;
  if(next == ev_tail) {
    ev_lost++;
    lost_flag = 1u;
    mark_clr(MARK_ISR);
    return;
  }

  ring[h].t_edge = at;
  ring[h].t_isr = t_isr;
  ring[h].state = trace_last_state();
  /* Make sure the slot is written before the head moves, since the task reads the slot as soon as it sees
     the new head. */
  __asm volatile ("dmb" ::: "memory");

  ev_head = next;
  int pre = sem_give_from_isr(&ev_sem);
  /* Ready is the moment the semaphore made the event task runnable. */
  ring[h].t_ready = GPT2_CNT;
  /* If the event task now outranks the task we interrupted, switch to it on the way out. */
  if(pre > 0) {
    SCB_ICSR = ICSR_PENDSVSET;
  }

  mark_clr(MARK_ISR);
}

/* The external-event task. For every event it runs its busy loop, raises DONE for the logger when it is
   done, and logs the event with all of its timestamps. */
static __itcm void sporadic_entry(void) {
  uint16_t seq = 0;
  for(;;) {
    if(sem_take(&ev_sem, ev_timeout) <= 0) {
      continue;
    }
    if(ev_tail == ev_head) {
      continue;
    }
    uint32_t t = ev_tail;
    uint32_t start = systimer_now();
    uint8_t fl = lost_flag ? EV_LOST_BEFORE : 0u;
    lost_flag = 0u;
    if(trace_take_cold()) {
      fl |= EV_COLD;
    }
    uint32_t r = compute(sporadic.iters, sporadic.seed);
    uint32_t end = systimer_now();
    if(r == sporadic.expect) {
      fl |= JOB_VALID;
    }
    mark_set(MARK_DONE);
    trace_ev(ring[t].t_edge, ring[t].t_isr, ring[t].t_ready, start, end, seq++, fl, ring[t].state);
    ev_tail = (t + 1u) % EV_RING;
    mark_clr_after(MARK_DONE, end, PULSE_COUNTS);
  }
}

/* Delays for the timer-wake runs, mixed so the wakes never settle into a fixed rhythm. */
static const uint8_t wt_ms[] = { 1, 2, 3, 5, 8, 13, 21, 4, 7, 11 };

/* The timer-wake task. Each round sleeps until a release a few milliseconds away and logs how late it
   started, which is what the timer side of the wake table is built from. */
static __itcm void wtimer_entry(void) {
  for(;;) {
    sem_take(&gate_w, SEM_WAIT_FOREVER);
    for(uint32_t i = 0; i < wt_n; i++) {
      uint32_t due = get_tick_count();
      task_delay_until(&due, wt_ms[i % sizeof(wt_ms)]);
      uint32_t start = systimer_now();
      uint32_t rel = systimer_tick_to_count(due);
      trace_job(3u, rel, start, systimer_now(), (uint16_t)i, JOB_VALID);
    }
    wt_done = 1u;
  }
}

/* Callback of the software-timer check. It works out which period this call belongs to and logs the call
   against that period's nominal time, so lateness and drift both show up. */
static void tk_cb(timer_t* t) {
  uint32_t now = systimer_now();
  uint32_t k = (get_tick_count() - tk_tick0 + t->period / 2u) / t->period;
  uint32_t nominal = systimer_tick_to_count(tk_tick0 + k * t->period);
  trace_job(4u, nominal, now, systimer_now(), tk_seq++, JOB_VALID);
}

/* Starts or stops the periodic software timer used by the kernel check. */
void tasks_timer_test(uint32_t period_ms, int on) {
  if(on) {
    tk_seq = 0;
    init_timer(&tk_timer, "tk", period_ms, 1, 0, tk_cb, NULL);
    tk_tick0 = get_tick_count();
    timer_start(&tk_timer, 100);
  } else {
    timer_stop(&tk_timer, 100);
  }
}

/* Creates the timer daemon, the semaphores and the tasks once at boot. A larger number is a higher
   priority here, so the timer-wake task comes first, then the event task, then p0, p1 and p2. */
void tasks_init(void) {
  init_timer_daemon(stk_td);
  for(uint32_t i = 0; i < NUM_PTASKS; i++) {
    sem_init_binary(&gate[i], 0);
  }
  sem_init_binary(&gate_w, 0);
  sem_init(&ev_sem, 0, (int32_t)EV_RING);

  create_task(stk_p[0], p0_entry, STACK_WORDS, 4, "p0");
  create_task(stk_p[1], p1_entry, STACK_WORDS, 3, "p1");
  create_task(stk_p[2], p2_entry, STACK_WORDS, 2, "p2");
  create_task(stk_s, sporadic_entry, STACK_WORDS, 5, "ext");
  create_task(stk_w, wtimer_entry, STACK_WORDS, 6, "wt");
}

/* Picks the task set. A runs p0, p1 and p2, B runs p0 and p1 plus external events, X runs external events
   only, and any other letter (we use N) runs none of them. */
void tasks_set_mode(char set) {
  ptasks[0].active = (set == 'A' || set == 'B') && ptasks[0].period_ms != 0u;
  ptasks[1].active = (set == 'A' || set == 'B') && ptasks[1].period_ms != 0u;
  ptasks[2].active = (set == 'A') && ptasks[2].period_ms != 0u;
  if(set == 'B' || set == 'X') {
    ev_head = ev_tail = 0;
    systimer_capture_start(on_capture, NULL);
  } else {
    systimer_capture_stop();
  }
}

/* How long the event task waits before it loops around, where 0 means forever. */
void tasks_set_ev_timeout(uint32_t ms) {
  ev_timeout = (ms == 0u) ? SEM_WAIT_FOREVER : ms;
}

/* Starts a run. Every active task's first release is lead_ms ticks from now. */
void tasks_start(uint32_t lead_ms) {
  tick0 = get_tick_count() + lead_ms;
  running = 1u;
  for(uint32_t i = 0; i < NUM_PTASKS; i++) {
    if(ptasks[i].active) {
      sem_give(&gate[i]);
    }
  }
}

/* Stops a run. Event capture stops, and each periodic task finishes the job it is in and then parks at its
   gate. */
void tasks_stop(void) {
  running = 0u;
  systimer_capture_stop();
}

/* Events dropped because the ring was full, reported in the dump header. */
uint32_t tasks_ev_lost(void) {
  return ev_lost;
}

/* Starts n timer wakes on the timer-wake task, and tasks_wtimer_done says when they are finished. */
void tasks_wtimer(uint32_t n) {
  wt_n = n;
  wt_done = 0u;
  sem_give(&gate_w);
}

int tasks_wtimer_done(void) {
  return wt_done;
}
