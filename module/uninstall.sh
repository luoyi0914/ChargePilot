#!/system/bin/sh
MODDIR=${0%/*}
SUP_PID="$MODDIR/runtime/service.pid"
PIDFILE="$MODDIR/runtime/charged.pid"

# Stop supervisor first so it cannot respawn charged
if [ -f "$SUP_PID" ]; then
  SPID=$(cat "$SUP_PID" 2>/dev/null)
  [ -n "$SPID" ] && kill -TERM "$SPID" 2>/dev/null
fi

# Request graceful shutdown so charged restores OEM defaults cleanly
if [ -f "$PIDFILE" ]; then
  PID=$(cat "$PIDFILE" 2>/dev/null)
  if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
    kill -TERM "$PID" 2>/dev/null
    N=0
    while [ "$N" -lt 4 ] && kill -0 "$PID" 2>/dev/null; do
      sleep 1
      N=$((N + 1))
    done
    if kill -0 "$PID" 2>/dev/null; then
      kill -KILL "$PID" 2>/dev/null
    fi
  fi
fi
rm -rf "$MODDIR/runtime"
