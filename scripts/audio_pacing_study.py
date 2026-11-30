#!/usr/bin/env python3
"""Deterministic, developer-only model; this does not execute the A2I writer."""
import json
from collections import deque
from pathlib import Path

RATE_PER_MS = 48
PREBUFFER = 4800
MAX_QUEUE = 24000
CUT_TO = 9600
DURATION_MS = 10000


def simulate(size, slots, paced, blackout_ms):
    packet = size // 4
    packet_ms = size // 4 * 1000 // 48000
    source = deque()
    device = deque()
    queued = primed = polls = wakeups = writes = 0
    dry = cut = device_dry = latency_frames = 0
    latency_total = latency_max = queue_total = queue_max = 0
    waiting = True
    next_wake = last_write = 0
    for now in range(DURATION_MS):
        if now % 10 == 0:
            source.append([480, now])
            queued += 480
            if queued > MAX_QUEUE:
                drop = queued - CUT_TO
                cut += drop
                queued -= drop
                while drop:
                    n = min(drop, source[0][0])
                    source[0][0] -= n
                    drop -= n
                    if not source[0][0]:
                        source.popleft()

        if now:
            remaining = RATE_PER_MS
            while remaining and device:
                n = min(remaining, device[0])
                device[0] -= n
                remaining -= n
                if not device[0]:
                    device.popleft()
            device_dry += remaining

        stalled = blackout_ms and now >= 2000 and (now - 2000) % 2000 < blackout_ms
        if not stalled and now >= next_wake:
            wakeups += 1
            if primed >= 2 and paced and last_write + packet_ms - 2 - now > 1:
                next_wake = last_write + packet_ms - 2
            else:
                if primed >= 2:
                    polls += 1
                if len(device) >= slots:
                    next_wake = now + (1 if primed >= 2 else 2)
                else:
                    ahead = sum(device)
                    remaining = packet
                    offset = 0
                    while remaining:
                        if waiting:
                            if queued < PREBUFFER:
                                break
                            waiting = False
                        if not queued:
                            waiting = True
                            dry += 1
                            break
                        n = min(remaining, source[0][0])
                        # Each arrival is a 10 ms block; this estimates its midpoint age.
                        latency = now - source[0][1] + (ahead + offset + n / 2) / RATE_PER_MS - 5
                        latency_total += latency * n
                        latency_frames += n
                        latency_max = max(latency_max, latency)
                        source[0][0] -= n
                        queued -= n
                        remaining -= n
                        offset += n
                        if not source[0][0]:
                            source.popleft()
                    device.append(packet)
                    primed += 1
                    writes += 1
                    last_write = now
                    next_wake = now
        queue_total += queued
        queue_max = max(queue_max, queued)
    return {
        "packet_bytes": size, "buffers": slots, "paced": paced, "blackout_ms": blackout_ms,
        "writer_wakeups": wakeups, "notification_polls": polls, "writes": writes,
        "source_dry_events": dry, "source_cut_frames": cut, "device_dry_frames": device_dry,
        "mean_queue_frames": round(queue_total / DURATION_MS, 1), "max_queue_frames": queue_max,
        "estimated_mean_latency_ms": round(latency_total / latency_frames, 1) if latency_frames else None,
        "estimated_max_latency_ms": round(latency_max, 1),
    }


def main():
    results = [simulate(size, slots, paced, delay)
               for delay in (0, 8, 30)
               for size, slots, paced in ((1024, 2, False), (4096, 2, True), (4096, 3, True))]
    assert all(r["writes"] and r["estimated_mean_latency_ms"] is not None for r in results)
    assert results[1]["writer_wakeups"] < results[0]["writer_wakeups"]
    output = Path("build/audio-pacing-study.json")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(results, indent=2) + "\n")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
