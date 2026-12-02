#pragma once

#include <stdint.h>

#include <cronus/pm.h>
#include <imxrt1062.h>

#define MARK_PM     (1u << 18)
#define MARK_SLEEP  (1u << 23)
#define MARK_ISR    (1u << 22)
#define MARK_DONE   (1u << 17)
#define MARK_SYNC   (1u << 16)
#define MARK_ALL    (MARK_PM | MARK_SLEEP | MARK_ISR | MARK_DONE | MARK_SYNC)

#define SLEEP_CAP   20000u
#define JOB_CAP     12000u
#define EV_CAP      4000u
#define EV_RING     64u
#define NUM_PTASKS  3u

#define CAUSE_TIMER   0x1u
#define CAUSE_CAPTURE 0x2u
#define CAUSE_OTHER   0x4u
#define CAUSE_ERROR   0x8u

#define JOB_VALID     0x1u
#define JOB_COLD      0x2u
#define EV_LOST_BEFORE 0x2u
#define EV_COLD       0x4u

struct sleep_rec {
  uint32_t t_dec;
  uint32_t d_wake;
  uint32_t d_wakeat;
  uint16_t d_wfi;
  uint16_t d_rest;
  uint16_t h_us;
  uint8_t  sp;
  uint8_t  fl;
};

struct job_rec {
  uint32_t t_rel;
  uint32_t d_start;
  uint32_t d_end;
  uint16_t seq;
  uint8_t  task;
  uint8_t  fl;
};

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

struct ptask {
  uint32_t period_ms;
  uint32_t iters;
  uint32_t seed;
  uint32_t expect;
  uint8_t  active;
};

struct run_stats {
  uint32_t sleeps[PM_STATE_COUNT + 1u];
  uint32_t resid[PM_STATE_COUNT + 1u];
  uint32_t resid_hi[PM_STATE_COUNT + 1u];
  uint32_t other_wakes;
  uint32_t errors;
};

static inline void mark_set(uint32_t m) {
  GPIO6_DR_SET = m;
}

static inline void mark_clr(uint32_t m) {
  GPIO6_DR_CLEAR = m;
}

static inline void mark_clr_after(uint32_t m, uint32_t since, uint32_t counts) {
  while((GPT2_CNT - since) < counts) {
  }
  GPIO6_DR_CLEAR = m;
}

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
