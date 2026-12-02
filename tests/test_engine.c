#include "../src/config.h"
#include "../src/engine.h"
#include "../src/exec_util.h"
#include "../src/hal.h"
#include "../src/scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_str(const char *path, const char *s) {
    FILE *fp = fopen(path, "w");
    assert(fp != NULL);
    fputs(s, fp);
    fclose(fp);
}

static void read_str(const char *path, char *buf, size_t sz) {
    FILE *fp = fopen(path, "r");
    assert(fp != NULL);
    assert(fgets(buf, (int)sz, fp) != NULL);
    fclose(fp);
    size_t l = strlen(buf);
    while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = '\0';
}

static void mkdir_p(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void test_night_cross_midnight(void) {
    /* 23:00 (1380) -> 07:00 (420) */
    assert(engine_is_night_time(23 * 60, 23 * 60, 7 * 60) == true);
    assert(engine_is_night_time(23 * 60 + 59, 23 * 60, 7 * 60) == true);
    assert(engine_is_night_time(0, 23 * 60, 7 * 60) == true);
    assert(engine_is_night_time(6 * 60 + 59, 23 * 60, 7 * 60) == true);
    assert(engine_is_night_time(7 * 60, 23 * 60, 7 * 60) == false);
    assert(engine_is_night_time(14 * 60, 23 * 60, 7 * 60) == false);

    /* Same-day 01:00 -> 05:00 */
    assert(engine_is_night_time(3 * 60, 1 * 60, 5 * 60) == true);
    assert(engine_is_night_time(6 * 60, 1 * 60, 5 * 60) == false);
    printf("PASS: night cross-midnight schedule\n");
}

static void test_arbitration_priorities(void) {
    cp_config_t cfg;
    config_init_defaults(&cfg);
    snprintf(cfg.games[0], CP_MAX_PKG_LEN, "com.miHoYo.Yuanshen");
    cfg.games_count = 1;
    cfg.soc_limit_enable = 1;
    cfg.soc_max = 80;
    cfg.soc_min = 70;
    cfg.soc_min_hold_sec = 60;
    cfg.night_enable = 1;
    cfg.night_start_min = 23 * 60;
    cfg.night_end_min = 7 * 60;
    cfg.night_max_ma = 2000;

    cp_engine_t eng;
    engine_init(&eng);

    engine_input_t in;
    memset(&in, 0, sizeof(in));
    in.now_s = 100.0;
    in.local_min_of_day = 14 * 60; /* daytime */
    in.src = CHG_SRC_WIRED;
    in.temp_deci_c = 350;
    in.soc = 50;
    in.screen = SCREEN_IDLE;
    in.fg_pkg = "";
    in.hal_caps = HAL_CAP_WIRED_CURR | HAL_CAP_TRUE_BYPASS | HAL_CAP_CHARGE_DISABLE;
    in.hal_wired_max_ma = 15600;

    /* 1. Normal thermal idle */
    engine_decision_t d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_THERMAL);
    assert(d.active_wall_deci_c == 430);
    assert(d.target_ma == 12000);

    /* 2. Screen-on changes wall to 40.0C and ceiling to 6000mA */
    in.now_s = 105.0;
    in.screen = SCREEN_INTERACTIVE;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_THERMAL);
    assert(d.active_wall_deci_c == 400);
    assert(d.target_ma == 6000);

    /* 3. Night cap takes precedence over thermal */
    in.now_s = 110.0;
    in.local_min_of_day = 23 * 60 + 30;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_NIGHT_CAP);
    assert(d.target_ma == 2000);

    /* 4. Game bypass takes precedence over night cap */
    in.now_s = 115.0;
    in.fg_pkg = "com.miHoYo.Yuanshen";
    in.soc = 50;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_BYPASS_ACTIVE);
    assert(d.want_bypass == true);

    /* 5. BYPASS_LOW_SOC_GUARD=1 defers bypass below 20%, with 2% hysteresis at 20% -> clears at 22% */
    in.now_s = 120.0;
    in.soc = 15;
    cfg.bypass_low_soc_guard = 1;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_BYPASS_DEFERRED_LOW_SOC);
    assert(d.want_bypass == false);

    in.now_s = 122.0;
    in.soc = 20; /* still deferred by +2% hysteresis */
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_BYPASS_DEFERRED_LOW_SOC);

    in.now_s = 123.0;
    in.soc = 22; /* hysteresis cleared */
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_BYPASS_ACTIVE);

    /* 6. BYPASS_LOW_SOC_GUARD=0 forces bypass even at 15% */
    in.now_s = 125.0;
    in.soc = 15;
    cfg.bypass_low_soc_guard = 0;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_BYPASS_ACTIVE);
    assert(d.want_bypass == true);

    /* 7. SOC_LIMIT takes precedence over BYPASS; true bypass on wired */
    in.now_s = 130.0;
    in.soc = 82;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_SOC_LIMIT_BYPASS);
    assert(d.want_bypass == true);
    assert(d.want_charge_stop == false);

    /* 8. SOC_LIMIT hysteresis holds even when soc drops to 75, and before min_hold_sec */
    in.now_s = 150.0; /* held 20s < 60s */
    in.soc = 68;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_SOC_LIMIT_BYPASS);

    /* 9. SOC_LIMIT fallback to charge_stop when hardware lacks TRUE_BYPASS */
    in.now_s = 160.0;
    in.hal_caps = HAL_CAP_WIRED_CURR | HAL_CAP_PSEUDO_BYPASS | HAL_CAP_CHARGE_DISABLE;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_SOC_LIMIT_STOP);
    assert(d.want_charge_stop == true);
    assert(d.want_bypass == false);

    /* 10. HARD_CUTOFF preempts SOC_LIMIT & BYPASS */
    in.now_s = 170.0;
    in.temp_deci_c = 472;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_HARD_CUTOFF);
    assert(d.target_ma == cfg.min_safe_ma);
    assert(d.want_bypass == false);

    /* 11. HARD_CUTOFF hysteresis stays active at 46.0C (> 47.0 - 1.5 = 45.5C) */
    in.now_s = 175.0;
    in.temp_deci_c = 460;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_HARD_CUTOFF);

    /* 12. HARD_CUTOFF clears at 45.5C, SOC_LIMIT clears once held >= 60s and soc <= 70 */
    in.now_s = 200.0; /* held 70s >= 60s */
    in.temp_deci_c = 455;
    in.soc = 68;
    in.fg_pkg = "";
    in.local_min_of_day = 14 * 60;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_THERMAL);

    printf("PASS: layered arbitration priorities & toggles\n");
}

static void test_cc_and_thermal_wall_toggle(void) {
    cp_config_t cfg;
    config_init_defaults(&cfg);
    cfg.charge_mode = MODE_CC;
    cfg.cc_ma = 8000;
    cfg.wall_idle_deci = 430;
    cfg.band_deci = 10;
    cfg.hard_cutoff_deci = 470;
    cfg.cc_bypass_thermal_wall = 0;

    cp_engine_t eng;
    engine_init(&eng);

    engine_input_t in;
    memset(&in, 0, sizeof(in));
    in.src = CHG_SRC_WIRED;
    in.soc = 50;
    in.screen = SCREEN_IDLE;
    in.hal_caps = HAL_CAP_WIRED_CURR;
    in.hal_wired_max_ma = 15600;
    in.local_min_of_day = 12 * 60;

    /* Warm up above wall (44.5C) across several steps to drive thermal_ma down */
    for (int i = 0; i < 6; i++) {
        in.now_s = i * 8.0;
        in.temp_deci_c = 445;
        engine_step(&eng, &cfg, &in);
    }
    in.now_s = 60.0;
    in.temp_deci_c = 445;
    engine_decision_t d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_CC_THERMAL_CLAMP);
    assert(d.target_ma < 8000);

    /* Flip CC_BYPASS_THERMAL_WALL=1 -> skips daily wall, outputs full 8000mA */
    cfg.cc_bypass_thermal_wall = 1;
    in.now_s = 65.0;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_CC);
    assert(d.target_ma == 8000);

    /* Still guarded by HARD_CUTOFF at 47.0C */
    in.now_s = 70.0;
    in.temp_deci_c = 470;
    d = engine_step(&eng, &cfg, &in);
    assert(d.state == ARB_HARD_CUTOFF);

    printf("PASS: CC mode & CC_BYPASS_THERMAL_WALL toggle\n");
}

static void test_config_hot_reload_and_hal_boundaries(void) {
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char tmpdir[CP_MAX_PATH];
    snprintf(tmpdir, sizeof(tmpdir), "%s/cp_ut_XXXXXX", base_tmp);
    assert(mkdtemp(tmpdir) != NULL);

    char conf_p[512], games_p[512], sys_p[512], mod_p[512];
    snprintf(conf_p, sizeof(conf_p), "%s/config.conf", tmpdir);
    snprintf(games_p, sizeof(games_p), "%s/games.list", tmpdir);
    snprintf(sys_p, sizeof(sys_p), "%s/mock_sysfs", tmpdir);
    snprintf(mod_p, sizeof(mod_p), "%s/mock_mod", tmpdir);

    write_str(conf_p, "CHARGE_MODE=thermal # inline comment\nWALL_IDLE=420 # 42.0C\nBAND=3\n");
    write_str(games_p, "com.example.game1\n");

    cp_config_t cfg;
    config_init_defaults(&cfg);
    assert(config_load_file(&cfg, conf_p) == 0);
    assert(config_load_games(&cfg, games_p) == 0);
    assert(cfg.wall_idle_deci == 420);
    assert(cfg.band_deci == 3);
    assert(config_is_game_pkg(&cfg, "com.example.game1"));

    /* Sleep 10ms and modify conf to verify mtime hot reload */
    usleep(15000);
    write_str(conf_p, "CHARGE_MODE=cc\nCC_MA=5500\nHAL_OVERRIDE_ENABLE=1\nHAL_WIRED_NODE=/sys/class/power_supply/battery/constant_charge_current\nHAL_WIRED_UNIT=uA\n");
    bool hal_changed = false;
    int flags = config_reload_if_changed(&cfg, conf_p, games_p, &hal_changed);
    assert((flags & 1) != 0);
    assert(hal_changed == true);
    assert(cfg.charge_mode == MODE_CC);
    assert(cfg.cc_ma == 5500);

    /* Mock generic sysfs with ONLY input_suspend -> verify strictly NOT marked as bypass */
    char p[512];
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery", sys_p);
    mkdir_p(p);
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/usb", sys_p);
    mkdir_p(p);
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/wireless", sys_p);
    mkdir_p(p);

    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/temp", sys_p); write_str(p, "350");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/capacity", sys_p); write_str(p, "55");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/voltage_now", sys_p); write_str(p, "4100000");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/current_now", sys_p); write_str(p, "-5000000");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/status", sys_p); write_str(p, "Charging");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/usb/online", sys_p); write_str(p, "1");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/wireless/online", sys_p); write_str(p, "0");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/input_suspend", sys_p); write_str(p, "0");
    /* Make constant_charge_current 0444 read-only to verify mode-bit check rejects it even under root */
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/constant_charge_current", sys_p);
    write_str(p, "0");
    chmod(p, 0444);
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/constant_charge_current_max", sys_p);
    write_str(p, "9000000");
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/wireless/current_max", sys_p); write_str(p, "3000000");

    /* Disable override to test auto:generic_psy */
    cfg.hal_override_enable = 0;
    cp_hal_t hal;
    hal_init(&hal, mod_p, sys_p);
    hal_probe(&hal, &cfg);
    assert(strcmp(hal.backend_name, "auto:generic_psy") == 0);
    assert((hal.caps & HAL_CAP_WIRED_CURR) != 0);
    assert(strstr(hal.wired_node, "constant_charge_current_max") != NULL);
    assert((hal.caps & HAL_CAP_WIRELESS_CURR) != 0);
    assert((hal.caps & HAL_CAP_INPUT_SUSPEND) != 0);
    assert((hal.caps & HAL_CAP_TRUE_BYPASS) == 0);
    assert((hal.caps & HAL_CAP_PSEUDO_BYPASS) == 0);

    /* Sensor sign normalization: negative charging current -> positive charge_ma */
    sensor_snapshot_t sens;
    assert(hal_read_sensors(&hal, &sens) == 0);
    assert(sens.charge_ma == 5000);
    assert(sens.voltage_mv == 4100);
    assert(sens.power_mw == 20500);

    /* Apply decision, simulate OEM overwrite drift -> verify auto re-assert, then restore defaults */
    engine_decision_t dec;
    memset(&dec, 0, sizeof(dec));
    dec.state = ARB_THERMAL;
    dec.target_ma = 4000;
    assert(hal_apply_decision(&hal, &cfg, &sens, &dec, 100.0, false) == 0);

    char rb[64];
    snprintf(p, sizeof(p), "%s/sys/class/power_supply/battery/constant_charge_current_max", sys_p);
    read_str(p, rb, sizeof(rb));
    assert(strcmp(rb, "4000000") == 0);

    /* Simulate OEM thermal daemon overwriting node to 2500000 behind our back */
    write_str(p, "2500000");
    assert(hal_read_sensors(&hal, &sens) == 0);
    assert(sens.wired_readback == 2500000);
    assert(hal_apply_decision(&hal, &cfg, &sens, &dec, 103.0, false) == 0);
    read_str(p, rb, sizeof(rb));
    assert(strcmp(rb, "4000000") == 0);

    hal_restore_defaults(&hal, false);
    read_str(p, rb, sizeof(rb));
    assert(strcmp(rb, "9000000") == 0);

    /* Cleanup temp dir */
    char rm_cmd[600];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", tmpdir);
    assert(system(rm_cmd) == 0);

    printf("PASS: config hot-reload, HAL auto-probe, input_suspend isolation & restore\n");
}

static void test_scene_focus_parser_and_exec_timeout(void) {
    char pkg[CP_MAX_PKG_LEN];

    /* Regression: system windows containing '}' or ')' without '/' must NOT infinite-loop! */
    scene_extract_pkg_from_focus_line("  mCurrentFocus=Window{a1b2c3d u0 NotificationShade}", pkg, sizeof(pkg));
    assert(pkg[0] == '\0');
    scene_extract_pkg_from_focus_line("  mCurrentFocus=Window{deadbeef u0 StatusBar}", pkg, sizeof(pkg));
    assert(pkg[0] == '\0');
    scene_extract_pkg_from_focus_line("  mCurrentFocus=Window{1234 u0 PopupWindow:abcd)}", pkg, sizeof(pkg));
    assert(pkg[0] == '\0');
    scene_extract_pkg_from_focus_line("  mCurrentFocus=null", pkg, sizeof(pkg));
    assert(pkg[0] == '\0');
    scene_extract_pkg_from_focus_line("}}})))(((,,,===", pkg, sizeof(pkg));
    assert(pkg[0] == '\0');

    /* Valid foreground apps and ActivityRecord formats */
    scene_extract_pkg_from_focus_line(
        "  mCurrentFocus=Window{7f3a1b u0 com.miHoYo.Yuanshen/com.miHoYo.GetMobileInfo.MainActivity}",
        pkg, sizeof(pkg));
    assert(strcmp(pkg, "com.miHoYo.Yuanshen") == 0);

    scene_extract_pkg_from_focus_line(
        "  mFocusedApp=ActivityRecord{99aa11 u0 com.tencent.tmgp.sgame/.SGameActivity t42}",
        pkg, sizeof(pkg));
    assert(strcmp(pkg, "com.tencent.tmgp.sgame") == 0);

    /* Verify exec timeout kills a stalled child promptly instead of blocking forever */
    double t0 = scene_monotonic_sec();
    char out[64];
    const char *hang_argv[] = {"sleep", "10", NULL};
    int rc = cp_exec_capture_timeout(hang_argv, out, sizeof(out), 250);
    double elapsed = scene_monotonic_sec() - t0;
    assert(rc == -1);
    assert(elapsed < 1.5);

    printf("PASS: scene focus parser (no '}' spin) & exec timeout enforcement (%.2fs)\n", elapsed);
}

int main(void) {
    test_night_cross_midnight();
    test_arbitration_priorities();
    test_cc_and_thermal_wall_toggle();
    test_config_hot_reload_and_hal_boundaries();
    test_scene_focus_parser_and_exec_timeout();
    return 0;
}
