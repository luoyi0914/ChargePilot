# ChargePilot

**通用多机型 Android Root（KernelSU / APatch / Magisk）全场景有线与无线充电管理模块**

> 作者：**[luoyi0914](https://github.com/luoyi0914) & [Gemini](https://github.com/gemini-code-assist)** · 许可证：**GPL-3.0**

ChargePilot 采用 **单一原创静态 ARM64 C 守护进程 (`charged`) + 零依赖纯离线 KernelSU WebUI (`ksu.exec`)** 架构，以最小开销实现用户态充电全权控温与场景自动化，严格不触碰 CPU/GPU 调度与系统性能模式，并在拔线、切入试运行、禁用或卸载时干净恢复原厂默认状态。

---

## 核心特性

1. **预测式双温墙温控（有线 + 无线）**
   - 独立区分 **息屏温墙**（默认 `43.0°C`）、**亮屏温墙**（默认 `40.0°C`）与可选 **无线自定义温墙**。
   - 基于 60 秒滑窗线性回归与 45 秒正斜率升温预测，支持最窄 `±0.3°C` 死区与“快降慢升”非对称步进，减少温度过冲与电流抖动。
   - **硬安全红线**：`47.0°C`（可调）最高优先级硬切保护 + 硬件 JEITA/芯片级保护底线。

2. **直接恒流模式 (`cc`)**
   - 支持 WebUI 快捷档位与滑动条直设目标电流。
   - 提供独立开关 `CC_BYPASS_THERMAL_WALL`：默认 `0`（日常温墙仍兜底限流）；开启 `1` 时跳过日常温墙直冲目标电流，但 `HARD_CUTOFF_TEMP` 硬红线始终生效。

3. **三路旁路直供（有线）**
   - 支持 **手动开关**、**前台游戏名单 (`games.list`) 自动触发** 以及 **电量上限旁路维持**（仅在具备真旁路能力时）。
   - 提供 **低电量保底开关 (`BYPASS_LOW_SOC_GUARD`)** 与阈值（默认 `20%`，带 `+2%` 回差防抖），低电先缓充保底，电量达标后再切入旁路。
   - 严格区分 **真旁路 (`TRUE_BYPASS`)**、**厂商/伪旁路 (`PSEUDO_BYPASS`)** 与 **输入挂起 (`INPUT_SUSPEND`)**，绝不把 `input_suspend` 冒充为旁路直供。

4. **电量区间保护 & 跨午夜夜间慢充**
   - `SOC_MAX` / `SOC_MIN` 迟滞停充与最小保持时长 `SOC_MIN_HOLD_SEC`，优先使用有线真旁路，不支持或无线充电时自动回退停充迟滞。
   - 支持跨午夜时段（如 `23:00` → `07:00`）自动将充电上限封顶至 `NIGHT_MAX_MA`。

5. **精准亮息屏与前台场景识别**
   - 背光归零快路径零开销判定息屏；亮屏或 OLED AOD 场景通过 `dumpsys power` 精确区分 `Awake` 与 `Dozing`。
   - 前台游戏识别使用轻量 `dumpsys window displays`，所有子进程执行均带 2.5 秒硬超时与自动回收。

6. **零依赖纯离线 4 标签 KSU WebUI**
   - 无需外网 CDN、不常驻 HTTP 服务，通过 `ksu.exec` 读写配置、原子落盘热生效。
   - 内置实时温度/预测/电流双轴 SVG 趋势图、心跳超时标红告警、硬件能力探测表、手动节点覆写、日志查看与一键导出完整诊断快照 JSON（含日志尾部）。

---

## 仲裁优先级架构

```mermaid
flowchart TD
    S["传感器与场景采集<br/>(温度/电流/电量/亮息屏/前台包名)"] --> P0
    P0{"P0: 温度 ≥ HARD_CUTOFF?"} -->|是| A0["硬红线停充 / 最低安全电流"]
    P0 -->|否| P1
    P1{"P1: SOC 区间保护激活?"} -->|是| A1["有线真旁路维持 / 否则迟滞停充"]
    P1 -->|否| P2
    P2{"P2: 有线手动或游戏旁路请求?"} -->|是| A2["低电保底缓充 或 旁路直供"]
    P2 -->|否| P3
    P3{"P3: 命中夜间慢充时段?"} -->|是| A3["封顶至 NIGHT_MAX_MA"]
    P3 -->|否| P4
    P4{"P4: CHARGE_MODE"} -->|thermal| A4["预测式双温墙动态步进"]
    P4 -->|cc| A5["直接恒流 (可选温墙兜底)"]
```

---

## 多机型 HAL 适配优先级

1. **手动节点覆写**：WebUI「硬件诊断」页开启 `HAL_OVERRIDE_ENABLE` 并填入自定义 sysfs 路径与单位。
2. **机型配置文件**：自动匹配 `module/profiles/<ro.product.device>.conf`（当前内置 `warsaw.conf` 作为小米 HyperOS MCA 基准，并附 `example.conf` 模板）；缺失能力由自动探测补全。
3. **运行时自动探测**：依次探测 `auto:xiaomi_mca` → `auto:generic_psy`（自动跳过无实际效力的 `business_battery` `charge_control_limit`，并通过写权限位过滤 `0444` 只读节点）。
4. **安全降级**：若未发现任何可写控制节点，自动降级为 **Dry-Run 只读观测模式**，不盲写未知节点。

欢迎提交你的机型配置文件，详见 [机型适配与贡献指南](docs/DEVICE_PROFILE_GUIDE.md)。

---

## 安装与使用

### 1. 下载与刷入
1. 前往 [Releases](https://github.com/luoyi0914/ChargePilot/releases) 下载最新 `charge_pilot_v*.zip`。
2. 在 **KernelSU / APatch / Magisk** 管理器中刷入模块并重启手机。
3. 覆盖升级会自动保留 `/data/adb/modules/charge_pilot/config.conf` 与 `games.list`。
4. 已接入 `updateJson`，可在管理器内直接检测后续在线更新。

### 2. 打开 WebUI
- **KernelSU / APatch**：在模块列表中直接点击 ChargePilot 的 **WebUI** 按钮。
- **Magisk**：可使用兼容 KSU WebUI 的管理器（如 KsuWebUIStandalone）打开模块界面，或直接编辑 `/data/adb/modules/charge_pilot/config.conf`（守护进程会在下一个轮询周期自动热重载）。

### 3. 首次试用建议
- 首次在新机型上运行，建议先在 WebUI 首页开启 **Dry-Run 试运行**，进入「硬件诊断」页核对探测到的控制节点与能力表，再关闭 Dry-Run 进入正式控温。
- 也可先下载 Release 中的只读探测脚本 `probe_device.sh` 在 Root Shell 中运行：
  ```sh
  sh probe_device.sh
  ```
  该脚本**严格只读**，不会写入任何 `/sys` 节点。

---

## 常用配置项 (`config.conf`)

| 配置键 | 默认值 | 说明 |
|---|---|---|
| `DRY_RUN` | `0` | `1` 为仅观测不写硬件节点；切入 `1` 时立即恢复原厂默认 |
| `CHARGE_MODE` | `thermal` | `thermal`（预测双温墙）或 `cc`（直接恒流） |
| `WALL_IDLE` / `WALL_SCREEN_ON` | `430` / `400` | 息屏 / 亮屏目标温墙（0.1°C 单位，即 `43.0°C` / `40.0°C`） |
| `WALL_WIRELESS` | `0` | 无线自定义温墙；`0` 表示跟随亮息屏温墙 |
| `BAND` | `10` | 温控死区半宽（`3` ~ `50`，即 `±0.3°C` ~ `±5.0°C`） |
| `HARD_CUTOFF_TEMP` | `470` | 最高优先级硬红线（`47.0°C`） |
| `MAX_MA_WIRED` / `MAX_MA_SCREEN_ON` / `MAX_MA_WIRELESS` | `12000` / `6000` / `5000` | 有线息屏 / 有线亮屏 / 无线最大目标电流（mA） |
| `CC_MA` / `CC_BYPASS_THERMAL_WALL` | `6000` / `0` | 恒流目标电流 / 是否跳过日常温墙（硬红线仍有效） |
| `BYPASS_MANUAL` / `BYPASS_AUTO_GAME` | `0` / `1` | 手动旁路 / 前台游戏自动旁路 |
| `BYPASS_LOW_SOC_GUARD` / `BYPASS_MIN_SOC` | `1` / `20` | 低电保底开关与最低允许旁路电量（带 `+2%` 回差） |
| `SOC_LIMIT_ENABLE` / `SOC_MAX` / `SOC_MIN` | `0` / `80` / `70` | 电量区间保护开关与上下限 |
| `NIGHT_ENABLE` / `NIGHT_START` / `NIGHT_END` / `NIGHT_MAX_MA` | `0` / `23:00` / `07:00` / `2000` | 跨午夜夜间慢充保护 |

---

## 从源码编译与测试

在 Linux（如 Ubuntu/Debian）上安装 `gcc-aarch64-linux-gnu`、`binutils-aarch64-linux-gnu`、`zip` 与 `node` 后：

```sh
# 1. 运行脚本语法检查、C 单元测试、60 点温度回归、闭环 mock 与 WebUI 自动化测试
make test

# 2. 交叉编译静态 ARM64 守护进程并打包可刷入模块 zip
make package
```

详细内部设计见 [架构设计文档](docs/ARCHITECTURE.md)。

---

## 安全边界与免责声明

- ChargePilot **仅读写充电控制相关节点**，从不修改 CPU/GPU 调频、调度器或系统温控配置文件。
- 禁用、卸载模块或拔掉充电线时，守护进程会自动撤销旁路/停充并恢复原厂默认电流限制。
- 充电参数调校涉及电池安全与寿命，请合理设置温墙与电流上限；使用本模块所产生的风险由使用者自行承担。

---

## 作者与贡献者

- **[luoyi0914](https://github.com/luoyi0914)** — 项目发起、真机测试验证与产品需求定义
- **[Gemini](https://github.com/gemini-code-assist)** — 架构设计、C 守护进程 / WebUI 联合开发、缺陷审计与测试工程

欢迎通过 Issue 提交诊断快照或通过 PR 贡献新机型 Profile！
