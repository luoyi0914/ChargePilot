#include "common.h"
#include "config.h"
#include "engine.h"
#include "hal.h"
#include "scene.h"
#include "telemetry.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef CP_STATIC_GLIBC
/* Minimal stubs for pure-C static linking without C++ unwind tables */
void _Unwind_Resume(void *exc) {
    (void)exc;
    abort();
}
uintptr_t _Unwind_GetCFA(void *ctx) {
    (void)ctx;
    return 0;
}
int _Unwind_ForcedUnwind(void *exc, void *stop, void *stop_arg) {
    (void)exc;
    (void)stop;
    (void)stop_arg;
    abort();
}
int __gcc_personality_v0(void) {
    abort();
}
__attribute__((weak)) int __system_property_get(const char *name, char *value) {
    (void)name;
    if (value) value[0] = '\0';
    return 0;
}
#endif

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static bool file_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0);
}

static int acquire_pid_lock(const char *pid_path) {
    int fd = open(pid_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return -1;

    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;

    if (fcntl(fd, F_SETLK, &fl) != 0) {
        close(fd);
        return -1;
    }

    if (ftruncate(fd, 0) == 0) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "%d\n", (int)getpid());
        if (n > 0) {
            ssize_t ignored = write(fd, buf, (size_t)n);
            (void)ignored;
        }
    }
    return fd;
}

static void sleep_interruptible(int sec) {
    if (sec <= 0 || g_stop) return;
    struct timespec req = {(time_t)sec, 0};
    struct timespec rem = {0, 0};
    while (!g_stop) {
        if (nanosleep(&req, &rem) == 0) break;
        if (errno == EINTR) {
            if (g_stop) break;
            req = rem;
            continue;
        }
        break;
    }
}

static void usage(const char *prog) {
    fprintf(stderr,
            "ChargePilot daemon v%s\n"
            "Usage: %s [--moddir DIR] [--sysfs-root DIR] [--once] [--probe-only] [--version]\n",
            CP_VERSION, prog);
}

int main(int argc, char **argv) {
    const char *moddir = "/data/adb/modules/charge_pilot";
    const char *sysfs_override = NULL;
    bool run_once = false;
    bool probe_only = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--moddir") == 0 && i + 1 < argc) {
            moddir = argv[++i];
        } else if (strcmp(argv[i], "--sysfs-root") == 0 && i + 1 < argc) {
            sysfs_override = argv[++i];
        } else if (strcmp(argv[i], "--once") == 0) {
            run_once = true;
        } else if (strcmp(argv[i], "--probe-only") == 0) {
            probe_only = true;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("ChargePilot %s\n", CP_VERSION);
            return 0;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
    }

    cp_config_t cfg;
    config_init_defaults(&cfg);

    char conf_path[CP_MAX_PATH];
    char games_path[CP_MAX_PATH];
    char disable_path[CP_MAX_PATH];
    char remove_path[CP_MAX_PATH];
    char pid_path[CP_MAX_PATH];
    char reprobe_path[CP_MAX_PATH];

    snprintf(conf_path, sizeof(conf_path), "%s/config.conf", moddir);
    snprintf(games_path, sizeof(games_path), "%s/games.list", moddir);
    snprintf(disable_path, sizeof(disable_path), "%s/disable", moddir);
    snprintf(remove_path, sizeof(remove_path), "%s/remove", moddir);
    snprintf(pid_path, sizeof(pid_path), "%s/runtime/charged.pid", moddir);
    snprintf(reprobe_path, sizeof(reprobe_path), "%s/runtime/reprobe.trigger", moddir);

    config_load_file(&cfg, conf_path);
    config_load_games(&cfg, games_path);

    cp_hal_t hal;
    hal_init(&hal, moddir, sysfs_override);
    hal_probe(&hal, &cfg);

    if (probe_only) {
        sensor_snapshot_t sens;
        hal_read_sensors(&hal, &sens);
        telemetry_print_probe_json(&hal, &sens);
        return 0;
    }

    cp_telemetry_t tel;
    telemetry_init(&tel, moddir);

    int lock_fd = acquire_pid_lock(pid_path);
    if (lock_fd < 0) {
        telemetry_log(&tel, "WARN", "another charged instance holds %s, exiting", pid_path);
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    cp_scene_t scene;
    scene_init(&scene, hal.sysfs_root);

    cp_engine_t engine;
    engine_init(&engine);

    bool auto_dry_run = !hal_has_writable_control(&hal);
    telemetry_log(&tel, "INFO",
                  "ChargePilot v%s started (device=%s backend=%s caps=0x%x dry_run=%d auto_dry_run=%d)",
                  CP_VERSION, hal.device, hal.backend_name, hal.caps, cfg.dry_run, auto_dry_run ? 1 : 0);

    if (auto_dry_run) {
        telemetry_log(&tel, "WARN",
                      "no writable charging control node detected; degraded to Dry-Run observation mode");
    }

    sensor_snapshot_t last_sens;
    engine_decision_t last_dec;
    memset(&last_sens, 0, sizeof(last_sens));
    memset(&last_dec, 0, sizeof(last_dec));
    snprintf(last_sens.status, sizeof(last_sens.status), "Unknown");
    snprintf(last_sens.protocol, sizeof(last_sens.protocol), "None");
    arb_state_t prev_state = ARB_UNPLUGGED;
    int prev_target_ma = -1;
    bool prev_effective_dry_run = (cfg.dry_run != 0) || auto_dry_run;

    while (!g_stop) {
        if (file_exists(disable_path) || file_exists(remove_path)) {
            telemetry_log(&tel, "INFO", "module disable/remove marker detected; shutting down");
            break;
        }

        /* Hot-reload config.conf and games.list by mtime/inode */
        bool hal_changed = false;
        int reloaded = config_reload_if_changed(&cfg, conf_path, games_path, &hal_changed);
        if (reloaded) {
            telemetry_log(&tel, "INFO", "reloaded config (flags=%d mode=%s dry_run=%d)",
                          reloaded, charge_mode_name(cfg.charge_mode), cfg.dry_run);
        }

        /* Handle explicit WebUI re-probe trigger or HAL override changes */
        bool want_reprobe = hal_changed || file_exists(reprobe_path);
        if (want_reprobe) {
            if (file_exists(reprobe_path)) unlink(reprobe_path);
            hal_restore_defaults(&hal, false);
            hal_probe(&hal, &cfg);
            auto_dry_run = !hal_has_writable_control(&hal);
            telemetry_log(&tel, "INFO", "HAL re-probed (backend=%s caps=0x%x auto_dry_run=%d)",
                          hal.backend_name, hal.caps, auto_dry_run ? 1 : 0);
        }

        /* If transitioning from active control into Dry-Run, restore OEM defaults immediately */
        bool effective_dry_run = (cfg.dry_run != 0) || auto_dry_run;
        if (effective_dry_run && !prev_effective_dry_run) {
            hal_restore_defaults(&hal, false);
            telemetry_log(&tel, "INFO", "entered Dry-Run mode; restored OEM defaults");
        }
        prev_effective_dry_run = effective_dry_run;

        double now_s = scene_monotonic_sec();
        sensor_snapshot_t sens;
        if (hal_read_sensors(&hal, &sens) != 0 || !sens.valid) {
            engine_reset_session(&engine);
            telemetry_log(&tel, "WARN", "sensor read failed; waiting");
            if (run_once) break;
            sleep_interruptible(cfg.poll_sec);
            continue;
        }

        screen_state_t scr = SCREEN_UNKNOWN;
        const char *fg_pkg = "";
        if (sens.src != CHG_SRC_NONE) {
            scr = scene_get_screen(&scene, now_s);
            bool need_fg = (sens.src == CHG_SRC_WIRED) &&
                           (scr != SCREEN_IDLE) &&
                           (cfg.bypass_auto_game != 0) &&
                           (cfg.games_count > 0);
            fg_pkg = scene_get_fg_pkg(&scene, now_s, need_fg);
        }

        engine_input_t in;
        memset(&in, 0, sizeof(in));
        in.now_s = now_s;
        in.local_min_of_day = scene_get_local_min_of_day(&scene);
        in.src = sens.src;
        in.temp_deci_c = sens.temp_deci_c;
        in.soc = sens.soc;
        in.current_ma = sens.charge_ma;
        in.screen = scr;
        in.fg_pkg = fg_pkg;
        in.hal_caps = hal.caps;
        in.hal_wired_max_ma = hal.wired_hw_max_ma;
        in.hal_wireless_max_ma = hal.wireless_hw_max_ma;

        engine_decision_t dec = engine_step(&engine, &cfg, &in);
        hal_apply_decision(&hal, &cfg, &sens, &dec, now_s, effective_dry_run);

        if (dec.state != prev_state || dec.target_ma != prev_target_ma) {
            telemetry_log(&tel, "INFO",
                          "state=%s target=%dmA temp=%.1fC pred=%.2fC soc=%d%% src=%s dry=%d reason=%s",
                          arb_state_name(dec.state), dec.target_ma,
                          sens.temp_deci_c / 10.0, dec.pred.pred_temp_c,
                          sens.soc, charge_src_name(sens.src),
                          effective_dry_run ? 1 : 0, dec.reason);
            prev_state = dec.state;
            prev_target_ma = dec.target_ma;
        }

        telemetry_write_status(&tel, true, auto_dry_run, &cfg, &hal, &sens, &dec, scr, fg_pkg);
        if (sens.src != CHG_SRC_NONE || run_once) {
            telemetry_append_history(&tel, &sens, &dec);
        }

        last_sens = sens;
        last_dec = dec;

        if (run_once) break;
        int wait_s = (sens.src == CHG_SRC_NONE) ? cfg.unplug_poll_sec : cfg.poll_sec;
        sleep_interruptible(wait_s);
    }

    /* Always restore OEM defaults on clean shutdown if hardware was ever modified */
    hal_restore_defaults(&hal, false);
    snprintf(last_dec.reason, sizeof(last_dec.reason), "daemon_stopped_restored");
    telemetry_write_status(&tel, false, auto_dry_run, &cfg, &hal, &last_sens, &last_dec, SCREEN_UNKNOWN, "");
    telemetry_log(&tel, "INFO", "ChargePilot stopped and OEM defaults restored");

    close(lock_fd);
    unlink(pid_path);
    return 0;
}
