#include <stdint.h>

#include <clock.h>
#include <cm7.h>
#include <cronus/config.h>
#include <cronus/critical.h>
#include <cronus/cstrings.h>
#include <cronus/pm.h>
#include <cronus/sem.h>
#include <cronus/tasks.h>
#include <cronus/uart.h>
#include <imxrt1062.h>
#include <lpm.h>
#include <sleepsel.h>
#include <systimer.h>

#define LINE_MAX     160u
#define MAX_ARGS     10u
#define CPU          (SYSTIMER_HZ / 1000000u)
#define TRIAL_LEAD   20u
#define ANY_ARGS     0xFFu
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define CMD_ARGS     __attribute__((unused)) uint32_t argc, __attribute__((unused)) char** argv
#define REG(r)       { #r, &(r) }
#define REG_AS(n, r) { n, &(r) }

typedef void cmd_fn(uint32_t argc, char** argv);

struct command {
  const char* name;
  uint8_t     min_args;
  uint8_t     max_args;
  cmd_fn*     run;
};

struct info_reg {
  const char*        name;
  volatile uint32_t* addr;
};

static cmd_fn cmd_info, cmd_cal, cmd_task, cmd_set, cmd_policy, cmd_model, cmd_budget,
              cmd_evto, cmd_trial, cmd_tktest, cmd_wtimer, cmd_cycle, cmd_marker,
              cmd_crit, cmd_snap, cmd_regs, cmd_stats, cmd_dump, cmd_reset;

static char line[LINE_MAX];
static semaphore_t crit_sem;
static uint8_t run_policy = PM_POLICY_LIGHT;
static uint8_t run_forced = PM_S0_LIGHT;

static const char* const policy_names[PM_POLICY_COUNT] = { "light", "energy", "deadline", "forced" };

static const struct info_reg info_regs[] = {
  REG_AS("DIGPROG", USB_ANALOG_DIGPROG),
  REG(CCM_CACRR), REG(CCM_CBCDR), REG(CCM_CBCMR), REG(CCM_CSCMR1), REG(CCM_CSCDR1),
  REG(CCM_CLPCR), REG(CCM_CGPR),
  REG(CCM_CCGR0), REG(CCM_CCGR1), REG(CCM_CCGR2), REG(CCM_CCGR3),
  REG(CCM_CCGR4), REG(CCM_CCGR5), REG(CCM_CCGR6),
  REG_AS("PLL_ARM", CCM_ANALOG_PLL_ARM), REG_AS("PLL_SYS", CCM_ANALOG_PLL_SYS),
  REG_AS("PLL_USB1", CCM_ANALOG_PLL_USB1),
  REG_AS("PFD_480", CCM_ANALOG_PFD_480), REG_AS("PFD_528", CCM_ANALOG_PFD_528),
  REG(DCDC_REG0), REG(DCDC_REG1), REG(DCDC_REG2), REG(DCDC_REG3),
  REG(PMU_REG_CORE), REG(PMU_MISC0),
  REG_AS("GPC_IMR1", GPC_IMR(0)), REG_AS("GPC_IMR2", GPC_IMR(1)),
  REG_AS("GPC_IMR3", GPC_IMR(2)), REG_AS("GPC_IMR4", GPC_IMR(3)), REG(GPC_IMR5),
  REG_AS("GPR1", IOMUXC_GPR_GPR1), REG_AS("GPR16", IOMUXC_GPR_GPR16),
  REG_AS("GPR17", IOMUXC_GPR_GPR17), REG_AS("GPR26", IOMUXC_GPR_GPR26),
  REG(SCB_CCR), REG(SCB_SCR), REG(GPT2_CR), REG(GPT2_PR),
  REG_AS("VTOR", SCB_VTOR),
};

static const struct command commands[] = {
  { "info",   0, ANY_ARGS, cmd_info   },
  { "cal",    0, ANY_ARGS, cmd_cal    },
  { "task",   4, 4,        cmd_task   },
  { "set",    1, 1,        cmd_set    },
  { "policy", 1, ANY_ARGS, cmd_policy },
  { "model",  7, 7,        cmd_model  },
  { "budget", 1, 1,        cmd_budget },
  { "evto",   1, 1,        cmd_evto   },
  { "trial",  1, 1,        cmd_trial  },
  { "tktest", 2, 2,        cmd_tktest },
  { "wtimer", 1, 1,        cmd_wtimer },
  { "cycle",  3, 3,        cmd_cycle  },
  { "marker", 0, ANY_ARGS, cmd_marker },
  { "crit",   0, ANY_ARGS, cmd_crit   },
  { "snap",   0, ANY_ARGS, cmd_snap   },
  { "regs",   0, ANY_ARGS, cmd_regs   },
  { "stats",  0, ANY_ARGS, cmd_stats  },
  { "dump",   1, 1,        cmd_dump   },
  { "reset",  0, ANY_ARGS, cmd_reset  },
};

static uint32_t parse_u32(const char* s) {
  uint32_t v = 0u;

  if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    for(s += 2; *s; s++) {
      uint32_t d;
      if(*s >= '0' && *s <= '9') {
        d = (uint32_t)(*s - '0');
      } else if(*s >= 'a' && *s <= 'f') {
        d = (uint32_t)(*s - 'a' + 10);
      } else if(*s >= 'A' && *s <= 'F') {
        d = (uint32_t)(*s - 'A' + 10);
      } else {
        break;
      }
      v = (v << 4) | d;
    }
    return v;
  }

  for(; *s >= '0' && *s <= '9'; s++) {
    v = v * 10u + (uint32_t)(*s - '0');
  }

  return v;
}

static int32_t parse_i32(const char* s) {
  return (*s == '-') ? -(int32_t)parse_u32(s + 1) : (int32_t)parse_u32(s);
}

static uint32_t arg_uint(uint32_t argc, char** argv, uint32_t i) {
  return (i < argc) ? parse_u32(argv[i]) : 0u;
}

static int32_t arg_int(uint32_t argc, char** argv, uint32_t i) {
  return (i < argc) ? parse_i32(argv[i]) : 0;
}

static void put_hex(uint32_t v) {
  uart_puts("0x");
  for(int k = 28; k >= 0; k -= 4) {
    uart_putc("0123456789abcdef"[(v >> k) & 0xFu]);
  }
}

static void reg(const char* name, uint32_t v) {
  uart_puts("I,");
  uart_puts(name);
  uart_putc(',');
  put_hex(v);
  uart_puts("\r\n");
}

static void cmd_info(CMD_ARGS) {
  uart_printf("I,git,%s\r\nI,cc,%s\r\nI,built,%s %s\r\nI,systimer_hz,%u\r\n",
              CRONUS_GIT, __VERSION__, __DATE__, __TIME__, (unsigned)SYSTIMER_HZ);

  for(uint32_t i = 0; i < ARRAY_LEN(info_regs); i++) {
    reg(info_regs[i].name, *info_regs[i].addr);
  }

  for(uint32_t s = 0; s < PM_STATE_COUNT; s++) {
    uart_printf("I,state_ok_%u,%d\r\n", (unsigned)s, lpm_state_ok((enum pm_state)s));
  }
}

static void cmd_cal(CMD_ARGS) {
  const uint32_t n = 100000u;

  enter_critical_primask();
    uint32_t c0 = DWT_CYCCNT;
    uint32_t r = compute(n, 1u);
    uint32_t c1 = DWT_CYCCNT;
  exit_critical_primask();

  uart_printf("K,%u,%u,%u\r\n", (unsigned)n, (unsigned)(c1 - c0), (unsigned)r);
}

static void cmd_task(CMD_ARGS) {
  uint32_t i = arg_uint(argc, argv, 1);
  uint32_t period = arg_uint(argc, argv, 2);
  uint32_t iters = arg_uint(argc, argv, 3);
  uint32_t seed = arg_uint(argc, argv, 4);

  struct ptask* p = (i < NUM_PTASKS) ? &ptasks[i] : &sporadic;
  p->period_ms = period;
  p->iters = iters;
  p->seed = seed;
  p->expect = compute(iters, seed);

  enter_critical_primask();
    uint32_t c0 = DWT_CYCCNT;
    (void)compute(iters, seed);
    uint32_t c1 = DWT_CYCCNT;
  exit_critical_primask();

  uart_printf("T,%u,%u,%u,%u,%u\r\n", (unsigned)i, (unsigned)period, (unsigned)iters,
              (unsigned)p->expect, (unsigned)(c1 - c0));
}

static void cmd_model(CMD_ARGS) {
  uint32_t s = arg_uint(argc, argv, 1);
  uint32_t usable = arg_uint(argc, argv, 2);
  uint32_t min_h_us = arg_uint(argc, argv, 3);
  uint32_t adv_us = arg_uint(argc, argv, 4);
  uint32_t lat_us = arg_uint(argc, argv, 5);
  int32_t a_nj = arg_int(argc, argv, 6);
  uint32_t p_uw = arg_uint(argc, argv, 7);
  struct pm_state_model m = {
    .min_h = min_h_us * CPU,
    .advance = adv_us * CPU,
    .latency = lat_us * CPU,
    .a_nj = a_nj,
    .p_uw = p_uw,
    .usable = (uint8_t)(usable != 0u),
  };

  pm_set_model((enum pm_state)s, &m);
  uart_printf("M,%u,%u,%u,%u,%u,%d,%u\r\n", (unsigned)s, (unsigned)usable, (unsigned)min_h_us,
              (unsigned)adv_us, (unsigned)lat_us, (int)a_nj, (unsigned)p_uw);
}

static void window_policy(int on) {
  if(on) {
    pm_set_policy((enum pm_policy)run_policy, run_forced);
  } else {
    pm_set_policy(PM_POLICY_LIGHT, PM_S0_LIGHT);
  }
}

static void run_trial(uint32_t ms) {
  trace_reset();
  trace_enable(1);
  window_policy(1);
  tasks_start(TRIAL_LEAD);
  task_delay(ms + TRIAL_LEAD);
  tasks_stop();
  task_delay(50);
  window_policy(0);
  trace_enable(0);
  uart_printf("D,trial,%u\r\n", (unsigned)ms);
}

static void cmd_trial(CMD_ARGS) {
  run_trial(arg_uint(argc, argv, 1));
}

static void cmd_tktest(CMD_ARGS) {
  tasks_timer_test(arg_uint(argc, argv, 1), 1);
  run_trial(arg_uint(argc, argv, 2));
  tasks_timer_test(0, 0);
}

static void cmd_wtimer(CMD_ARGS) {
  uint32_t n = arg_uint(argc, argv, 1);
  trace_reset();
  trace_enable(1);
  window_policy(1);
  tasks_wtimer(n);

  while(!tasks_wtimer_done()) {
    task_delay(100);
  }

  window_policy(0);
  trace_enable(0);
  uart_printf("D,wtimer,%u\r\n", (unsigned)n);
}

static __itcm void pulse_sync(void) {
  mark_set(MARK_SYNC);
  uint32_t t = GPT2_CNT;

  while((GPT2_CNT - t) < 2u * CPU) {
  }

  mark_clr(MARK_SYNC);
}

static __itcm void top_up(uint32_t until) {
  if((int32_t)(until - GPT2_CNT) > (int32_t)(4u * CPU)) {
    systimer_wake_at(until);
    __asm volatile ("dsb" ::: "memory");
    __asm volatile ("wfi" ::: "memory");
    GPT2_SR = GPT_SR_OF1;
    NVIC_ICPR(GPT2_IRQ / 32u) = 1u << (GPT2_IRQ % 32u);
  }

  while((int32_t)(until - GPT2_CNT) > 0) {
  }
}

static __itcm uint32_t harness(uint32_t mode, uint32_t h, uint32_t w) {
  struct pm_state_model m;
  uint32_t n = 0;
  uint32_t adv = 0;
  if(mode < PM_STATE_COUNT) {
    pm_get_model((enum pm_state)mode, &m);
    adv = (m.advance < h) ? m.advance : 0u;
  }

  uint32_t start = GPT2_CNT;
  while((GPT2_CNT - start) < w) {
    uint32_t t0 = GPT2_CNT;
    if(mode < PM_STATE_COUNT) {
      struct pm_decision d = {
        .t_decide = t0, .horizon = h, .wake_at = t0 + h - adv,
        .state = (uint8_t)mode, .policy = PM_POLICY_FORCED, .eligible = 0, .rc = 0,
      };
      pm_decision_hook(&d);
      d.rc = (int8_t)lpm_enter((enum pm_state)mode, d.wake_at);
      pm_done_hook(&d);
      GPT2_SR = GPT_SR_OF1;
      NVIC_ICPR(GPT2_IRQ / 32u) = 1u << (GPT2_IRQ % 32u);
      top_up(t0 + h);
    } else if(mode == PM_STATE_COUNT) {
      (void)compute(1000u, n);
    } else {
      while((int32_t)(t0 + h - GPT2_CNT) > 0) {
      }
    }
    n++;
  }
  return n;
}

static void cmd_cycle(CMD_ARGS) {
  const char* what = argv[1];
  uint32_t h_us = arg_uint(argc, argv, 2);
  uint32_t w_ms = arg_uint(argc, argv, 3);
  uint32_t mode;
  if(cr_strcmp(what, "run") == 0) {
    mode = PM_STATE_COUNT;
  } else if(cr_strcmp(what, "spin") == 0) {
    mode = PM_STATE_COUNT + 1u;
  } else {
    mode = parse_u32(what);
    if(mode >= PM_STATE_COUNT || !lpm_state_ok((enum pm_state)mode)) {
      uart_puts("ERR,state\r\n");
      return;
    }
  }

  uint32_t h = (h_us == 0u ? 1000u : h_us) * CPU;
  uint32_t w = w_ms * (SYSTIMER_HZ / 1000u);

  trace_reset();
  trace_enable(1);
  enter_critical_primask();
    pulse_sync();
    uint32_t t_start = GPT2_CNT;
    uint32_t n = harness(mode, h, w);
    uint32_t t_end = GPT2_CNT;
    pulse_sync();
    systimer_wake_at(GPT2_CNT + 4u * CPU);
  exit_critical_primask();

  trace_enable(0);
  uart_printf("Y,%s,%u,%u,%u,%u\r\n", what, (unsigned)h_us, (unsigned)w_ms, (unsigned)n,
              (unsigned)(t_end - t_start));
}

static __itcm void pulses(uint32_t n) {
  for(uint32_t i = 0; i < n; i++) {
    mark_set(MARK_ISR);
    mark_clr(MARK_ISR);
    uint32_t t = GPT2_CNT;

    while((GPT2_CNT - t) < 5u * CPU) {
    }
  }
}

static void cmd_marker(CMD_ARGS) {
  enter_critical_primask();
    uint32_t c0 = DWT_CYCCNT;
    uint32_t a = GPT2_CNT;
    uint32_t b = GPT2_CNT;
    uint32_t c1 = DWT_CYCCNT;
    mark_set(MARK_DONE);
    pulses(200u);
    mark_clr(MARK_DONE);
    int rc = clock_core_idle132();
    mark_set(MARK_DONE);
    pulses(200u);
    mark_clr(MARK_DONE);
    rc |= clock_core_run600();
  exit_critical_primask();

  uart_printf("G,%u,%u,%d\r\n", (unsigned)(c1 - c0), (unsigned)(b - a), rc);
}

static uint32_t worst(uint32_t w, uint32_t c) {
  return (c > w) ? c : w;
}

static void cmd_crit(CMD_ARGS) {
  uint32_t w_give = 0, w_take = 0, w_miss = 0, w_isr = 0, w_conv = 0;
  sem_init(&crit_sem, 0, 1);

  for(uint32_t i = 0; i < 1000u; i++) {
    enter_critical_primask();
      uint32_t c0 = DWT_CYCCNT;
      sem_give(&crit_sem);
      uint32_t c1 = DWT_CYCCNT;
      (void)sem_take(&crit_sem, 0);
      uint32_t c2 = DWT_CYCCNT;
      (void)sem_take(&crit_sem, 0);
      uint32_t c3 = DWT_CYCCNT;
      (void)sem_give_from_isr(&crit_sem);
      uint32_t c4 = DWT_CYCCNT;
      (void)systimer_tick_to_count(get_tick_count() + 5u);
      uint32_t c5 = DWT_CYCCNT;
      (void)sem_take(&crit_sem, 0);
    exit_critical_primask();

    w_give = worst(w_give, c1 - c0);
    w_take = worst(w_take, c2 - c1);
    w_miss = worst(w_miss, c3 - c2);
    w_isr = worst(w_isr, c4 - c3);
    w_conv = worst(w_conv, c5 - c4);
  }
  uart_printf("Z,%u,%u,%u,%u,%u\r\n", (unsigned)w_give, (unsigned)w_take, (unsigned)w_miss,
              (unsigned)w_isr, (unsigned)w_conv);
}

static void cmd_stats(CMD_ARGS) {
  struct run_stats st;
  trace_stats(&st);

  for(uint32_t s = 0; s <= PM_STATE_COUNT; s++) {
    uart_printf("R,%u,%u,%u,%u\r\n", (unsigned)s, (unsigned)st.sleeps[s],
                (unsigned)st.resid_hi[s], (unsigned)st.resid[s]);
  }

  uart_printf("W,%u,%u,%u\r\n", (unsigned)st.other_wakes, (unsigned)st.errors, (unsigned)tasks_ev_lost());
}

static uint32_t split(char* s, char** argv) {
  uint32_t n = 0;

  while(*s && n < MAX_ARGS) {
    while(*s == ' ') {
      s++;
    }
    if(!*s) {
      break;
    }
    argv[n++] = s;
    while(*s && *s != ' ') {
      s++;
    }
    if(*s) {
      *s++ = 0;
    }
  }

  return n;
}

static void cmd_set(CMD_ARGS) {
  tasks_set_mode(argv[1][0]);
  uart_printf("S,%c\r\n", argv[1][0]);
}

static void cmd_policy(CMD_ARGS) {
  for(uint32_t p = 0; p < PM_POLICY_COUNT; p++) {
    if(cr_strcmp(argv[1], policy_names[p]) == 0) {
      run_policy = (uint8_t)p;
      run_forced = (uint8_t)arg_uint(argc, argv, 2);
      uart_printf("P,%s,%u\r\n", policy_names[p], (unsigned)arg_uint(argc, argv, 2));
      return;
    }
  }

  uart_puts("ERR,policy\r\n");
}

static void cmd_budget(CMD_ARGS) {
  pm_set_budget(arg_uint(argc, argv, 1) * CPU);
  uart_printf("B,%u\r\n", (unsigned)arg_uint(argc, argv, 1));
}

static void cmd_evto(CMD_ARGS) {
  tasks_set_ev_timeout(arg_uint(argc, argv, 1));
  uart_printf("O,%u\r\n", (unsigned)arg_uint(argc, argv, 1));
}

static void cmd_snap(CMD_ARGS) {
  trace_snap_arm();
}

static void cmd_regs(CMD_ARGS) {
  trace_snap_print();
}

static void cmd_dump(CMD_ARGS) {
  trace_dump(argv[1]);
}

static void cmd_reset(CMD_ARGS) {
  trace_reset();
  uart_puts("D,reset\r\n");
}

static void dispatch(char* l) {
  char* argv[MAX_ARGS];
  uint32_t argc = split(l, argv);
  if(argc == 0u) {
    return;
  }

  for(uint32_t i = 0; i < ARRAY_LEN(commands); i++) {
    const struct command* c = &commands[i];
    if(cr_strcmp(argv[0], c->name) == 0) {
      uint32_t n = argc - 1u;
      if(n < c->min_args || n > c->max_args) {
        uart_puts("ERR,args\r\n");
      } else {
        c->run(argc, argv);
      }
      return;
    }
  }

  uart_puts("ERR,cmd\r\n");
}

void console_task(void) {
  uint32_t n = 0;
  uart_puts("READY\r\n");

  for(;;) {
    int ch = uart_getc();
    if(ch < 0) {
      task_delay(20);
      continue;
    }
    if(ch == '\r' || ch == '\n') {
      line[n] = 0;
      if(n) {
        dispatch(line);
        uart_puts("OK\r\n");
      }
      n = 0;
    } else if(n + 1u < LINE_MAX) {
      line[n++] = (char)ch;
    }
  }
}
