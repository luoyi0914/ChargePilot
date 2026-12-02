#ifndef CP_ENGINE_H
#define CP_ENGINE_H

#include "common.h"
#include "config.h"
#include "predictor.h"

typedef struct {
    double now_s;
    int local_min_of_day; /* 0..1439 */
    charge_src_t src;
    int temp_deci_c;
    int soc;
    int current_ma;
    screen_state_t screen;
    const char *fg_pkg;
    uint32_t hal_caps;
    int hal_wired_max_ma;
    int hal_wireless_max_ma;
} engine_input_t;

typedef struct {
    arb_state_t state;
    int target_ma;          /* -1 when unplugged / no current setpoint */
    bool want_bypass;       /* request bypass mode (wired) */
    bool want_charge_stop;  /* request charge pause/disable */
    int active_wall_deci_c; /* active thermal wall (0.1 degC) */
    pred_result_t pred;
    char reason[96];
} engine_decision_t;

typedef struct {
    cp_predictor_t predictor;
    bool hard_cutoff_active;
    bool soc_hold_active;
    double soc_hold_enter_s;
    bool bypass_guard_active;
    bool thermally_throttled;
    int thermal_ma;
    double last_tighten_s;
    double last_relax_s;
    charge_src_t last_src;
} cp_engine_t;

void engine_init(cp_engine_t *eng);
void engine_reset_session(cp_engine_t *eng);
bool engine_is_night_time(int local_min, int start_min, int end_min);
engine_decision_t engine_step(cp_engine_t *eng, const cp_config_t *cfg, const engine_input_t *in);

#endif /* CP_ENGINE_H */
