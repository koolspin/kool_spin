# Hardware tier: macbook-air

What tools/hardware.sh measured on this machine, newest last (docs/process.md, "Timing: CI and the hardware tier").

## 2026-12-13T20:02:03Z, 157fa6f

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 2.21 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| rescan of 10,000 unchanged files | 0.0253377 s | 2 s |

## 2026-12-14T21:43:33Z, c9c2b71

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 2.40 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| rescan of 10,000 unchanged files | 0.027931 s | 2 s |
| search p50 over 100,000 files | 1.42721 ms | 20 ms |
| search p95 over 100,000 files | 5.60125 ms | 20 ms |
| search slowest over 100,000 files | 7.70521 ms | 20 ms |
