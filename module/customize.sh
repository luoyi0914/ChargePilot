SKIPMOUNT=true
PROPFILE=false
POSTFSDATA=false
LATESTARTSERVICE=true

OLD_MOD="/data/adb/modules/charge_pilot"

ui_print "- Installing ChargePilot v1.0.1 (by luoyi0914 & Gemini)"

# Preserve existing user configuration across upgrades
if [ -f "$OLD_MOD/config.conf" ]; then
  ui_print "- Preserving existing config.conf"
  cp -f "$OLD_MOD/config.conf" "$MODPATH/config.conf"
fi
if [ -f "$OLD_MOD/games.list" ]; then
  ui_print "- Preserving existing games.list"
  cp -f "$OLD_MOD/games.list" "$MODPATH/games.list"
fi

mkdir -p "$MODPATH/runtime"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/bin/charged" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755

DEV=$(getprop ro.product.device 2>/dev/null)
if [ -n "$DEV" ] && [ -f "$MODPATH/profiles/${DEV}.conf" ]; then
  ui_print "- Matched built-in device profile: ${DEV}.conf"
else
  ui_print "- No exact profile for '${DEV:-unknown}'; runtime HAL auto-probe will run on boot"
fi
ui_print "- Open KernelSU / APatch WebUI to configure ChargePilot"
