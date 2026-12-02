(function () {
  "use strict";

  var MODDIR = "/data/adb/modules/charge_pilot";
  var CONF_PATH = MODDIR + "/config.conf";
  var GAMES_PATH = MODDIR + "/games.list";
  var STATUS_PATH = MODDIR + "/runtime/status.json";
  var HISTORY_PATH = MODDIR + "/runtime/history.csv";
  var LOG_PATH = MODDIR + "/runtime/daemon.log";
  var REPROBE_PATH = MODDIR + "/runtime/reprobe.trigger";

  var state = {
    config: {},
    games: [],
    status: null,
    history: [],
    installedPkgs: [],
    cbSeq: 0
  };

  function $(id) {
    return document.getElementById(id);
  }

  function showToast(msg) {
    var el = $("toast");
    if (!el) return;
    el.textContent = msg;
    el.classList.remove("hidden");
    clearTimeout(showToast._timer);
    showToast._timer = setTimeout(function () {
      el.classList.add("hidden");
    }, 2400);
  }

  function execCmd(cmd) {
    if (typeof window.__CP_MOCK_EXEC__ === "function") {
      return Promise.resolve(window.__CP_MOCK_EXEC__(cmd));
    }
    if (typeof window.ksu !== "undefined" && typeof window.ksu.exec === "function") {
      return new Promise(function (resolve) {
        var cbName = "__cp_cb_" + Date.now() + "_" + (++state.cbSeq);
        window[cbName] = function (errno, stdout, stderr) {
          try {
            delete window[cbName];
          } catch (e) {
            window[cbName] = undefined;
          }
          resolve({
            errno: Number(errno) || 0,
            stdout: stdout == null ? "" : String(stdout),
            stderr: stderr == null ? "" : String(stderr)
          });
        };
        try {
          window.ksu.exec(cmd, "{}", cbName);
        } catch (err) {
          delete window[cbName];
          resolve({ errno: 1, stdout: "", stderr: String(err) });
        }
      });
    }
    return Promise.resolve({ errno: 127, stdout: "", stderr: "ksu.exec unavailable" });
  }

  function toBase64(text) {
    var bytes = new TextEncoder().encode(text);
    var bin = "";
    for (var i = 0; i < bytes.length; i++) {
      bin += String.fromCharCode(bytes[i]);
    }
    return btoa(bin);
  }

  var writeQueue = Promise.resolve();

  function writeFileAtomic(path, content) {
    var b64 = toBase64(content);
    var dir = path.slice(0, path.lastIndexOf("/"));
    var cmd =
      "mkdir -p '" + dir + "' && printf '%s' '" + b64 + "' | base64 -d > '" + path + ".tmp.$$' && mv -f '" + path + ".tmp.$$' '" + path + "'";
    writeQueue = writeQueue.then(function () {
      return execCmd(cmd);
    }, function () {
      return execCmd(cmd);
    });
    return writeQueue;
  }

  function parseConfigText(txt) {
    var cfg = {
      DRY_RUN: "0",
      CHARGE_MODE: "thermal",
      POLL_SEC: "3",
      UNPLUG_POLL_SEC: "15",
      WALL_IDLE: "430",
      WALL_SCREEN_ON: "400",
      WALL_WIRELESS: "0",
      BAND: "10",
      PRED_HORIZON_S: "45",
      HARD_CUTOFF_TEMP: "470",
      MAX_MA_WIRED: "12000",
      MAX_MA_SCREEN_ON: "6000",
      MAX_MA_WIRELESS: "5000",
      MIN_SAFE_MA: "1000",
      CC_MA: "6000",
      CC_BYPASS_THERMAL_WALL: "0",
      BYPASS_MANUAL: "0",
      BYPASS_AUTO_GAME: "1",
      BYPASS_LOW_SOC_GUARD: "1",
      BYPASS_MIN_SOC: "20",
      BYPASS_PSEUDO_MA: "1200",
      SOC_LIMIT_ENABLE: "0",
      SOC_MAX: "80",
      SOC_MIN: "70",
      SOC_PREFER_BYPASS: "1",
      SOC_MIN_HOLD_SEC: "300",
      NIGHT_ENABLE: "0",
      NIGHT_START: "23:00",
      NIGHT_END: "07:00",
      NIGHT_MAX_MA: "2000",
      HAL_OVERRIDE_ENABLE: "0",
      HAL_WIRED_NODE: "",
      HAL_WIRED_UNIT: "uA",
      HAL_WIRELESS_NODE: "",
      HAL_WIRELESS_UNIT: "uA",
      HAL_STOP_NODE: "",
      HAL_STOP_ON_VAL: "0",
      HAL_STOP_OFF_VAL: "1",
      HAL_STOP_IS_BYPASS: "0"
    };
    var lines = String(txt || "").split(/\r?\n/);
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i].trim();
      if (!line || line.charAt(0) === "#") continue;
      var idx = line.indexOf("=");
      if (idx <= 0) continue;
      var k = line.slice(0, idx).trim();
      var v = line.slice(idx + 1).trim();
      if ((v.startsWith('"') && v.endsWith('"')) || (v.startsWith("'") && v.endsWith("'"))) {
        v = v.slice(1, -1);
      }
      cfg[k] = v;
    }
    return cfg;
  }

  function serializeConfig(cfg) {
    var keys = [
      "DRY_RUN", "CHARGE_MODE", "POLL_SEC", "UNPLUG_POLL_SEC",
      "WALL_IDLE", "WALL_SCREEN_ON", "WALL_WIRELESS", "BAND", "PRED_HORIZON_S", "HARD_CUTOFF_TEMP",
      "MAX_MA_WIRED", "MAX_MA_SCREEN_ON", "MAX_MA_WIRELESS", "MIN_SAFE_MA", "CC_MA", "CC_BYPASS_THERMAL_WALL",
      "BYPASS_MANUAL", "BYPASS_AUTO_GAME", "BYPASS_LOW_SOC_GUARD", "BYPASS_MIN_SOC", "BYPASS_PSEUDO_MA",
      "SOC_LIMIT_ENABLE", "SOC_MAX", "SOC_MIN", "SOC_PREFER_BYPASS", "SOC_MIN_HOLD_SEC",
      "NIGHT_ENABLE", "NIGHT_START", "NIGHT_END", "NIGHT_MAX_MA",
      "HAL_OVERRIDE_ENABLE", "HAL_WIRED_NODE", "HAL_WIRED_UNIT",
      "HAL_WIRELESS_NODE", "HAL_WIRELESS_UNIT",
      "HAL_STOP_NODE", "HAL_STOP_ON_VAL", "HAL_STOP_OFF_VAL", "HAL_STOP_IS_BYPASS"
    ];
    var out = ["# ChargePilot configuration (hot-reloaded by charged)"];
    for (var i = 0; i < keys.length; i++) {
      var k = keys[i];
      var v = cfg[k] == null ? "" : String(cfg[k]);
      out.push(k + "=" + v);
    }
    return out.join("\n") + "\n";
  }

  function parseGamesText(txt) {
    var list = [];
    var seen = {};
    var lines = String(txt || "").split(/\r?\n/);
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i].replace(/#.*/, "").trim();
      if (!line || seen[line]) continue;
      if (/^[a-zA-Z0-9._-]+$/.test(line) && line.indexOf(".") > 0) {
        seen[line] = true;
        list.push(line);
      }
    }
    return list;
  }

  function parseHistoryCsv(txt) {
    var rows = [];
    var lines = String(txt || "").trim().split(/\r?\n/);
    for (var i = 1; i < lines.length; i++) {
      var cols = lines[i].split(",");
      if (cols.length < 7) continue;
      rows.push({
        ts: Number(cols[0]) || 0,
        temp: Number(cols[1]) || 0,
        pred: Number(cols[2]) || 0,
        wall: Number(cols[3]) || 42,
        curr: Number(cols[4]) || 0,
        target: Number(cols[5]) || 0,
        soc: Number(cols[6]) || 0
      });
    }
    return rows.slice(-120);
  }

  function formatDeci(val) {
    return (Number(val) / 10).toFixed(1) + " °C";
  }

  function syncLabels() {
    $("lbl-wall-idle").textContent = formatDeci($("cfg-wall-idle").value);
    $("lbl-wall-screen").textContent = formatDeci($("cfg-wall-screen").value);
    var wlsEn = $("cfg-wall-wls-en").checked;
    $("field-wall-wls").classList.toggle("hidden", !wlsEn);
    $("lbl-wall-wls").textContent = wlsEn ? formatDeci($("cfg-wall-wls").value) : "跟随亮息屏";
    $("lbl-band").textContent = "±" + formatDeci($("cfg-band").value);
    $("lbl-horizon").textContent = $("cfg-horizon").value + " 秒";
    $("lbl-hard-cutoff").textContent = formatDeci($("cfg-hard-cutoff").value);
    $("lbl-max-wired").textContent = $("cfg-max-wired").value + " mA";
    $("lbl-max-screen").textContent = $("cfg-max-screen").value + " mA";
    $("lbl-max-wls").textContent = $("cfg-max-wls").value + " mA";
    $("lbl-min-safe").textContent = $("cfg-min-safe").value + " mA";
    $("lbl-cc-ma").textContent = $("cfg-cc-ma").value + " mA";
    $("home-cc-val").textContent = $("home-cc-slider").value + " mA";
    $("lbl-bypass-min-soc").textContent = $("cfg-bypass-min-soc").value + " %";
    $("lbl-bypass-ma").textContent = $("cfg-bypass-ma").value + " mA";
    $("lbl-soc-max").textContent = $("cfg-soc-max").value + " %";
    $("lbl-soc-min").textContent = $("cfg-soc-min").value + " %";
    $("lbl-soc-hold").textContent = $("cfg-soc-hold").value + " 秒";
    $("lbl-night-ma").textContent = $("cfg-night-ma").value + " mA";
  }

  function populateConfigUI(cfg) {
    $("quick-dry-run").checked = cfg.DRY_RUN === "1";
    $("quick-bypass-manual").checked = cfg.BYPASS_MANUAL === "1";

    var isCC = cfg.CHARGE_MODE === "cc";
    $("mode-btn-thermal").classList.toggle("active", !isCC);
    $("mode-btn-cc").classList.toggle("active", isCC);
    $("home-cc-box").classList.toggle("hidden", !isCC);
    $("home-cc-slider").value = cfg.CC_MA || "6000";

    $("cfg-wall-idle").value = cfg.WALL_IDLE || "430";
    $("cfg-wall-screen").value = cfg.WALL_SCREEN_ON || "400";
    var wlsVal = Number(cfg.WALL_WIRELESS || "0");
    $("cfg-wall-wls-en").checked = wlsVal >= 300;
    $("cfg-wall-wls").value = wlsVal >= 300 ? String(wlsVal) : "410";
    $("cfg-band").value = cfg.BAND || "10";
    $("cfg-horizon").value = cfg.PRED_HORIZON_S || "45";
    $("cfg-hard-cutoff").value = cfg.HARD_CUTOFF_TEMP || "470";

    $("cfg-max-wired").value = cfg.MAX_MA_WIRED || "12000";
    $("cfg-max-screen").value = cfg.MAX_MA_SCREEN_ON || "6000";
    $("cfg-max-wls").value = cfg.MAX_MA_WIRELESS || "5000";
    $("cfg-min-safe").value = cfg.MIN_SAFE_MA || "1000";
    $("cfg-cc-ma").value = cfg.CC_MA || "6000";
    $("cfg-cc-bypass-wall").checked = cfg.CC_BYPASS_THERMAL_WALL === "1";

    $("cfg-bypass-manual").checked = cfg.BYPASS_MANUAL === "1";
    $("cfg-bypass-auto").checked = cfg.BYPASS_AUTO_GAME === "1";
    $("cfg-bypass-guard").checked = cfg.BYPASS_LOW_SOC_GUARD === "1";
    $("cfg-bypass-min-soc").value = cfg.BYPASS_MIN_SOC || "20";
    $("cfg-bypass-ma").value = cfg.BYPASS_PSEUDO_MA || "1200";

    $("cfg-soc-enable").checked = cfg.SOC_LIMIT_ENABLE === "1";
    $("cfg-soc-max").value = cfg.SOC_MAX || "80";
    $("cfg-soc-min").value = cfg.SOC_MIN || "70";
    $("cfg-soc-prefer-bypass").checked = cfg.SOC_PREFER_BYPASS === "1";
    $("cfg-soc-hold").value = cfg.SOC_MIN_HOLD_SEC || "300";

    $("cfg-night-enable").checked = cfg.NIGHT_ENABLE === "1";
    $("cfg-night-start").value = cfg.NIGHT_START || "23:00";
    $("cfg-night-end").value = cfg.NIGHT_END || "07:00";
    $("cfg-night-ma").value = cfg.NIGHT_MAX_MA || "2000";

    $("cfg-hal-ov-en").checked = cfg.HAL_OVERRIDE_ENABLE === "1";
    $("cfg-hal-wired-node").value = cfg.HAL_WIRED_NODE || "";
    $("cfg-hal-wired-unit").value = cfg.HAL_WIRED_UNIT || "uA";
    $("cfg-hal-wls-node").value = cfg.HAL_WIRELESS_NODE || "";
    $("cfg-hal-wls-unit").value = cfg.HAL_WIRELESS_UNIT || "uA";
    $("cfg-hal-stop-node").value = cfg.HAL_STOP_NODE || "";
    $("cfg-hal-stop-on").value = cfg.HAL_STOP_ON_VAL || "0";
    $("cfg-hal-stop-off").value = cfg.HAL_STOP_OFF_VAL || "1";
    $("cfg-hal-stop-bypass").checked = cfg.HAL_STOP_IS_BYPASS === "1";

    syncLabels();
  }

  function renderGamesList() {
    var box = $("games-tags");
    box.innerHTML = "";
    if (!state.games.length) {
      box.innerHTML = '<span class="muted">暂无游戏包名</span>';
      return;
    }
    state.games.forEach(function (pkg) {
      var tag = document.createElement("span");
      tag.className = "tag";
      var nameSpan = document.createElement("span");
      nameSpan.textContent = pkg;
      var rm = document.createElement("button");
      rm.type = "button";
      rm.textContent = "×";
      rm.setAttribute("aria-label", "删除 " + pkg);
      rm.addEventListener("click", function () {
        state.games = state.games.filter(function (g) { return g !== pkg; });
        saveGamesList();
      });
      tag.appendChild(nameSpan);
      tag.appendChild(rm);
      box.appendChild(tag);
    });
  }

  function saveGamesList() {
    renderGamesList();
    var text = "# ChargePilot foreground game packages\n" + state.games.join("\n") + "\n";
    return writeFileAtomic(GAMES_PATH, text).then(function (res) {
      showToast(res.errno === 0 ? "游戏名单已保存并热生效" : "保存游戏名单失败");
    });
  }

  function stateLabelMap(st) {
    var map = {
      unplugged: ["未插电", ""],
      hard_cutoff: ["硬红线保护", "danger"],
      soc_limit_bypass: ["上限旁路维持", "ok"],
      soc_limit_stop: ["上限停充保持", "warn"],
      bypass_active: ["旁路直供中", "ok"],
      bypass_deferred_low_soc: ["低电保底缓充", "warn"],
      night_cap: ["夜间慢充封顶", "ok"],
      thermal: ["动态温控中", "ok"],
      cc: ["恒流直充中", "ok"],
      cc_thermal_clamp: ["恒流温墙兜底", "warn"],
      stopped: ["守护已停止", "danger"]
    };
    return map[st] || [st || "未知", ""];
  }

  function renderStatus(s) {
    if (!s) return;
    $("hdr-device").textContent =
      (s.device || "unknown") + " · " + ((s.hal && s.hal.backend) || "unknown") + " · v" + (s.version || "1.0.0");

    var pill = $("hdr-state-pill");
    var stInfo = stateLabelMap(s.state);
    var nowSec = Math.floor(Date.now() / 1000);
    var ageSec = (s.ts && Number(s.ts) > 1000000000) ? (nowSec - Number(s.ts)) : 0;
    var stale = Boolean(s.running && ageSec > 60);
    if (stale) {
      var mins = Math.max(1, Math.floor(ageSec / 60));
      pill.textContent = "心跳超时 (" + mins + "分钟前)";
      pill.className = "status-pill danger";
    } else {
      pill.textContent = stInfo[0];
      pill.className = "status-pill " + stInfo[1];
    }

    var banner = $("dry-run-banner");
    if (stale) {
      banner.classList.remove("hidden");
      $("dry-run-banner-text").textContent =
        "守护进程状态已超过 " + ageSec + " 秒未更新，可能异常退出或挂起；请前往诊断页查看日志或重启模块。";
    } else if (s.effective_dry_run) {
      banner.classList.remove("hidden");
      $("dry-run-banner-text").textContent = s.auto_dry_run
        ? "未探测到可写充电控制节点，已自动降级为 Dry-Run 观测模式（可在诊断页配置手动覆写）。"
        : "当前已启用 Dry-Run 试运行模式：所有决策仅记录展示，不写入硬件节点。";
    } else {
      banner.classList.add("hidden");
    }

    $("m-temp").textContent = Number(s.temp_c || 0).toFixed(1) + " °C";
    $("m-pred").textContent =
      "45s 预测: " + Number(s.pred_temp_c || 0).toFixed(1) + "°C (" + Number(s.slope_c_min || 0).toFixed(2) + "°C/分)";
    $("m-curr").textContent = (s.current_ma != null ? s.current_ma : "--") + " mA";
    var v = s.voltage_mv ? (s.voltage_mv / 1000).toFixed(2) : "--";
    var w = s.power_mw != null ? (s.power_mw / 1000).toFixed(1) : "--";
    $("m-power").textContent = v + " V · " + w + " W";
    $("m-target").textContent = s.target_ma >= 0 ? s.target_ma + " mA" : "--";
    $("m-wall").textContent = "生效温墙: " + Number(s.active_wall_c || 0).toFixed(1) + " °C";
    $("m-soc").textContent = (s.soc != null ? s.soc : "--") + " %";
    $("m-scene").textContent = (s.protocol || s.source || "--") + " · " + (s.screen || "--");
    $("m-reason").textContent = s.reason || "--";

    if (s.hal) {
      var bpBadge = $("badge-bypass-cap");
      if (s.hal.true_bypass) {
        bpBadge.textContent = "支持真旁路";
        bpBadge.className = "badge ok";
        $("quick-bypass-hint").textContent = "真旁路直供可用（有线）";
      } else if (s.hal.pseudo_bypass) {
        bpBadge.textContent = "厂商/伪旁路";
        bpBadge.className = "badge warn";
        $("quick-bypass-hint").textContent = "厂商旁路 + 低流保护（有线）";
      } else {
        bpBadge.textContent = "未探测到旁路";
        bpBadge.className = "badge";
        $("quick-bypass-hint").textContent = "硬件未暴露旁路接口（降级低流）";
      }
      renderDiagnostics(s);
    }
  }

  function renderDiagnostics(s) {
    var kv = $("diag-device-kv");
    var hal = s.hal || {};
    var items = [
      ["设备代号", s.device || "--"],
      ["设备型号", s.model || "--"],
      ["命中后端", hal.backend || "--"],
      ["使用 Profile", hal.profile || "自动探测"],
      ["守护进程 PID", s.running ? String(s.pid) : "未运行"],
      ["能力掩码", "0x" + Number(hal.caps_mask || 0).toString(16)]
    ];
    kv.innerHTML = "";
    items.forEach(function (pair) {
      var div = document.createElement("div");
      div.className = "kv-item";
      div.innerHTML = '<div class="kv-k"></div><div class="kv-v"></div>';
      div.querySelector(".kv-k").textContent = pair[0];
      div.querySelector(".kv-v").textContent = pair[1];
      kv.appendChild(div);
    });

    var tbody = $("diag-cap-tbody");
    tbody.innerHTML = "";
    var caps = [
      ["有线连续限流", hal.wired_curr, hal.wired_node ? hal.wired_node + " (" + hal.wired_unit + ")" : "未发现"],
      ["无线连续限流", hal.wireless_curr, hal.wireless_node ? hal.wireless_node + " (" + hal.wireless_unit + ")" : "未发现"],
      ["真旁路直供", hal.true_bypass, hal.bypass_node || "未发现"],
      ["厂商 / 伪旁路", hal.pseudo_bypass, hal.micharge_bypass ? "IMiCharge HAL + 限流" : "未发现"],
      ["独立停充开关", hal.charge_disable, hal.micharge_stop ? "IMiCharge HAL" : (hal.stop_node || "未发现")],
      ["输入挂起 (非旁路)", hal.input_suspend, hal.input_suspend ? (hal.stop_node || "仅用于停充回退") : "未使用"]
    ];
    caps.forEach(function (row) {
      var tr = document.createElement("tr");
      var td1 = document.createElement("td");
      td1.textContent = row[0];
      var td2 = document.createElement("td");
      var sp = document.createElement("span");
      sp.className = "badge " + (row[1] ? "ok" : "");
      sp.textContent = row[1] ? "支持" : "无";
      td2.appendChild(sp);
      var td3 = document.createElement("td");
      td3.textContent = row[2];
      td3.style.wordBreak = "break-all";
      tr.appendChild(td1);
      tr.appendChild(td2);
      tr.appendChild(td3);
      tbody.appendChild(tr);
    });
  }

  function renderChart(rows) {
    var svg = $("trend-svg");
    if (!svg) return;
    if (!rows || rows.length < 2) {
      svg.innerHTML = '<text x="180" y="88" text-anchor="middle" fill="#94a3b8" font-size="12">插电采样 2 点以上后显示实时曲线</text>';
      $("chart-meta").textContent = "当前样本数: " + (rows ? rows.length : 0);
      return;
    }

    var W = 360, H = 170, padL = 32, padR = 34, padT = 14, padB = 18;
    var plotW = W - padL - padR;
    var plotH = H - padT - padB;

    var minT = 24, maxT = 50;
    var maxI = 2000;
    for (var i = 0; i < rows.length; i++) {
      if (rows[i].temp > maxT - 2) maxT = Math.ceil(rows[i].temp + 2);
      if (rows[i].pred > maxT - 2) maxT = Math.ceil(rows[i].pred + 2);
      if (rows[i].temp < minT + 2 && rows[i].temp > 10) minT = Math.floor(rows[i].temp - 2);
      var ci = Math.max(Math.abs(rows[i].curr), rows[i].target);
      if (ci > maxI) maxI = Math.ceil(ci / 1000) * 1000;
    }

    function xPos(idx) {
      return padL + (idx / (rows.length - 1)) * plotW;
    }
    function yTemp(t) {
      return padT + (1 - (t - minT) / (maxT - minT)) * plotH;
    }
    function yCurr(ma) {
      var clamped = Math.max(0, Math.min(maxI, ma));
      return padT + (1 - clamped / maxI) * plotH;
    }

    var ptsTemp = [], ptsPred = [], ptsCurr = [];
    for (var j = 0; j < rows.length; j++) {
      var x = xPos(j).toFixed(1);
      ptsTemp.push(x + "," + yTemp(rows[j].temp).toFixed(1));
      ptsPred.push(x + "," + yTemp(rows[j].pred).toFixed(1));
      ptsCurr.push(x + "," + yCurr(Math.max(0, rows[j].curr)).toFixed(1));
    }

    var lastWall = rows[rows.length - 1].wall || 42;
    var wallY = yTemp(lastWall).toFixed(1);

    svg.innerHTML =
      '<line x1="' + padL + '" y1="' + wallY + '" x2="' + (W - padR) + '" y2="' + wallY + '" stroke="#f59e0b" stroke-dasharray="4 3" stroke-opacity="0.6" stroke-width="1"/>' +
      '<text x="4" y="' + (padT + 8) + '" fill="#ef4444" font-size="9">' + maxT + '°</text>' +
      '<text x="4" y="' + (H - padB) + '" fill="#ef4444" font-size="9">' + minT + '°</text>' +
      '<text x="' + (W - padR + 3) + '" y="' + (padT + 8) + '" fill="#3b82f6" font-size="9">' + (maxI / 1000).toFixed(0) + 'A</text>' +
      '<text x="' + (W - padR + 3) + '" y="' + (H - padB) + '" fill="#3b82f6" font-size="9">0A</text>' +
      '<polyline fill="none" stroke="#3b82f6" stroke-width="1.6" stroke-opacity="0.8" points="' + ptsCurr.join(" ") + '"/>' +
      '<polyline fill="none" stroke="#f59e0b" stroke-width="1.4" stroke-dasharray="3 2" points="' + ptsPred.join(" ") + '"/>' +
      '<polyline fill="none" stroke="#ef4444" stroke-width="2" points="' + ptsTemp.join(" ") + '"/>';

    var last = rows[rows.length - 1];
    $("chart-meta").textContent =
      "样本 " + rows.length + " 点 · 最新 " + last.temp.toFixed(1) + "°C / " + last.curr + "mA · 温墙参考线 " + lastWall.toFixed(1) + "°C";
  }

  function saveConfig(patch, okMsg) {
    Object.keys(patch).forEach(function (k) {
      state.config[k] = String(patch[k]);
    });
    populateConfigUI(state.config);
    return writeFileAtomic(CONF_PATH, serializeConfig(state.config)).then(function (res) {
      showToast(res.errno === 0 ? (okMsg || "配置已保存并热生效") : "保存配置失败: " + res.stderr);
      return res;
    });
  }

  function loadInitialConfig() {
    return Promise.all([
      execCmd("cat '" + CONF_PATH + "' 2>/dev/null"),
      execCmd("cat '" + GAMES_PATH + "' 2>/dev/null")
    ]).then(function (results) {
      state.config = parseConfigText(results[0].stdout);
      state.games = parseGamesText(results[1].stdout);
      populateConfigUI(state.config);
      renderGamesList();
    });
  }

  function pollTelemetry() {
    return Promise.all([
      execCmd("cat '" + STATUS_PATH + "' 2>/dev/null"),
      execCmd("tail -n 121 '" + HISTORY_PATH + "' 2>/dev/null")
    ]).then(function (results) {
      if (results[0].stdout && results[0].stdout.trim().startsWith("{")) {
        try {
          state.status = JSON.parse(results[0].stdout);
          renderStatus(state.status);
        } catch (e) {
          /* ignore transient parse issues */
        }
      } else {
        var pill = $("hdr-state-pill");
        pill.textContent = "守护未运行";
        pill.className = "status-pill danger";
      }
      state.history = results[1].stdout ? parseHistoryCsv(results[1].stdout) : [];
      renderChart(state.history);
    });
  }

  function refreshLog() {
    return execCmd("tail -n 80 '" + LOG_PATH + "' 2>/dev/null").then(function (res) {
      $("diag-log-box").textContent = res.stdout || "暂无日志记录";
    });
  }

  function bindEvents() {
    /* Tabs */
    var tabs = document.querySelectorAll(".tab-btn");
    tabs.forEach(function (btn) {
      btn.addEventListener("click", function () {
        var target = btn.getAttribute("data-tab");
        tabs.forEach(function (b) { b.classList.toggle("active", b === btn); });
        document.querySelectorAll(".tab-panel").forEach(function (p) {
          p.classList.toggle("active", p.id === target);
        });
        if (target === "tab-diag") refreshLog();
      });
    });

    /* Live slider label updates */
    document.querySelectorAll('input[type="range"]').forEach(function (el) {
      el.addEventListener("input", syncLabels);
    });
    $("cfg-wall-wls-en").addEventListener("change", syncLabels);

    /* Quick Home controls */
    $("quick-dry-run").addEventListener("change", function (e) {
      saveConfig({ DRY_RUN: e.target.checked ? "1" : "0" }, e.target.checked ? "已切入 Dry-Run 试运行" : "已关闭 Dry-Run，恢复正式控制");
    });
    $("quick-bypass-manual").addEventListener("change", function (e) {
      saveConfig({ BYPASS_MANUAL: e.target.checked ? "1" : "0" }, e.target.checked ? "已开启手动旁路直供" : "已关闭手动旁路");
    });

    [$("mode-btn-thermal"), $("mode-btn-cc")].forEach(function (btn) {
      btn.addEventListener("click", function () {
        var mode = btn.getAttribute("data-mode");
        saveConfig({ CHARGE_MODE: mode }, mode === "cc" ? "已切换为直接恒流模式" : "已切换为动态预测温控模式");
      });
    });

    document.querySelectorAll(".chip[data-cc]").forEach(function (chip) {
      chip.addEventListener("click", function () {
        var val = chip.getAttribute("data-cc");
        $("home-cc-slider").value = val;
        $("cfg-cc-ma").value = val;
        syncLabels();
        saveConfig({ CHARGE_MODE: "cc", CC_MA: val }, "恒流目标已设为 " + val + " mA");
      });
    });

    $("home-cc-slider").addEventListener("change", function (e) {
      saveConfig({ CHARGE_MODE: "cc", CC_MA: e.target.value }, "恒流目标已设为 " + e.target.value + " mA");
    });

    /* Save Thermal Tab */
    $("btn-save-thermal").addEventListener("click", function () {
      saveConfig({
        WALL_IDLE: $("cfg-wall-idle").value,
        WALL_SCREEN_ON: $("cfg-wall-screen").value,
        WALL_WIRELESS: $("cfg-wall-wls-en").checked ? $("cfg-wall-wls").value : "0",
        BAND: $("cfg-band").value,
        PRED_HORIZON_S: $("cfg-horizon").value,
        HARD_CUTOFF_TEMP: $("cfg-hard-cutoff").value,
        MAX_MA_WIRED: $("cfg-max-wired").value,
        MAX_MA_SCREEN_ON: $("cfg-max-screen").value,
        MAX_MA_WIRELESS: $("cfg-max-wls").value,
        MIN_SAFE_MA: $("cfg-min-safe").value,
        CC_MA: $("cfg-cc-ma").value,
        CC_BYPASS_THERMAL_WALL: $("cfg-cc-bypass-wall").checked ? "1" : "0"
      }, "温控与电流参数已保存");
    });

    /* Save Scenes Tab */
    $("btn-save-scenes").addEventListener("click", function () {
      var sMax = Number($("cfg-soc-max").value);
      var sMin = Number($("cfg-soc-min").value);
      if (sMin >= sMax) {
        sMin = Math.max(30, sMax - 5);
        $("cfg-soc-min").value = String(sMin);
      }
      saveConfig({
        BYPASS_MANUAL: $("cfg-bypass-manual").checked ? "1" : "0",
        BYPASS_AUTO_GAME: $("cfg-bypass-auto").checked ? "1" : "0",
        BYPASS_LOW_SOC_GUARD: $("cfg-bypass-guard").checked ? "1" : "0",
        BYPASS_MIN_SOC: $("cfg-bypass-min-soc").value,
        BYPASS_PSEUDO_MA: $("cfg-bypass-ma").value,
        SOC_LIMIT_ENABLE: $("cfg-soc-enable").checked ? "1" : "0",
        SOC_MAX: String(sMax),
        SOC_MIN: String(sMin),
        SOC_PREFER_BYPASS: $("cfg-soc-prefer-bypass").checked ? "1" : "0",
        SOC_MIN_HOLD_SEC: $("cfg-soc-hold").value,
        NIGHT_ENABLE: $("cfg-night-enable").checked ? "1" : "0",
        NIGHT_START: $("cfg-night-start").value || "23:00",
        NIGHT_END: $("cfg-night-end").value || "07:00",
        NIGHT_MAX_MA: $("cfg-night-ma").value
      }, "场景与保护配置已保存");
    });

    /* Games management */
    $("btn-add-game").addEventListener("click", function () {
      var pkg = $("new-game-pkg").value.trim();
      if (!/^[a-zA-Z0-9._-]+$/.test(pkg) || pkg.indexOf(".") < 0) {
        showToast("包名格式无效");
        return;
      }
      if (state.games.indexOf(pkg) === -1) {
        state.games.push(pkg);
        $("new-game-pkg").value = "";
        saveGamesList();
      }
    });

    function renderPkgPicker(filter) {
      var listEl = $("pkg-picker-list");
      listEl.innerHTML = "";
      var kw = (filter || "").toLowerCase();
      var matches = state.installedPkgs.filter(function (p) {
        return !kw || p.toLowerCase().indexOf(kw) >= 0;
      }).slice(0, 60);
      if (!matches.length) {
        listEl.innerHTML = '<div class="muted" style="padding:6px 4px">未获取到匹配应用，请在上方手动输入包名</div>';
        return;
      }
      matches.forEach(function (pkg) {
        var row = document.createElement("div");
        row.className = "pkg-item";
        var sp = document.createElement("span");
        sp.textContent = pkg;
        var btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn-ghost";
        btn.textContent = state.games.indexOf(pkg) >= 0 ? "已添加" : "+ 添加";
        btn.addEventListener("click", function () {
          if (state.games.indexOf(pkg) === -1) {
            state.games.push(pkg);
            saveGamesList();
            btn.textContent = "已添加";
          }
        });
        row.appendChild(sp);
        row.appendChild(btn);
        listEl.appendChild(row);
      });
    }

    $("btn-load-pkgs").addEventListener("click", function () {
      var picker = $("pkg-picker");
      picker.classList.toggle("hidden");
      if (!picker.classList.contains("hidden") && !state.installedPkgs.length) {
        execCmd("pm list packages -3 2>/dev/null | sed 's/^package://' | sort").then(function (res) {
          state.installedPkgs = String(res.stdout || "").split(/\r?\n/).filter(Boolean);
          renderPkgPicker($("pkg-filter").value);
        });
      }
    });
    $("pkg-filter").addEventListener("input", function (e) {
      renderPkgPicker(e.target.value);
    });

    /* Diag controls */
    $("btn-reprobe").addEventListener("click", function () {
      execCmd("mkdir -p '" + MODDIR + "/runtime' && touch '" + REPROBE_PATH + "'").then(function (res) {
        showToast(res.errno === 0 ? "已触发硬件重新探测" : "触发探测失败: " + res.stderr);
        if (res.errno === 0) setTimeout(pollTelemetry, 1500);
      });
    });

    $("btn-save-override").addEventListener("click", function () {
      var ovEn = $("cfg-hal-ov-en").checked;
      var wNode = $("cfg-hal-wired-node").value.trim();
      var wlsNode = $("cfg-hal-wls-node").value.trim();
      var stopNode = $("cfg-hal-stop-node").value.trim();
      var msg = (ovEn && !wNode && !wlsNode && !stopNode)
        ? "覆写已开启但未填节点路径，将自动降级 Dry-Run"
        : "覆写配置已保存，正在重新探测";
      saveConfig({
        HAL_OVERRIDE_ENABLE: ovEn ? "1" : "0",
        HAL_WIRED_NODE: wNode,
        HAL_WIRED_UNIT: $("cfg-hal-wired-unit").value,
        HAL_WIRELESS_NODE: wlsNode,
        HAL_WIRELESS_UNIT: $("cfg-hal-wls-unit").value,
        HAL_STOP_NODE: stopNode,
        HAL_STOP_ON_VAL: $("cfg-hal-stop-on").value.trim() || "0",
        HAL_STOP_OFF_VAL: $("cfg-hal-stop-off").value.trim() || "1",
        HAL_STOP_IS_BYPASS: $("cfg-hal-stop-bypass").checked ? "1" : "0"
      }, msg).then(function () {
        return execCmd("mkdir -p '" + MODDIR + "/runtime' && touch '" + REPROBE_PATH + "'");
      });
    });

    $("btn-refresh-log").addEventListener("click", refreshLog);

    $("btn-export-diag").addEventListener("click", function () {
      var ts = Math.floor(Date.now() / 1000);
      var outPath = "/sdcard/Download/charge_pilot_diag_" + ts + ".json";
      execCmd("tail -n 60 '" + LOG_PATH + "' 2>/dev/null").then(function (logRes) {
        var snapshot = JSON.stringify({
          exported_at: new Date().toISOString(),
          status: state.status,
          config: state.config,
          games: state.games,
          log_tail: String((logRes && logRes.stdout) || "").split(/\r?\n/).filter(Boolean)
        }, null, 2);
        return writeFileAtomic(outPath, snapshot);
      }).then(function (res) {
        showToast(res.errno === 0 ? "诊断快照已导出至 " + outPath : "导出失败: " + res.stderr);
      });
    });
  }

  /* Export internals for automated verification tests */
  window.__CP_UI__ = {
    parseConfigText: parseConfigText,
    serializeConfig: serializeConfig,
    parseGamesText: parseGamesText,
    parseHistoryCsv: parseHistoryCsv,
    loadInitialConfig: loadInitialConfig,
    pollTelemetry: pollTelemetry,
    refreshLog: refreshLog,
    state: state
  };

  function boot() {
    bindEvents();
    loadInitialConfig().then(function () {
      return pollTelemetry();
    });
    if (!window.__CP_NO_AUTOPOLL__) {
      setInterval(pollTelemetry, 3000);
    }
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot);
  } else {
    boot();
  }
})();
