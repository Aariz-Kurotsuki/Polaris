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

Not measured yet.
