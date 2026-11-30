# CI audio pacing study

`scripts/audio_pacing_study.py` compares the current `aa_media_out.cpp` 1024-byte,
two-buffer, 1 ms polling writer with models of Valinet's 4096-byte, two- and three-buffer
writer and its timed sleep (`39c35e3`, `37c7e22`). The simulated media stream uses the
fork's 48 kHz stereo output, 100 ms prebuffer, 500 ms queue limit and 200 ms cut target.
The phone contributes 10 ms of audio every 10 ms; the modeled device consumes at a
constant rate and returns a buffer only after playing it. The writer initially primes
two packets in all configurations. Each simulation lasts 10 seconds, with either no
delay or a periodic 8 ms or 30 ms writer blackout every two seconds. Within each tick
the writer can issue multiple calls before sleeping, as in the actual loop.

The CI artifact records modeled writer wakeups and notification polls, writes, stream
queue levels, queue cuts, source and device underruns, and estimated input-to-playback
latency. Latency uses 1 ms ticks and the midpoint of each 10 ms input block. Initial
prebuffer silence is not counted as a device underrun; empty device time after playback
starts is. These are synthetic comparisons, not measured head-unit performance.

The model does not execute the production writer, simulate phone ACK pacing, real A2I
notifications, multiple streams, CPU contention, or OS scheduler fairness. Delays stand
in for scheduling interference; no real-time scheduling is enabled or benchmarked.
Larger buffers trade CPU wakeups for latency and may absorb delays differently. Host
results cannot establish actual A2I behavior, in-car responsiveness or starvation;
separately authorized parked vehicle evaluation is needed before changing defaults.
The study is not included in the installer payload and changes no production settings.
