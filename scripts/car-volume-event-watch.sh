#!/bin/sh
# Read-only, 30-second capture of the production volume event on a parked NBT.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
event_file=${1:-/fs/ram3/nbt-aa-native/volume-event}

if test "$#" -gt 1; then
    echo "Usage: sh car-volume-event-watch.sh [event-file]" >&2
    exit 2
fi

if test "$#" -eq 0 && ! test -e "$P/aa-volume-overlay"; then
    echo 'VOLUME_WATCH opt-in flag absent; event publishing is not enabled' >&2
    exit 2
fi

read_event() {
    IFS= read -r event < "$event_file"
}

# Do not count a record left by an earlier adjustment as a new control event.
previous=
if test -r "$event_file" && read_event 2>/dev/null; then
    previous=$event
fi

echo 'VOLUME_WATCH ready; change volume once, then wait at least two seconds between adjustments'
seen=0
i=0
while test "$i" -lt 30; do
    sleep 1 || exit 1
    i=$((i + 1))
    if test -r "$event_file" && read_event 2>/dev/null && test "$event" != "$previous"; then
        printf 'VOLUME_EVENT elapsed=%ss record=%s\n' "$i" "$event"
        previous=$event
        seen=$((seen + 1))
    fi
done

printf 'VOLUME_WATCH finished; observed %s new records\n' "$seen"
if test "$seen" -eq 0; then
    echo 'VOLUME_WATCH no new record; check that nbt_knob started after the flag was enabled' >&2
    exit 1
fi
