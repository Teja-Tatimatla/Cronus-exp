#pragma once

/*
void lpm_init(void);         // once at boot: assert GINT, park it GPC-masked
void lpm_wait_config(void);  // immediately before wfi: ERR050143-bracketed WAIT
void lpm_run_config(void);   // immediately after wfi: back to RUN
*/

#include <stdint.h>
#include <cronus/pm.h>

void lpm_init(void);
int lpm_state_ok(enum pm_state s);
int lpm_enter(enum pm_state s, uint32_t wake_at);
