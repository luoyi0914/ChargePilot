#include "engine.h"

#include <stdio.h>
#include <string.h>

#define HARD_CUTOFF_HYST_DECI 15   /* 1.5 degC recovery hysteresis */
#define TIGHTEN_COOLDOWN_S    6.0
#define RELAX_COOLDOWN_S      20.0

static int clamp_int(int val, int lo, int hi) {
    if (val < lo) return lo;
    if (val > hi) return hi;
    return val;
}

void engine_reset_session(cp_engine_t *eng) {
    if (!eng) return;
    predictor_reset(&eng->predictor);
    eng->hard_cutoff_active = false;
    eng->soc_hold_active = false;
    eng->soc_hold_enter_s = -1.0;
    eng->bypass_guard_active = false;
    eng->thermally_throttled = false;
    eng->thermal_ma = 0;
    eng->last_tighten_s = -1000.0;
    eng->last_relax_s = -1000.0;
    eng->last_src = CHG_SRC_NONE;
}

void engine_init(cp_engine_t *eng) {
    if (!eng) return;
    memset(eng, 0, sizeof(*eng));
    engine_reset_session(eng);
}

bool engine_is_night_time(int local_min, int start_min, int end_min) {
    if (local_min < 0 || local_min >= 1440) return false;
    if (start_min < 0 || start_min >= 1440 || end_min < 0 || end_min >= 1440) return false;
    if (start_min == end_min) return false;
    if (start_min < end_min) {
        return (local_min >= start_min && local_min < end_min);
    }
    /* Cross-midnight window (e.g., 23:00 -> 07:00) */
    return (local_min >= start_min || local_min < end_min);
}

static int compute_active_wall(const cp_config_t *cfg, charge_src_t src, screen_state_t screen) {
    int base_wall = (screen == SCREEN_INTERACTIVE) ? cfg->wall_screen_on_deci : cfg->wall_idle_deci;
    if (src == CHG_SRC_WIRELESS && cfg->wall_wireless_deci > 0) {
        return cfg->wall_wireless_deci;
    }
    return base_wall;
}

static int compute_channel_hw_max(const cp_config_t *cfg, const engine_input_t *in) {
    int max_ma = (in->src == CHG_SRC_WIRELESS) ? cfg->max_ma_wireless : cfg->max_ma_wired;
    int hw_cap = (in->src == CHG_SRC_WIRELESS) ? in->hal_wireless_max_ma : in->hal_wired_max_ma;
    if (hw_cap > 0 && hw_cap < max_ma) {
        max_ma = hw_cap;
    }
    if (max_ma < cfg->min_safe_ma) {
        max_ma = cfg->min_safe_ma;
    }
    return max_ma;
}

static int compute_thermal_ceiling(const cp_config_t *cfg, const engine_input_t *in, int hw_max_ma) {
    int ceil_ma = hw_max_ma;
    if (in->src == CHG_SRC_WIRED && in->screen == SCREEN_INTERACTIVE) {
        if (cfg->max_ma_screen_on < ceil_ma) {
            ceil_ma = cfg->max_ma_screen_on;
        }
    }
    if (ceil_ma < cfg->min_safe_ma) {
        ceil_ma = cfg->min_safe_ma;
    }
    return ceil_ma;
}

static void update_thermal_stepper(cp_engine_t *eng, const cp_config_t *cfg, const engine_input_t *in,
                                   int active_wall, int ceil_ma, const pred_result_t *pred) {
    if (eng->thermal_ma <= 0 || !eng->thermally_throttled) {
        eng->thermal_ma = ceil_ma;
    }
    eng->thermal_ma = clamp_int(eng->thermal_ma, cfg->min_safe_ma, ceil_ma);

    if (pred->signal == PRED_TIGHTEN_UPPER || pred->signal == PRED_TIGHTEN_FORECAST) {
        if ((in->now_s - eng->last_tighten_s) >= TIGHTEN_COOLDOWN_S) {
            bool severe = (in->temp_deci_c >= active_wall + cfg->band_deci + 10) ||
                          (pred->slope_c_per_min >= 1.5);
            int pct = severe ? 25 : 15;
            int min_step = severe ? 800 : 500;
            int drop = (eng->thermal_ma * pct) / 100;
            if (drop < min_step) drop = min_step;
            eng->thermal_ma = clamp_int(eng->thermal_ma - drop, cfg->min_safe_ma, ceil_ma);
            eng->thermally_throttled = true;
            eng->last_tighten_s = in->now_s;
        }
    } else if (pred->signal == PRED_RELAX_CANDIDATE) {
        bool very_cool = (in->temp_deci_c <= active_wall - cfg->band_deci - 30);
        double cooldown = very_cool ? 15.0 : RELAX_COOLDOWN_S;
        if ((in->now_s - eng->last_tighten_s) >= cooldown &&
            (in->now_s - eng->last_relax_s) >= cooldown) {
            int rise;
            if (very_cool) {
                rise = 1000;
            } else {
                rise = (eng->thermal_ma * 8) / 100;
                if (rise < 300) rise = 300;
                if (rise > 500) rise = 500;
            }
            eng->thermal_ma = clamp_int(eng->thermal_ma + rise, cfg->min_safe_ma, ceil_ma);
            if (eng->thermal_ma >= ceil_ma) {
                eng->thermally_throttled = false;
            }
            eng->last_relax_s = in->now_s;
        }
    }
}

engine_decision_t engine_step(cp_engine_t *eng, const cp_config_t *cfg, const engine_input_t *in) {
    engine_decision_t out;
    memset(&out, 0, sizeof(out));
    out.state = ARB_UNPLUGGED;
    out.target_ma = -1;

    if (!eng || !cfg || !in) {
        snprintf(out.reason, sizeof(out.reason), "invalid_args");
        return out;
    }

    if (in->src == CHG_SRC_NONE) {
        engine_reset_session(eng);
        snprintf(out.reason, sizeof(out.reason), "unplugged");
        return out;
    }

    /* Reset predictor & stepper when switching between wired and wireless */
    if (eng->last_src != CHG_SRC_NONE && eng->last_src != in->src) {
        predictor_reset(&eng->predictor);
        eng->thermal_ma = 0;
        eng->last_tighten_s = -1000.0;
        eng->last_relax_s = -1000.0;
    }
    eng->last_src = in->src;

    int active_wall = compute_active_wall(cfg, in->src, in->screen);
    int hw_max_ma = compute_channel_hw_max(cfg, in);
    int thermal_ceil_ma = compute_thermal_ceiling(cfg, in, hw_max_ma);
    out.active_wall_deci_c = active_wall;

    /* Always feed predictor so telemetry stays live across every arbitration state */
    predictor_push(&eng->predictor, in->now_s, in->temp_deci_c);
    out.pred = predictor_evaluate(&eng->predictor, active_wall, cfg->band_deci, cfg->pred_horizon_s);

    /* =====================================================================
     * P0: HARD_CUTOFF (highest priority across all modes)
     * ===================================================================== */
    if (in->temp_deci_c >= cfg->hard_cutoff_deci) {
        eng->hard_cutoff_active = true;
    } else if (eng->hard_cutoff_active &&
               in->temp_deci_c <= (cfg->hard_cutoff_deci - HARD_CUTOFF_HYST_DECI)) {
        eng->hard_cutoff_active = false;
    }

    if (eng->hard_cutoff_active) {
        eng->thermal_ma = cfg->min_safe_ma;
        eng->thermally_throttled = true;
        eng->last_tighten_s = in->now_s;
        out.state = ARB_HARD_CUTOFF;
        out.target_ma = cfg->min_safe_ma;
        out.want_bypass = false;
        out.want_charge_stop = ((in->hal_caps & (HAL_CAP_CHARGE_DISABLE | HAL_CAP_INPUT_SUSPEND)) != 0);
        snprintf(out.reason, sizeof(out.reason), "hard_cutoff_%.1fC_wall_%.1fC",
                 in->temp_deci_c / 10.0, cfg->hard_cutoff_deci / 10.0);
        return out;
    }

    /* =====================================================================
     * P1: SOC_LIMIT (hysteresis or wired true-bypass hold)
     * ===================================================================== */
    if (!cfg->soc_limit_enable) {
        eng->soc_hold_active = false;
        eng->soc_hold_enter_s = -1.0;
    } else {
        if (!eng->soc_hold_active) {
            if (in->soc >= cfg->soc_max) {
                eng->soc_hold_active = true;
                eng->soc_hold_enter_s = in->now_s;
            }
        } else {
            double held_s = in->now_s - eng->soc_hold_enter_s;
            if (in->soc <= cfg->soc_min && held_s >= (double)cfg->soc_min_hold_sec) {
                eng->soc_hold_active = false;
                eng->soc_hold_enter_s = -1.0;
            }
        }
    }

    if (eng->soc_hold_active) {
        bool can_true_bypass = (in->src == CHG_SRC_WIRED) &&
                               (cfg->soc_prefer_bypass != 0) &&
                               ((in->hal_caps & HAL_CAP_TRUE_BYPASS) != 0);
        bool can_stop = ((in->hal_caps & (HAL_CAP_CHARGE_DISABLE | HAL_CAP_INPUT_SUSPEND)) != 0);

        if (can_true_bypass) {
            out.state = ARB_SOC_LIMIT_BYPASS;
            out.want_bypass = true;
            out.want_charge_stop = false;
            out.target_ma = cfg->bypass_pseudo_ma;
            snprintf(out.reason, sizeof(out.reason), "soc_%d_ge_%d_true_bypass", in->soc, cfg->soc_max);
        } else if (can_stop) {
            out.state = ARB_SOC_LIMIT_STOP;
            out.want_bypass = false;
            out.want_charge_stop = true;
            out.target_ma = cfg->min_safe_ma;
            snprintf(out.reason, sizeof(out.reason), "soc_%d_hyst_stop_until_%d", in->soc, cfg->soc_min);
        } else {
            /* Graceful fallback when hardware exposes neither true bypass nor charge disable */
            out.state = ARB_SOC_LIMIT_BYPASS;
            out.want_bypass = ((in->src == CHG_SRC_WIRED) && ((in->hal_caps & HAL_CAP_PSEUDO_BYPASS) != 0));
            out.want_charge_stop = false;
            out.target_ma = cfg->min_safe_ma;
            snprintf(out.reason, sizeof(out.reason), "soc_%d_min_current_fallback", in->soc);
        }
        return out;
    }

    /* =====================================================================
     * P2: BYPASS (wired only: manual toggle or foreground games.list match)
     * ===================================================================== */
    if (!cfg->bypass_low_soc_guard) {
        eng->bypass_guard_active = false;
    } else {
        if (in->soc < cfg->bypass_min_soc) {
            eng->bypass_guard_active = true;
        } else if (eng->bypass_guard_active && in->soc >= cfg->bypass_min_soc + 2) {
            eng->bypass_guard_active = false;
        }
    }

    if (in->src == CHG_SRC_WIRED) {
        bool game_hit = (cfg->bypass_auto_game != 0) && config_is_game_pkg(cfg, in->fg_pkg);
        bool bypass_req = (cfg->bypass_manual != 0) || game_hit;

        if (bypass_req) {
            if (eng->bypass_guard_active) {
                int guard_ma = cfg->bypass_pseudo_ma;
                if (guard_ma < cfg->min_safe_ma) guard_ma = cfg->min_safe_ma;
                if (guard_ma > thermal_ceil_ma) guard_ma = thermal_ceil_ma;
                out.state = ARB_BYPASS_DEFERRED_LOW_SOC;
                out.want_bypass = false;
                out.want_charge_stop = false;
                out.target_ma = guard_ma;
                snprintf(out.reason, sizeof(out.reason), "bypass_deferred_soc_%d_lt_%d",
                         in->soc, cfg->bypass_min_soc);
                return out;
            }

            out.state = ARB_BYPASS_ACTIVE;
            out.want_bypass = true;
            out.want_charge_stop = false;
            out.target_ma = clamp_int(cfg->bypass_pseudo_ma, 200, hw_max_ma);
            if (cfg->bypass_manual) {
                snprintf(out.reason, sizeof(out.reason), "manual_bypass");
            } else {
                snprintf(out.reason, sizeof(out.reason), "game_bypass:%.64s", in->fg_pkg ? in->fg_pkg : "");
            }
            return out;
        }
    }

    /* =====================================================================
     * P4: Base daily mode (thermal vs cc)
     * ===================================================================== */
    update_thermal_stepper(eng, cfg, in, active_wall, thermal_ceil_ma, &out.pred);

    int base_ma = eng->thermal_ma;
    arb_state_t base_state = ARB_THERMAL;
    char base_reason[96];

    if (cfg->charge_mode == MODE_CC) {
        int cc_req = clamp_int(cfg->cc_ma, cfg->min_safe_ma, hw_max_ma);
        if (cfg->cc_bypass_thermal_wall) {
            base_ma = cc_req;
            base_state = ARB_CC;
            snprintf(base_reason, sizeof(base_reason), "cc_direct_skip_wall_%dmA", base_ma);
        } else {
            if (eng->thermal_ma < cc_req) {
                base_ma = eng->thermal_ma;
                base_state = ARB_CC_THERMAL_CLAMP;
                snprintf(base_reason, sizeof(base_reason), "cc_%dmA_clamped_by_thermal_%dmA",
                         cc_req, base_ma);
            } else {
                base_ma = cc_req;
                base_state = ARB_CC;
                snprintf(base_reason, sizeof(base_reason), "cc_target_%dmA", base_ma);
            }
        }
    } else {
        base_ma = eng->thermal_ma;
        base_state = ARB_THERMAL;
        snprintf(base_reason, sizeof(base_reason), "thermal_%s_%dmA",
                 pred_signal_name(out.pred.signal), base_ma);
    }

    /* =====================================================================
     * P3: NIGHT_CAP (cross-midnight schedule caps daily mode)
     * ===================================================================== */
    if (cfg->night_enable &&
        engine_is_night_time(in->local_min_of_day, cfg->night_start_min, cfg->night_end_min)) {
        int night_cap = clamp_int(cfg->night_max_ma, 500, hw_max_ma);
        if (base_ma > night_cap) {
            out.state = ARB_NIGHT_CAP;
            out.target_ma = night_cap;
            out.want_bypass = false;
            out.want_charge_stop = false;
            snprintf(out.reason, sizeof(out.reason), "night_cap_%dmA_over_%s",
                     night_cap, arb_state_name(base_state));
            return out;
        }
    }

    out.state = base_state;
    out.target_ma = base_ma;
    out.want_bypass = false;
    out.want_charge_stop = false;
    snprintf(out.reason, sizeof(out.reason), "%s", base_reason);
    return out;
}
