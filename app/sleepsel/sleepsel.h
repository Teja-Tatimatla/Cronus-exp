/* Shared pieces of the sleep-selection app: the marker pins the logic analyzer watches, the layout of the
   trace records, and the functions the other files of the app call. */
#pragma once

#include <stdint.h>

#include <cronus/pm.h>
#include <imxrt1062.h>

/* Each marker is one pin of GPIO6. Setting or clearing it is a single store, so the analyzer sees the edge
   within a few nanoseconds of the code that made it. */
#define MARK_PM     (1u << 18)
#define MARK_SLEEP  (1u << 23)
#define MARK_ISR    (1u << 22)
#define MARK_DONE   (1u << 17)
#define MARK_SYNC   (1u << 16)
#define MARK_ALL    (MARK_PM | MARK_SLEEP | MARK_ISR | MARK_DONE | MARK_SYNC)

/* How many records each trace buffer holds. Once a buffer is full, new records are counted as dropped
   rather than overwriting older ones. */
#define SLEEP_CAP   20000u
#define JOB_CAP     12000u
#define EV_CAP      4000u
#define EV_RING     64u
#define NUM_PTASKS  3u

/* Why a sleep ended. These bits go into the upper half of a sleep record's flags. */
#define CAUSE_TIMER   0x1u
#define CAUSE_CAPTURE 0x2u
#define CAUSE_OTHER   0x4u
#define CAUSE_ERROR   0x8u

/* Flags on job and event records. VALID means the busy loop produced its expected result, COLD that the
   job was the first one after a deep sleep, and LOST_BEFORE that an event just before this one never made
   it into the queue. */
#define JOB_VALID     0x1u
#define JOB_COLD      0x2u
#define EV_LOST_BEFORE 0x2u
#define EV_COLD       0x4u

/* One record per sleep. Times are GPT2 counts. t_dec is when the kernel decided to sleep, and the d_
   fields are offsets from there (d_rest from the wake), which keeps each record small. h_us is the idle
   time the kernel expected, in microseconds. */
struct sleep_rec {
  uint32_t t_dec;
  uint32_t d_wake;
  uint32_t d_wakeat;
  uint16_t d_wfi;
  uint16_t d_rest;
  uint16_t h_us;
  uint8_t  sp;   /* state in the low nibble, policy in the high nibble */
  uint8_t  fl;   /* eligible states in the low nibble, wake cause in the high nibble */
};

/* One record per job: its release time, and when it started and ended relative to that release. */
struct job_rec {
  uint32_t t_rel;
  uint32_t d_start;
  uint32_t d_end;
  uint16_t seq;
  uint8_t  task;
  uint8_t  fl;
};

/* One record per external event. t_edge is the hardware capture of the EVENT edge, and the d_ fields are
   measured from that edge: the interrupt, the event task being made ready, and the job's start and end.
   state is the sleep state the event found the board in. */
struct ev_rec {
  uint32_t t_edge;
  uint32_t d_isr;
  uint32_t d_ready;
  uint32_t d_start;
  uint32_t d_end;
  uint16_t seq;
  uint8_t  fl;
  uint8_t  state;
};

/* Settings of one synthetic task, filled in by the task command. expect is the busy loop's known result,
   which lets us check that every job really ran its full loop. */
struct ptask {
  uint32_t period_ms;
  uint32_t iters;
  uint32_t seed;
  uint32_t expect;
  uint8_t  active;
};

/* Per-state totals for the R lines: the number of sleeps and the total time asleep, kept as a 64-bit count
   split over resid and resid_hi. The extra slot at the end is for the times the kernel stayed awake. */
struct run_stats {
  uint32_t sleeps[PM_STATE_COUNT + 1u];
  uint32_t resid[PM_STATE_COUNT + 1u];
  uint32_t resid_hi[PM_STATE_COUNT + 1u];
  uint32_t other_wakes;
  uint32_t errors;
};

/* GPIO6 has separate set and clear registers, so these touch only the pins in m and never disturb the
   others. */
static inline void mark_set(uint32_t m) {
  GPIO6_DR_SET = m;
}

static inline void mark_clr(uint32_t m) {
  GPIO6_DR_CLEAR = m;
}

/* Clears a marker only once counts timer ticks have passed since the start time, so even a very short
   pulse is wide enough to see. */
static inline void mark_clr_after(uint32_t m, uint32_t since, uint32_t counts) {
  while((GPT2_CNT - since) < counts) {
  }
  GPIO6_DR_CLEAR = m;
}

/* Shared between the files of the app: the task settings, the trace, the synthetic tasks and the console. */
extern struct ptask ptasks[NUM_PTASKS];
extern struct ptask sporadic;

void trace_reset(void);
void trace_enable(int on);
void trace_job(uint8_t task, uint32_t rel, uint32_t start, uint32_t end, uint16_t seq, uint8_t fl);
void trace_ev(uint32_t edge, uint32_t isr, uint32_t ready, uint32_t start, uint32_t end, uint16_t seq, uint8_t fl, uint8_t state);
uint8_t trace_last_state(void);
uint8_t trace_take_cold(void);
void trace_stats(struct run_stats* out);
void trace_dump(const char* run);
void trace_snap_arm(void);
void trace_snap_print(void);

uint32_t compute(uint32_t iters, uint32_t seed);
void tasks_init(void);
void tasks_set_mode(char set);
void tasks_start(uint32_t lead_ms);
void tasks_stop(void);
uint32_t tasks_ev_lost(void);
void tasks_wtimer(uint32_t n);
int tasks_wtimer_done(void);
void tasks_set_ev_timeout(uint32_t ms);
void tasks_timer_test(uint32_t period_ms, int on);

void console_task(void);
