# Changelog

All notable changes to **ChargePilot** (by `luoyi0914 & Gemini`) are documented in this file.

## [v1.0.1] - 2026-12-03

### Fixed
- **P0 根治守护进程 100% CPU 死循环与卡死 (`src/scene.c`)**：修复 `scene_extract_pkg_from_focus_line()` 在遇到不含 `/` 但含 `}` / `)` 的系统窗口（如 `NotificationShade`、`StatusBar`、`PopupWindow`、锁屏界面）时指针不前进导致单核满载过热与 `status.json` 停滞的问题。
- **子进程执行防挂死 (`src/exec_util.c`)**：为所有 `fork+exec` 外部命令调用增加 `poll()` 非阻塞读取与 2.5 秒硬超时，超时自动 `SIGTERM -> SIGKILL` 回收，命中目标行后立即终止子进程并开启 `FD_CLOEXEC`。
- **WebUI 空白趋势图提示修复 (`module/webroot/app.js`)**：尚未产生 `history.csv` 时仍调用 `renderChart([])`，正确展示占位提示文字而非空白框。

### Improved
- **大幅降低系统开销与唤醒次数**：
  - 前台检测从全量 `dumpsys window` 切换为轻量 `dumpsys window displays`（间隔 `8s`），且在 `mCurrentFocus` 为系统遮罩时自动回退检查 `mFocusedApp`。
  - 背光读到 `0` 时零 `dumpsys` 直接判定息屏；亮屏/AOD 场景每 `12s` 通过 `dumpsys power` 校验。
  - 主循环 `sleep_interruptible()` 改用单次可中断 `nanosleep`，消除 200ms 轮询切片（减少 15~75 倍待机唤醒），PID 锁加 `O_CLOEXEC` 并忽略 `SIGPIPE`。
- **WebUI 心跳监控与诊断增强**：
  - `status.json` 超过 60 秒未更新时顶部标红提示「心跳超时」告警。
  - 诊断快照 JSON 自动附带 `daemon.log` 最近 60 行（`log_tail`），保存配置保留 `UNPLUG_POLL_SEC`。
- **硬件适配完善**：
  - 根据真机实测更新 `profiles/warsaw.conf` 的 `WIRED_MAX_MA=22000`（原厂默认读回 `22000000 uA`）。
  - `hal_read_sensors()` 增加 `ac/online` 与 `battery/status == Charging` 插电兜底，提升通用机型兼容性。
  - `uninstall.sh` 在 `SIGTERM` 4 秒超时后补充 `SIGKILL` 兜底；`module.prop` 接入 `updateJson` 在线更新。

## [v1.0.0] - 2026-12-02

### Added
- 初始发布通用多机型 Android Root 充电管理模块 ChargePilot：
  - 原创静态 ARM64 C 守护进程 `charged`（零 `popen()`/`system()` 依赖）。
  - 预测式双温墙温控（60s 线性回归 + 45s 正斜率预测 + 非对称步进 + 硬红线）。
  - 直接恒流模式 (`cc`) 及 `CC_BYPASS_THERMAL_WALL` 开关。
  - 三路有线旁路直供（手动 / 前台游戏自动匹配 / SOC 上限真旁路维持）与低电保底回差保护。
  - 电量区间迟滞保护与跨午夜夜间慢充封顶。
  - 多机型分层 HAL（手动覆写 > `profiles/<device>.conf` > `auto:xiaomi_mca` > `auto:generic_psy` > 自动 Dry-Run），内置 `warsaw.conf` 与 `example.conf`。
  - 零依赖纯离线 4 标签 KernelSU WebUI 与只读硬件探测脚本 `probe_device.sh`。
