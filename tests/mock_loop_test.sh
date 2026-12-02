#!/system/bin/sh
# End-to-end mock sysfs closed-loop integration test for ChargePilot daemon (charged)
set -eu

DAEMON_BIN="${1:?Usage: mock_loop_test.sh <path-to-charged-host-bin>}"
SCRIPT_DIR=$(cd "$(dirname "$0")/.." && pwd)

WORKDIR=$(mktemp -d "${TMPDIR:-/tmp}/cp_loop_XXXXXX")
cleanup() {
  if [ -n "${DPID:-}" ] && kill -0 "$DPID" 2>/dev/null; then
    kill -TERM "$DPID" 2>/dev/null || true
    wait "$DPID" 2>/dev/null || true
  fi
  rm -rf "$WORKDIR"
}
trap cleanup EXIT

MODDIR="$WORKDIR/mod"
SYSROOT="$WORKDIR/sysfs"

mkdir -p "$MODDIR/profiles" "$MODDIR/runtime"
mkdir -p "$SYSROOT/sys/class/power_supply/battery"
mkdir -p "$SYSROOT/sys/class/power_supply/usb"
mkdir -p "$SYSROOT/sys/class/power_supply/wireless"
mkdir -p "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal"

cp "$SCRIPT_DIR/module/profiles/warsaw.conf" "$MODDIR/profiles/warsaw.conf"
cp "$SCRIPT_DIR/module/games.list" "$MODDIR/games.list"

cat << 'EOF' > "$MODDIR/config.conf"
DRY_RUN=0
CHARGE_MODE=thermal
POLL_SEC=1
UNPLUG_POLL_SEC=3
WALL_IDLE=430
WALL_SCREEN_ON=400
BAND=10
PRED_HORIZON_S=45
HARD_CUTOFF_TEMP=470
MAX_MA_WIRED=12000
MAX_MA_SCREEN_ON=6000
MAX_MA_WIRELESS=5000
MIN_SAFE_MA=1000
CC_MA=6000
CC_BYPASS_THERMAL_WALL=0
BYPASS_MANUAL=0
BYPASS_AUTO_GAME=1
BYPASS_LOW_SOC_GUARD=1
BYPASS_MIN_SOC=20
BYPASS_PSEUDO_MA=1200
SOC_LIMIT_ENABLE=0
SOC_MAX=80
SOC_MIN=70
SOC_PREFER_BYPASS=1
SOC_MIN_HOLD_SEC=10
NIGHT_ENABLE=0
EOF

# Initialize mock warsaw sysfs
echo "warsaw" > "$SYSROOT/mock_device"
touch "$SYSROOT/mock_micharge_present"
echo "idle" > "$SYSROOT/mock_screen"
echo "" > "$SYSROOT/mock_fg_pkg"
echo "720" > "$SYSROOT/mock_local_min"

echo "1" > "$SYSROOT/sys/class/power_supply/usb/online"
echo "PD_PPS" > "$SYSROOT/sys/class/power_supply/usb/real_type"
echo "0" > "$SYSROOT/sys/class/power_supply/wireless/online"
echo "Charging" > "$SYSROOT/sys/class/power_supply/battery/status"
echo "340" > "$SYSROOT/sys/class/power_supply/battery/temp"
echo "55" > "$SYSROOT/sys/class/power_supply/battery/capacity"
echo "4100000" > "$SYSROOT/sys/class/power_supply/battery/voltage_now"
echo "-7200000" > "$SYSROOT/sys/class/power_supply/battery/current_now"
echo "15600000" > "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr"
echo "5000000" > "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wireless_chg_curr"

echo "=== [1/6] Launch daemon against mock warsaw sysfs ==="
"$DAEMON_BIN" --moddir "$MODDIR" --sysfs-root "$SYSROOT" &
DPID=$!
sleep 2

STATUS="$MODDIR/runtime/status.json"
[ -f "$STATUS" ] || { echo "FAIL: status.json not created"; exit 1; }
grep -q '"backend": "profile:warsaw"' "$STATUS" || { echo "FAIL: warsaw profile not matched"; cat "$STATUS"; exit 1; }
grep -q '"effective_dry_run": false' "$STATUS" || { echo "FAIL: unexpected dry_run"; exit 1; }
grep -q '"state": "thermal"' "$STATUS" || { echo "FAIL: expected thermal state"; exit 1; }
[ "$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")" = "12000000" ] || {
  echo "FAIL: expected 12000000 uA initial wired limit, got $(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")"
  exit 1
}

echo "=== [2/6] Simulate temperature rise above wall (44.8C) -> thermal clamping ==="
echo "448" > "$SYSROOT/sys/class/power_supply/battery/temp"
sleep 2
CLAMPED=$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")
[ "$CLAMPED" -lt 12000000 ] || { echo "FAIL: wired_chg_curr did not clamp on 44.8C (val=$CLAMPED)"; exit 1; }
echo "  clamped wired_chg_curr=$CLAMPED uA"

echo "=== [3/6] Simulate foreground game match -> bypass active ==="
echo "360" > "$SYSROOT/sys/class/power_supply/battery/temp"
echo "interactive" > "$SYSROOT/mock_screen"
echo "com.miHoYo.Yuanshen" > "$SYSROOT/mock_fg_pkg"
sleep 2
grep -q '"state": "bypass_active"' "$STATUS" || { echo "FAIL: game bypass did not activate"; cat "$STATUS"; exit 1; }
grep -q 'tx=41 val=1' "$SYSROOT/mock_micharge.log" || { echo "FAIL: IMiCharge bypass call missing"; exit 1; }
[ "$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")" = "1200000" ] || {
  echo "FAIL: expected pseudo-bypass limit 1200000 uA"
  exit 1
}

echo "=== [4/6] Hot-reload SOC_LIMIT_ENABLE=1 at SOC=85 -> SOC stop hold ==="
sed -i 's/^SOC_LIMIT_ENABLE=0/SOC_LIMIT_ENABLE=1/' "$MODDIR/config.conf"
echo "85" > "$SYSROOT/sys/class/power_supply/battery/capacity"
sleep 2
grep -q '"state": "soc_limit_stop"' "$STATUS" || { echo "FAIL: SOC limit did not preempt bypass"; cat "$STATUS"; exit 1; }
grep -q 'tx=42 val=1' "$SYSROOT/mock_micharge.log" || { echo "FAIL: IMiCharge stop call missing"; exit 1; }

echo "=== [5/6] Simulate unplug -> automatic restoration ==="
echo "0" > "$SYSROOT/sys/class/power_supply/usb/online"
echo "Discharging" > "$SYSROOT/sys/class/power_supply/battery/status"
sleep 2
RESTORED_UNPLUG=$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")
[ "$RESTORED_UNPLUG" = "15600000" ] || { echo "FAIL: unplug did not restore 15600000 (got $RESTORED_UNPLUG)"; exit 1; }
grep -q 'tx=42 val=0' "$SYSROOT/mock_micharge.log" || { echo "FAIL: unplug did not resume charge stop"; exit 1; }

echo "=== [6/7] Hot-switch DRY_RUN=1 -> immediate OEM restoration ==="
sed -i 's/^SOC_LIMIT_ENABLE=1/SOC_LIMIT_ENABLE=0/' "$MODDIR/config.conf"
echo "" > "$SYSROOT/mock_fg_pkg"
echo "idle" > "$SYSROOT/mock_screen"
echo "50" > "$SYSROOT/sys/class/power_supply/battery/capacity"
echo "1" > "$SYSROOT/sys/class/power_supply/usb/online"
echo "Charging" > "$SYSROOT/sys/class/power_supply/battery/status"
sleep 4
[ "$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")" = "12000000" ] || {
  echo "FAIL: did not re-apply wired limit after replug"
  exit 1
}
sed -i 's/^DRY_RUN=0/DRY_RUN=1/' "$MODDIR/config.conf"
sleep 2
RESTORED_DRY=$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")
[ "$RESTORED_DRY" = "15600000" ] || { echo "FAIL: DRY_RUN=1 did not restore 15600000 (got $RESTORED_DRY)"; exit 1; }
grep -q '"effective_dry_run": true' "$STATUS" || { echo "FAIL: status.json did not reflect DRY_RUN=1"; exit 1; }

echo "=== [7/7] Re-enable active mode & send SIGTERM -> graceful exit and OEM restoration ==="
sed -i 's/^DRY_RUN=1/DRY_RUN=0/' "$MODDIR/config.conf"
sleep 2
[ "$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")" = "12000000" ] || {
  echo "FAIL: did not re-apply wired limit after leaving Dry-Run"
  exit 1
}
kill -TERM "$DPID"
wait "$DPID" || true
DPID=""

RESTORED_EXIT=$(cat "$SYSROOT/sys/devices/platform/soc/soc:mca_charger_thermal/wired_chg_curr")
[ "$RESTORED_EXIT" = "15600000" ] || { echo "FAIL: SIGTERM did not restore 15600000 (got $RESTORED_EXIT)"; exit 1; }
grep -q '"running": false' "$STATUS" || { echo "FAIL: status.json did not mark running=false"; exit 1; }

# Verify auto-degrade to Dry-Run on unknown readonly device
RO_SYS="$WORKDIR/ro_sysfs"
RO_MOD="$WORKDIR/ro_mod"
mkdir -p "$RO_SYS/sys/class/power_supply/battery" "$RO_SYS/sys/class/power_supply/usb" "$RO_SYS/sys/class/power_supply/wireless" "$RO_MOD/runtime"
echo "unknown_phone" > "$RO_SYS/mock_device"
echo "1" > "$RO_SYS/sys/class/power_supply/usb/online"
echo "0" > "$RO_SYS/sys/class/power_supply/wireless/online"
echo "Charging" > "$RO_SYS/sys/class/power_supply/battery/status"
echo "330" > "$RO_SYS/sys/class/power_supply/battery/temp"
echo "60" > "$RO_SYS/sys/class/power_supply/battery/capacity"
echo "4000000" > "$RO_SYS/sys/class/power_supply/battery/voltage_now"
echo "2000000" > "$RO_SYS/sys/class/power_supply/battery/current_now"

"$DAEMON_BIN" --moddir "$RO_MOD" --sysfs-root "$RO_SYS" --once
grep -q '"auto_dry_run": true' "$RO_MOD/runtime/status.json" || { echo "FAIL: readonly backend did not auto-degrade to Dry-Run"; exit 1; }

echo "PASS: mock_loop_test.sh all 6 closed-loop stages + readonly auto-degrade verified!"
