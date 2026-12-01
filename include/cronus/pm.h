#pragma once

#include <stdint.h>

enum pm_state {
  PM_S0_LIGHT = 0,
  PM_S1_IDLE,
  PM_S2_PLLOFF,
  PM_S3_LOWV,
  PM_STATE_COUNT
};

#define PM_STAY_AWAKE 0xFFu

enum pm_policy {
  PM_POLICY_LIGHT = 0,
  PM_POLICY_ENERGY,
  PM_POLICY_DEADLINE,
  PM_POLICY_FORCED,
  PM_POLICY_COUNT
};

enum pm_point {
  PM_POINT_WFI = 0,
  PM_POINT_WAKE,
  PM_POINT_RESTORED
};

struct pm_state_model {
  uint32_t min_h;
  uint32_t advance;
  uint32_t latency;
  int32_t  a_nj;
  uint32_t p_uw;
  uint8_t  usable;
};

struct pm_decision {
  uint32_t t_decide;
  uint32_t horizon;
  uint32_t wake_at;
  uint8_t  state;
  uint8_t  policy;
  uint8_t  eligible;
  int8_t   rc;
};

void pm_set_model(enum pm_state s, const struct pm_state_model* m);
void pm_get_model(enum pm_state s, struct pm_state_model* m);
void pm_set_policy(enum pm_policy p, uint8_t forced_state);
void pm_set_budget(uint32_t counts);
void pm_idle(void);

void pm_decision_hook(const struct pm_decision* d);
void pm_point_hook(enum pm_point p);
void pm_done_hook(const struct pm_decision* d);
