#!/usr/bin/env node
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const webroot = path.resolve(__dirname, "../module/webroot");

const html = fs.readFileSync(path.join(webroot, "index.html"), "utf8");
const css = fs.readFileSync(path.join(webroot, "style.css"), "utf8");
const js = fs.readFileSync(path.join(webroot, "app.js"), "utf8");

// 1. Zero external CDN check
const externalUrlRe = /https?:\/\//i;
assert.equal(externalUrlRe.test(html), false, "index.html must not contain external URLs");
assert.equal(externalUrlRe.test(css), false, "style.css must not contain external URLs");
assert.equal(externalUrlRe.test(js), false, "app.js must not contain external URLs");

// 2. Verify all four required tabs & key interactive elements exist in index.html
for (const id of [
  "tab-home", "tab-thermal", "tab-scenes", "tab-diag",
  "quick-dry-run", "quick-bypass-manual", "trend-svg",
  "cfg-band", "cfg-cc-bypass-wall", "cfg-bypass-guard", "cfg-bypass-min-soc",
  "cfg-soc-enable", "cfg-night-enable", "diag-cap-tbody", "btn-reprobe",
  "btn-save-override", "diag-log-box", "btn-export-diag"
]) {
  assert.ok(html.includes(`id="${id}"`), `Missing element #${id} in index.html`);
}

// 3. Static JS syntax check via vm.Script
new vm.Script(js, { filename: "app.js" });

// 4. Lightweight DOM + mock ksu.exec functional verification
class MockElement {
  constructor(tag = "div", id = "") {
    this.tagName = tag.toUpperCase();
    this.id = id;
    this.value = "";
    this.checked = false;
    this.textContent = "";
    this.innerHTML = "";
    this.style = {};
    this.attrs = {};
    this.children = [];
    this.listeners = {};
    this._classes = new Set();
    this.classList = {
      add: (c) => this._classes.add(c),
      remove: (c) => this._classes.delete(c),
      toggle: (c, force) => {
        if (force === undefined) {
          if (this._classes.has(c)) this._classes.delete(c);
          else this._classes.add(c);
        } else if (force) this._classes.add(c);
        else this._classes.delete(c);
      },
      contains: (c) => this._classes.has(c)
    };
  }
  set className(v) { this._classes = new Set(String(v).split(/\s+/).filter(Boolean)); }
  get className() { return Array.from(this._classes).join(" "); }
  setAttribute(k, v) { this.attrs[k] = String(v); }
  getAttribute(k) { return this.attrs[k] ?? null; }
  addEventListener(ev, fn) { (this.listeners[ev] ||= []).push(fn); }
  dispatch(ev, extra = {}) {
    for (const fn of this.listeners[ev] || []) fn({ target: this, ...extra });
  }
  appendChild(c) { this.children.push(c); return c; }
  querySelector(sel) {
    if (sel === ".kv-k") return (this._kvK ||= new MockElement("div"));
    if (sel === ".kv-v") return (this._kvV ||= new MockElement("div"));
    return new MockElement("div");
  }
}

const byId = new Map();
const idRegex = /id="([^"]+)"/g;
let m;
while ((m = idRegex.exec(html)) !== null) {
  byId.set(m[1], new MockElement("div", m[1]));
}

const tabBtns = ["tab-home", "tab-thermal", "tab-scenes", "tab-diag"].map((t) => {
  const b = new MockElement("button");
  b.setAttribute("data-tab", t);
  return b;
});
const tabPanels = ["tab-home", "tab-thermal", "tab-scenes", "tab-diag"].map((t) => byId.get(t));
const ccChips = ["2000", "4500", "6000", "8000"].map((v) => {
  const c = new MockElement("button");
  c.setAttribute("data-cc", v);
  return c;
});
byId.get("mode-btn-thermal").setAttribute("data-mode", "thermal");
byId.get("mode-btn-cc").setAttribute("data-mode", "cc");

const mockFs = {
  "/data/adb/modules/charge_pilot/config.conf":
    "DRY_RUN=0\nCHARGE_MODE=thermal\nWALL_IDLE=430\nWALL_SCREEN_ON=400\nBAND=3\nCC_BYPASS_THERMAL_WALL=0\nBYPASS_LOW_SOC_GUARD=1\nBYPASS_MIN_SOC=20\n",
  "/data/adb/modules/charge_pilot/games.list": "com.miHoYo.Yuanshen\n",
  "/data/adb/modules/charge_pilot/runtime/status.json": JSON.stringify({
    version: "1.0.1",
    ts: Math.floor(Date.now() / 1000),
    pid: 1234,
    running: true,
    effective_dry_run: false,
    auto_dry_run: false,
    state: "thermal",
    reason: "thermal_hold_12000mA",
    source: "wired",
    protocol: "PD_PPS",
    screen: "idle",
    temp_c: 35.2,
    pred_temp_c: 36.1,
    slope_c_min: 1.2,
    active_wall_c: 43.0,
    soc: 65,
    voltage_mv: 4120,
    current_ma: 6500,
    power_mw: 26780,
    target_ma: 12000,
    device: "warsaw",
    model: "M332BF",
    hal: {
      backend: "profile:warsaw",
      profile: "warsaw.conf",
      caps_mask: 27,
      wired_curr: true,
      wireless_curr: true,
      true_bypass: false,
      pseudo_bypass: true,
      charge_disable: true,
      input_suspend: false,
      wired_node: "/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr",
      wired_unit: "uA",
      wireless_node: "/sys/devices/platform/soc/soc:mca_charger_thermal/wireless_chg_curr",
      wireless_unit: "uA",
      micharge_bypass: true,
      micharge_stop: true
    }
  }),
  "/data/adb/modules/charge_pilot/runtime/history.csv":
    "ts,temp_c,pred_c,wall_c,current_ma,target_ma,soc,state,src\n" +
    "1000,33.0,33.5,43.0,7000,12000,60,thermal,wired\n" +
    "1003,33.5,34.2,43.0,6800,12000,61,thermal,wired\n" +
    "1006,34.1,35.0,43.0,6500,12000,62,thermal,wired\n",
  "/data/adb/modules/charge_pilot/runtime/daemon.log": "2026-12-02T00:00:00Z [INFO] ChargePilot started\n"
};

const executedCmds = [];
const mockExec = (cmd) => {
  executedCmds.push(cmd);
  const catM = cmd.match(/^cat '([^']+)'/);
  if (catM) return { errno: 0, stdout: mockFs[catM[1]] || "", stderr: "" };
  const tailM = cmd.match(/^tail -n \d+ '([^']+)'/);
  if (tailM) return { errno: 0, stdout: mockFs[tailM[1]] || "", stderr: "" };
  const writeM = cmd.match(/printf '%s' '([^']+)' \| base64 -d > '([^']+)\.tmp(?:\.\$\$)?' && mv -f/);
  if (writeM) {
    mockFs[writeM[2]] = Buffer.from(writeM[1], "base64").toString("utf8");
    return { errno: 0, stdout: "", stderr: "" };
  }
  if (cmd.startsWith("pm list packages")) {
    return { errno: 0, stdout: "com.miHoYo.hkrpg\ncom.tencent.tmgp.sgame\n", stderr: "" };
  }
  if (cmd.includes("touch ")) {
    return { errno: 0, stdout: "", stderr: "" };
  }
  return { errno: 0, stdout: "", stderr: "" };
};

const sandbox = {
  window: {},
  document: {
    readyState: "complete",
    getElementById: (id) => byId.get(id) || null,
    createElement: (tag) => new MockElement(tag),
    querySelectorAll: (sel) => {
      if (sel === ".tab-btn") return tabBtns;
      if (sel === ".tab-panel") return tabPanels;
      if (sel === ".chip[data-cc]") return ccChips;
      if (sel === 'input[type="range"]') return [];
      return [];
    },
    addEventListener: () => {}
  },
  TextEncoder,
  btoa: (s) => Buffer.from(s, "binary").toString("base64"),
  setTimeout: (fn) => { fn(); return 1; },
  clearTimeout: () => {},
  setInterval: () => 1,
  Date,
  Promise,
  console
};
sandbox.window = sandbox;
sandbox.__CP_MOCK_EXEC__ = mockExec;
sandbox.__CP_NO_AUTOPOLL__ = true;

vm.runInNewContext(js, sandbox, { filename: "app.js" });

// Allow microtasks to settle
await new Promise((r) => setTimeout(r, 20));

// Verify Home tab rendering & SVG chart
assert.equal(byId.get("m-temp").textContent, "35.2 °C");
assert.equal(byId.get("m-curr").textContent, "6500 mA");
assert.ok(byId.get("trend-svg").innerHTML.includes("<polyline"), "SVG trend chart should render polylines");
assert.equal(byId.get("cfg-band").value, "3", "BAND=3 (±0.3C) should populate cleanly");

// Verify Thermal save with CC_BYPASS_THERMAL_WALL=1 and custom wireless wall
byId.get("cfg-cc-bypass-wall").checked = true;
byId.get("cfg-wall-wls-en").checked = true;
byId.get("cfg-wall-wls").value = "415";
byId.get("btn-save-thermal").dispatch("click");
await new Promise((r) => setTimeout(r, 20));
assert.ok(mockFs["/data/adb/modules/charge_pilot/config.conf"].includes("CC_BYPASS_THERMAL_WALL=1"));
assert.ok(mockFs["/data/adb/modules/charge_pilot/config.conf"].includes("WALL_WIRELESS=415"));

// Verify serialized concurrent config writes (rapid double toggle)
byId.get("quick-dry-run").checked = true;
byId.get("quick-dry-run").dispatch("change");
byId.get("quick-bypass-manual").checked = true;
byId.get("quick-bypass-manual").dispatch("change");
await new Promise((r) => setTimeout(r, 20));
assert.ok(mockFs["/data/adb/modules/charge_pilot/config.conf"].includes("DRY_RUN=1"));
assert.ok(mockFs["/data/adb/modules/charge_pilot/config.conf"].includes("BYPASS_MANUAL=1"));

// Verify Scenes save with BYPASS_LOW_SOC_GUARD=0
byId.get("cfg-bypass-guard").checked = false;
byId.get("btn-save-scenes").dispatch("click");
await new Promise((r) => setTimeout(r, 10));
assert.ok(mockFs["/data/adb/modules/charge_pilot/config.conf"].includes("BYPASS_LOW_SOC_GUARD=0"));

// Verify adding a game package
byId.get("new-game-pkg").value = "com.kurogame.mingchao";
byId.get("btn-add-game").dispatch("click");
await new Promise((r) => setTimeout(r, 10));
assert.ok(mockFs["/data/adb/modules/charge_pilot/games.list"].includes("com.kurogame.mingchao"));

// Verify Diag tab switch, log viewer, reprobe, and snapshot export
tabBtns[3].dispatch("click");
await new Promise((r) => setTimeout(r, 10));
assert.ok(byId.get("diag-log-box").textContent.includes("ChargePilot started"));
byId.get("btn-reprobe").dispatch("click");
assert.ok(executedCmds.some((c) => c.includes("reprobe.trigger")));
byId.get("btn-export-diag").dispatch("click");
await new Promise((r) => setTimeout(r, 20));
const diagKey = Object.keys(mockFs).find((k) => k.startsWith("/sdcard/Download/charge_pilot_diag_"));
assert.ok(diagKey, "diagnostic snapshot file should be exported");
const diagJson = JSON.parse(mockFs[diagKey]);
assert.ok(Array.isArray(diagJson.log_tail) && diagJson.log_tail.length > 0, "diagnostic export should include log_tail");

// Verify stale heartbeat detection in WebUI
const staleStatus = JSON.parse(mockFs["/data/adb/modules/charge_pilot/runtime/status.json"]);
staleStatus.ts = Math.floor(Date.now() / 1000) - 600;
mockFs["/data/adb/modules/charge_pilot/runtime/status.json"] = JSON.stringify(staleStatus);
await sandbox.__CP_UI__.pollTelemetry();
assert.ok(byId.get("hdr-state-pill").textContent.includes("心跳超时"), "stale status.json should trigger heartbeat warning");
assert.ok(byId.get("hdr-state-pill").className.includes("danger"), "stale heartbeat pill should use danger style");

// Verify empty history still renders placeholder text in SVG chart
mockFs["/data/adb/modules/charge_pilot/runtime/history.csv"] = "";
await sandbox.__CP_UI__.pollTelemetry();
assert.ok(byId.get("trend-svg").innerHTML.includes("插电采样 2 点以上"), "empty history should render placeholder text");

console.log("PASS: WebUI static checks, zero-CDN audit, stale heartbeat & 4-tab mock ksu.exec verification!");
