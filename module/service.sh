#!/system/bin/sh
MODDIR=${0%/*}
DAEMON="$MODDIR/bin/charged"
SUP_PID="$MODDIR/runtime/service.pid"

# Wait for boot completion before accessing charging nodes or dumpsys
WAIT=0
while [ "$(getprop sys.boot_completed 2>/dev/null)" != "1" ] && [ "$WAIT" -lt 90 ]; do
  sleep 2
  WAIT=$((WAIT + 2))
done

mkdir -p "$MODDIR/runtime"
echo "$$" > "$SUP_PID"
chmod 755 "$DAEMON" 2>/dev/null

# Supervisor loop: only auto-restart on unexpected crash (RC > 1);
# clean exit (RC=0 on SIGTERM/disable/remove) or lock conflict (RC=1) exits cleanly.
while [ ! -e "$MODDIR/disable" ] && [ ! -e "$MODDIR/remove" ]; do
  "$DAEMON" --moddir "$MODDIR"
  RC=$?
  [ -e "$MODDIR/disable" ] || [ -e "$MODDIR/remove" ] && break
  [ "$RC" -eq 0 ] || [ "$RC" -eq 1 ] && break
  sleep 5
done

rm -f "$SUP_PID"
