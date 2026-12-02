#include <stddef.h>
#include <stdint.h>

#include <cronus/config.h>
#include <cronus/critical.h>
#include <cronus/pm.h>
#include <cm7.h>
#include <kernel.h>
#include <lpm.h>
#include <systimer.h>

#define COUNTS_PER_MS (SYSTIMER_HZ / 1000u)

static struct pm_state_model models[PM_STATE_COUNT] = {
  [PM_S0_LIGHT] = { .usable = 1u },
};
static volatile uint8_t policy = PM_POLICY_LIGHT;
static volatile uint8_t forced = PM_S0_LIGHT;
static volatile uint32_t budget = 0xFFFFFFFFu;

__attribute__((weak)) __itcm void pm_decision_hook(const struct pm_decision* d) {
  (void)d;
}

__attribute__((weak)) __itcm void pm_point_hook(enum pm_point p) {
  (void)p;
}

__attribute__((weak)) __itcm void pm_done_hook(const struct pm_decision* d) {
  (void)d;
}

void pm_set_model(enum pm_state s, const struct pm_state_model* m) {
  if((uint32_t)s >= PM_STATE_COUNT || m == NULL) {
    return;
  }
  enter_critical_primask();
    models[s] = *m;
  exit_critical_primask();
}

__itcm void pm_get_model(enum pm_state s, struct pm_state_model* m) {
  if((uint32_t)s >= PM_STATE_COUNT || m == NULL) {
    return;
  }
  enter_critical_primask();
    *m = models[s];
  exit_critical_primask();
}

void pm_set_policy(enum pm_policy p, uint8_t forced_state) {
  if((uint32_t)p >= PM_POLICY_COUNT || forced_state >= PM_STATE_COUNT) {
    return;
  }
  enter_critical_primask();
    policy = (uint8_t)p;
    forced = forced_state;
  exit_critical_primask();
}

void pm_set_budget(uint32_t counts) {
  budget = counts;
}

static __itcm uint8_t select_state(uint32_t h, uint8_t* eligible) {
  uint8_t best = PM_STAY_AWAKE;
  int64_t best_e = 0;
  uint8_t elig = 0;

  for(uint32_t s = 0; s < PM_STATE_COUNT; s++) {
    const struct pm_state_model* m = &models[s];
    if(!m->usable || !lpm_state_ok((enum pm_state)s) || h < m->min_h || h <= m->advance) {
      continue;
    }
    if(policy == PM_POLICY_DEADLINE && m->latency > budget) {
      continue;
    }
    elig |= (uint8_t)(1u << s);
  }
  *eligible = elig;

  if(policy == PM_POLICY_LIGHT || policy == PM_POLICY_FORCED) {
    uint8_t want = (policy == PM_POLICY_FORCED) ? forced : (uint8_t)PM_S0_LIGHT;
    if(elig & (1u << want)) {
      return want;
    }
    return (elig & (1u << PM_S0_LIGHT)) ? (uint8_t)PM_S0_LIGHT : (uint8_t)PM_STAY_AWAKE;
  }

  for(uint32_t s = 0; s < PM_STATE_COUNT; s++) {
    if(!(elig & (1u << s))) {
      continue;
    }
    int64_t e = (int64_t)models[s].a_nj * COUNTS_PER_MS + (int64_t)models[s].p_uw * (int64_t)h;
    if(best == PM_STAY_AWAKE || e < best_e) {
      best = (uint8_t)s;
      best_e = e;
    }
  }
  return best;
}

static __itcm void stay_awake(uint32_t until) {
  while((SCB_ICSR & ICSR_VECTPENDING) == 0u && (int32_t)(until - systimer_now()) > 0) {
  }
}

__itcm void pm_idle(void) {
  struct pm_decision d;
  uint32_t ticks = get_next_wake();
  if(ticks == 0u) {
    return;
  }
  if(ticks > CONFIG_PM_MAX_SLEEP_TICKS) {
    ticks = CONFIG_PM_MAX_SLEEP_TICKS;
  }

  d.t_decide = systimer_now();
  uint32_t release = systimer_tick_at(ticks);
  int32_t h = (int32_t)(release - d.t_decide);
  if(h <= 0) {
    return;
  }

  d.horizon = (uint32_t)h;
  d.policy = policy;
  d.state = select_state(d.horizon, &d.eligible);
  d.wake_at = release;
  d.rc = 0;
  if(d.state != PM_STAY_AWAKE && models[d.state].advance < d.horizon) {
    d.wake_at = release - models[d.state].advance;
  }

  pm_decision_hook(&d);
  if(d.state == PM_STAY_AWAKE) {
    systimer_wake_at(release);
    stay_awake(release);
  } else {
    d.rc = (int8_t)lpm_enter((enum pm_state)d.state, d.wake_at);
  }
  pm_done_hook(&d);
}
