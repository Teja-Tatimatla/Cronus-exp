/* The trace: what the DUT records about every sleep, job and event during a run, and how it sends all of
   it to the host afterwards. Recording is a few stores into RAM, so it barely disturbs the timing we are
   measuring. */
#include <stddef.h>
#include <stdint.h>

#include <cm7.h>
#include <cronus/critical.h>
#include <cronus/cstrings.h>
#include <cronus/pm.h>
#include <cronus/uart.h>
#include <imxrt1062.h>
#include <sleepsel.h>
#include <systimer.h>

/* The sleep and event buffers sit in OCRAM, in a section of their own. */
static struct sleep_rec sleep_buf[SLEEP_CAP] __attribute__((section(".ocram_trace")));
static struct ev_rec ev_buf[EV_CAP] __attribute__((section(".ocram_trace")));
static struct job_rec job_buf[JOB_CAP];

static volatile uint32_t n_sleep, n_job, n_ev;
static volatile uint32_t drop_sleep, drop_job, drop_ev;
static volatile uint8_t enabled;
/* cur is the sleep record being filled in right now, and t_wfi, t_wake and t_rest are the times the power
   code hands us along the way. */
static struct sleep_rec* cur;
static uint32_t t_wfi, t_wake, t_rest;
static volatile uint8_t last_state = PM_STAY_AWAKE;
static volatile uint8_t cold;
static struct run_stats stats;
static uint32_t crc;

/* Register snapshots taken at the WFI, once per state, for the state register table in the report. */
#define SNAP_REGS 18u
static const char* const snap_names[SNAP_REGS] = {
  "CCM_CACRR", "CCM_CBCDR", "CCM_CBCMR", "CCM_CSCMR1", "CCM_CLPCR", "CCM_CGPR", "PLL_ARM", "PLL_SYS", "PLL_USB1",
  "DCDC_REG0", "DCDC_REG3", "GPC_IMR1", "GPC_IMR2", "GPC_IMR3", "GPC_IMR4", "GPR1", "SCB_SCR", "GPT2_CR",
};
static uint32_t snap[PM_STATE_COUNT][SNAP_REGS];
static volatile uint8_t snap_arm, snap_have, snap_state;

/* Copies the registers that define a state. It runs right before the WFI, so it sees the state exactly as
   the board sleeps in it. */
static __itcm void snap_take(uint32_t* r) {
  r[0] = CCM_CACRR;
  r[1] = CCM_CBCDR;
  r[2] = CCM_CBCMR;
  r[3] = CCM_CSCMR1;
  r[4] = CCM_CLPCR;
  r[5] = CCM_CGPR;
  r[6] = CCM_ANALOG_PLL_ARM;
  r[7] = CCM_ANALOG_PLL_SYS;
  r[8] = CCM_ANALOG_PLL_USB1;
  r[9] = DCDC_REG0;
  r[10] = DCDC_REG3;
  r[11] = GPC_IMR(0);
  r[12] = GPC_IMR(1);
  r[13] = GPC_IMR(2);
  r[14] = GPC_IMR(3);
  r[15] = IOMUXC_GPR_GPR1;
  r[16] = SCB_SCR;
  r[17] = GPT2_CR;
}

/* Asks for one snapshot in each state, taken at that state's next sleep. */
void trace_snap_arm(void) {
  enter_critical_primask();
    snap_have = 0;
    snap_arm = (uint8_t)((1u << PM_STATE_COUNT) - 1u);
  exit_critical_primask();
}

/* Prints the snapshots as V lines, one per register and state. */
void trace_snap_print(void) {
  for(uint32_t s = 0; s < PM_STATE_COUNT; s++) {
    if(!(snap_have & (1u << s))) {
      continue;
    }
    for(uint32_t i = 0; i < SNAP_REGS; i++) {
      uart_puts("V,");
      uart_putc((char)('0' + s));
      uart_putc(',');
      uart_puts(snap_names[i]);
      uart_puts(",0x");
      for(int k = 28; k >= 0; k -= 4) {
        uart_putc("0123456789abcdef"[(snap[s][i] >> k) & 0xFu]);
      }
      uart_puts("\r\n");
    }
  }
}

/* Squeezes a count into 16 bits, saturating instead of wrapping around. */
static __itcm uint16_t sat16(uint32_t v) {
  return (v > 0xFFFFu) ? 0xFFFFu : (uint16_t)v;
}

/* Empties the buffers and zeroes the counters before a run. */
void trace_reset(void) {
  enter_critical_primask();
    n_sleep = n_job = n_ev = 0;
    drop_sleep = drop_job = drop_ev = 0;
    cur = NULL;
    for(uint32_t i = 0; i <= PM_STATE_COUNT; i++) {
      stats.sleeps[i] = stats.resid[i] = stats.resid_hi[i] = 0;
    }
    stats.other_wakes = stats.errors = 0;
  exit_critical_primask();
}

/* Recording only happens inside a run, so the console traffic between runs never shows up in the data. */
void trace_enable(int on) {
  enabled = (uint8_t)(on != 0);
}

/* Called by the kernel once it has decided how to idle. We raise the PM marker and start a sleep record
   with the decision time, the planned wake, the expected idle time, the chosen state and policy, and the
   states that were eligible. */
__itcm void pm_decision_hook(const struct pm_decision* d) {
  if(enabled && d->state != PM_STAY_AWAKE) {
    mark_set(MARK_PM);
  }

  snap_state = d->state;
  cur = NULL;
  if(!enabled) {
    return;
  }

  if(n_sleep >= SLEEP_CAP) {
    drop_sleep++;
    return;
  }

  cur = &sleep_buf[n_sleep];
  cur->t_dec = d->t_decide;
  cur->d_wakeat = d->wake_at - d->t_decide;
  cur->h_us = sat16(d->horizon / (SYSTIMER_HZ / 1000000u));
  cur->sp = (uint8_t)((d->state & 0x0Fu) | (uint8_t)(d->policy << 4));
  cur->fl = (uint8_t)(d->eligible & 0x0Fu);
}

/* Called at three points of every sleep: right before the WFI, right after it, and once clocks and voltage
   are back. We only take the time and flip the markers, which keeps it cheap. */
__itcm void pm_point_hook(enum pm_point p) {
  uint32_t now = GPT2_CNT;
  if(!enabled) {
    return;
  }

  if(p == PM_POINT_WFI) {
    t_wfi = now;
    uint8_t s = snap_state;
    /* A snapshot is waiting for this state, so take it now, right at the WFI. */
    if(s < PM_STATE_COUNT && (snap_arm & (1u << s))) {
      snap_take(snap[s]);
      snap_arm &= (uint8_t)~(1u << s);
      snap_have |= (uint8_t)(1u << s);
    }
    mark_clr(MARK_PM);
    mark_set(MARK_SLEEP);
  } else if(p == PM_POINT_WAKE) {
    mark_clr(MARK_SLEEP);
    mark_set(MARK_PM);
    t_wake = now;
  } else {
    mark_clr(MARK_PM);
    t_rest = now;
  }
}

/* Called when the kernel is back from a sleep. Here we work out why the board woke, add the sleep to the
   per-state totals and finish its record. */
__itcm void pm_done_hook(const struct pm_decision* d) {
  uint32_t now = GPT2_CNT;
  if(!enabled) {
    return;
  }
  mark_clr(MARK_PM | MARK_SLEEP);
  uint8_t s = (d->state == PM_STAY_AWAKE) ? (uint8_t)PM_STATE_COUNT : d->state;
  uint32_t wfi = t_wfi, wake = t_wake, rest = t_rest;
  if(s == PM_STATE_COUNT) {
    wfi = wake = rest = now;
  }

  /* Why did we wake? The timer compare, an event capture, some other interrupt, or an error from the power
     code. */
  uint32_t sr = systimer_status();
  uint8_t cause = 0;
  if(sr & GPT_SR_OF1) {
    cause |= CAUSE_TIMER;
  }
  if(sr & GPT_SR_IF1) {
    cause |= CAUSE_CAPTURE;
  }
  if(cause == 0u && (SCB_ICSR & ICSR_VECTPENDING)) {
    cause |= CAUSE_OTHER;
    stats.other_wakes++;
  }
  if(d->rc != 0) {
    cause |= CAUSE_ERROR;
    stats.errors++;
  }

  /* Residency is the time from the WFI to the wake. Staying awake counts as the whole idle time. */
  uint32_t slept = (s == PM_STATE_COUNT) ? (now - d->t_decide) : (wake - wfi);
  uint32_t before = stats.resid[s];
  stats.resid[s] += slept;
  /* The 32-bit sum wrapped around, so carry into the high word. */
  if(stats.resid[s] < before) {
    stats.resid_hi[s]++;
  }

  stats.sleeps[s]++;
  last_state = d->state;
  /* Any sleep deeper than S0 leaves the next job running cold, and the job records flag it. */
  if(s != PM_S0_LIGHT && s != PM_STATE_COUNT) {
    cold = 1u;
  }

  if(cur != NULL) {
    cur->d_wake = wake - d->t_decide;
    cur->d_wfi = sat16(wfi - d->t_decide);
    cur->d_rest = sat16(rest - wake);
    cur->fl = (uint8_t)(cur->fl | (uint8_t)(cause << 4));
    n_sleep++;
    cur = NULL;
  }
}

/* The state of the last sleep. The capture interrupt reads it to tag every event with the state it found
   the board in. */
__itcm uint8_t trace_last_state(void) {
  return last_state;
}

/* Hands the cold flag to the next job and clears it, so only the first job after a deep sleep gets it. */
__itcm uint8_t trace_take_cold(void) {
  uint8_t c = cold;
  cold = 0u;
  return c;
}

/* Logs one job, with its start and end relative to the release. Tasks of different priorities can get here
   at the same time, so the slot is claimed inside a critical section. */
__itcm void trace_job(uint8_t task, uint32_t rel, uint32_t start, uint32_t end, uint16_t seq, uint8_t fl) {
  if(!enabled) {
    return;
  }

  uint32_t bpr = enter_critical_isr();
    if(n_job >= JOB_CAP) {
      drop_job++;
    } else {
      struct job_rec* r = &job_buf[n_job++];
      r->t_rel = rel;
      r->d_start = start - rel;
      r->d_end = end - rel;
      r->seq = seq;
      r->task = task;
      r->fl = fl;
    }

  exit_critical_isr(bpr);
}

/* Logs one external event, with every time relative to the edge. */
__itcm void trace_ev(uint32_t edge, uint32_t isr, uint32_t ready, uint32_t start, uint32_t end, uint16_t seq, uint8_t fl, uint8_t state) {
  if(!enabled) {
    return;
  }

  uint32_t bpr = enter_critical_isr();
    if(n_ev >= EV_CAP) {
      drop_ev++;
    } else {
      struct ev_rec* r = &ev_buf[n_ev++];
      r->t_edge = edge;
      r->d_isr = isr - edge;
      r->d_ready = ready - edge;
      r->d_start = start - edge;
      r->d_end = end - edge;
      r->seq = seq;
      r->fl = fl;
      r->state = state;
    }

  exit_critical_isr(bpr);
}

/* A consistent copy of the per-state totals for the stats command. */
void trace_stats(struct run_stats* out) {
  enter_critical_primask();
    cr_memcpy(out, &stats, sizeof stats);
  exit_critical_primask();
}

/* Feeds one byte into the dump's CRC-32. */
static void crc_byte(uint8_t b) {
  crc ^= b;

  for(uint32_t k = 0; k < 8u; k++) {
    crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));   /* IEEE 802.3 CRC-32, reflected */
  }
}

/* The dump's output helpers. Every character passes through the CRC on its way out. */
static void out_c(char c) {
  crc_byte((uint8_t)c);
  uart_putc(c);
}

static void out_s(const char* s) {
  while(*s) {
    out_c(*s++);
  }
}

/* Decimal without the C library: build the digits backwards, then send them in order. */
static void out_u(uint32_t v) {
  char tmp[10];
  uint32_t n = 0;

  do {
    tmp[n++] = (char)('0' + v % 10u);
    v /= 10u;
  } while(v != 0u);

  while(n) {
    out_c(tmp[--n]);
  }
}

static void out_f(uint32_t v) {
  out_c(',');
  out_u(v);
}

/* Sends the whole trace: an H header with the record counts and drops, the R and W totals, then every S, J
   and E record, and last the CRC. Recording is paused while it runs. */
void trace_dump(const char* run) {
  uint8_t was = enabled;
  enabled = 0;
  crc = 0xFFFFFFFFu;
  out_s("H,");
  out_s(run);
  out_f(SYSTIMER_HZ);
  out_f(n_sleep); out_f(drop_sleep);
  out_f(n_job); out_f(drop_job);
  out_f(n_ev); out_f(drop_ev);
  out_f(tasks_ev_lost());
  out_s("\r\n");

  for(uint32_t i = 0; i <= PM_STATE_COUNT; i++) {
    out_s("R");
    out_f(i);
    out_f(stats.sleeps[i]);
    out_f(stats.resid_hi[i]);
    out_f(stats.resid[i]);
    out_s("\r\n");
  }

  out_s("W");
  out_f(stats.other_wakes);
  out_f(stats.errors);
  out_s("\r\n");

  for(uint32_t i = 0; i < n_sleep; i++) {
    const struct sleep_rec* r = &sleep_buf[i];
    out_s("S");
    out_f(r->t_dec); out_f(r->d_wake); out_f(r->d_wakeat);
    out_f(r->d_wfi); out_f(r->d_rest); out_f(r->h_us);
    out_f(r->sp & 0x0Fu); out_f(r->sp >> 4);
    out_f(r->fl & 0x0Fu); out_f(r->fl >> 4);
    out_s("\r\n");
  }

  for(uint32_t i = 0; i < n_job; i++) {
    const struct job_rec* r = &job_buf[i];
    out_s("J");
    out_f(r->t_rel); out_f(r->d_start); out_f(r->d_end);
    out_f(r->seq); out_f(r->task); out_f(r->fl);
    out_s("\r\n");
  }

  for(uint32_t i = 0; i < n_ev; i++) {
    const struct ev_rec* r = &ev_buf[i];
    out_s("E");
    out_f(r->t_edge); out_f(r->d_isr); out_f(r->d_ready);
    out_f(r->d_start); out_f(r->d_end);
    out_f(r->seq); out_f(r->fl); out_f(r->state);
    out_s("\r\n");
  }

  /* The C line itself is sent outside the CRC, since it carries the CRC. */
  uint32_t c = ~crc;
  uart_puts("C,");

  for(int k = 28; k >= 0; k -= 4) {
    uart_putc("0123456789abcdef"[(c >> k) & 0xFu]);
  }

  uart_puts("\r\nEND\r\n");
  enabled = was;
}
