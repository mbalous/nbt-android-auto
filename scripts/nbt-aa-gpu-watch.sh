#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Valentin Radu
# Adapted from Valinet's gpu-watch; snapshots use the fork's bounded incident collector.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
LOCK=/fs/ram3/nbt-aa-gpu-watch.lock
CAPTURED=/fs/ram3/nbt-aa-gpu-captured

if test ! -e "$P/gpu-watch" || test ! -e "$P/incident-logging"; then
  echo 'GPU watcher requires gpu-watch and incident-logging' >&2
  exit 1
fi
if ! mkdir "$LOCK" 2>/dev/null; then
  echo 'GPU watcher already active or lock remains until reboot' >&2
  exit 1
fi
cleanup() {
  if test -n "$WATCH_PID"; then
    kill "$WATCH_PID" 2>/dev/null
    wait "$WATCH_PID" 2>/dev/null
  fi
  rm -f "$LOCK/events"
  rmdir "$LOCK" || echo 'cannot remove GPU watcher lock' >&2
}
trap cleanup 0
trap 'exit 1' 1 2 15
if ! mkfifo "$LOCK/events"; then echo 'cannot create GPU watcher FIFO' >&2; exit 1; fi
sloginfo -s 2 > "$LOCK/events" &
WATCH_PID=$!
base=$(awk '/NvGpuNotifierWait|Notifier wait timeout|stuck semaphore/ { n++ } END { print n+0 }' < "$LOCK/events")
count_status=$?
wait "$WATCH_PID"
log_status=$?
WATCH_PID=
if test "$count_status" -ne 0 || test "$log_status" -ne 0; then
  echo 'GPU watcher cannot read initial system log' >&2
  exit 1
fi
sloginfo -w -s 2 > "$LOCK/events" &
WATCH_PID=$!
seen=0
while IFS= read -r line; do
  case "$line" in
    *NvGpuNotifierWait*|*'Notifier wait timeout'*|*'stuck semaphore'*)
      seen=$((seen + 1))
      if test "$seen" -le "$base" || test -e "$CAPTURED"; then continue; fi
      if test ! -e "$P/gpu-watch" || test ! -e "$P/incident-logging"; then continue; fi
      if sh "$P/incident.sh" gpu-hang 0 'NVRM graphics wait detected'; then
        if ! touch "$CAPTURED"; then echo 'cannot mark GPU capture complete' >&2; exit 1; fi
      else
        echo 'GPU incident capture failed; watcher stopped' >&2
        exit 1
      fi
      ;;
  esac
done < "$LOCK/events"
wait "$WATCH_PID"
WATCH_PID=
echo 'GPU system-log stream ended' >&2
exit 1
