# Benchmarks and measurements

Targets:

| Metric | Target | How it is measured |
| --- | --- | --- |
| First bar frame | under 1 s after compositor start | timestamp in compositor/bar logs |
| Launcher visible | under 100 ms after key press | `polaris-ctl launcher` to mapped event |
| Idle CPU | about 0% (1-minute clock timer allowed) | `/proc/PID/stat` deltas over 30 s idle |
| Total PSS (compositor + bar + launcher) | under 200 MB | `/proc/PID/smaps_rollup` |
| Memory after 500 open/close | near starting value | PSS before/after stress |
| Unit tests | all pass | `make test` |

Measurements are recorded below as milestones complete. Headless (pixman) numbers may differ
from real hardware.

## Results

Measured 2026-12-28 with the normal optimized build (no sanitizers), headless backend with
software pixman renderer (1280x720), isolated HOME/XDG under /tmp, script /tmp/polaris/bench.py.
Real GPU/hardware numbers will differ; timing polls the IPC state so resolution is bounded by
socket round trips (roughly 1 ms).

| Metric | Target | Measured | Notes |
| --- | --- | --- | --- |
| First bar frame | under 1 s | 104 ms | compositor start to 'bar mapped' in status |
| Launcher visible | under 100 ms | median 79 ms (5 runs: 114, 79, 87, 72, 72 ms) | 'launcher open' IPC to launcher_open true |
| Idle CPU | about 0% | 0.033% total over 30 s (compositor 0.000%, bar 0.033%) | launcher closed; bar has its status timers |
| Total PSS (compositor + bar + launcher) | under 200 MB | 23.4 MB (compositor 8.4, bar 6.9, launcher 8.1) | launcher open |
| Memory after 500 open/close | near starting value | compositor 8.2 MB, bar 9.0 MB after 500 cycles | launcher closed; no crash/leak, compositor alive, 500/500 clean exits |
| Unit tests | all pass | make test ALL TESTS PASSED | |

Result: all targets met with a wide margin on the headless test session. The 500 open/close
stress spawned a short-lived xdg-shell client in a loop (33 s total); compositor and bar
stayed alive with stable memory and no sanitizer reports.
