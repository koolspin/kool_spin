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

## 2026-12-16T00:45:02Z, caeef60

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 5.20 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1358 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.027874 s | 2 s |
| search p50 over 100,000 files | 1.42633 ms | 20 ms |
| search p95 over 100,000 files | 5.58792 ms | 20 ms |
| search slowest over 100,000 files | 7.69842 ms | 20 ms |

## 2026-12-17T23:31:53Z, effd74c

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 0.48 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1353 ms | 10000 ms |
| analysis stop by signal | 11 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.12692 s | 2 s |
| rescan of 10,000 unchanged files | 0.032151 s | 2 s |
| search p50 over 100,000 files | 1.42158 ms | 20 ms |
| search p95 over 100,000 files | 5.60233 ms | 20 ms |
| search slowest over 100,000 files | 7.72312 ms | 20 ms |

## 2026-12-19T03:58:07Z, ecbb47e

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.11 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1307 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.125664 s | 2 s |
| rescan of 10,000 unchanged files | 0.0303817 s | 2 s |
| search p50 over 100,000 files | 1.40371 ms | 20 ms |
| search p95 over 100,000 files | 5.50342 ms | 20 ms |
| search slowest over 100,000 files | 7.55292 ms | 20 ms |
| journal, a seek written | 211 ms | 400 ms |
| journal, longest between rewrites while playing | 212 ms | 400 ms |

## 2026-12-19T19:32:50Z, 3e48d72

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 12.11 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1313 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.125453 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228295 s | 2 s |
| search p50 over 100,000 files | 1.40833 ms | 20 ms |
| search p95 over 100,000 files | 5.50867 ms | 20 ms |
| search slowest over 100,000 files | 7.55558 ms | 20 ms |
| journal, a seek written | 198 ms | 400 ms |
| journal, longest between rewrites while playing | 212 ms | 400 ms |

## 2026-12-19T22:58:03Z, b387615

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.44 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1308 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.128141 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 11 ms | 100 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228515 s | 2 s |
| search p50 over 100,000 files | 1.40583 ms | 20 ms |
| search p95 over 100,000 files | 5.531 ms | 20 ms |
| search slowest over 100,000 files | 7.59421 ms | 20 ms |
| journal, written once its folder is writable again | 109 ms | 400 ms |
| journal, a seek written | 196 ms | 400 ms |
| journal, longest between rewrites while playing | 207 ms | 400 ms |
| journal, a new session recorded | 4 ms | 400 ms |
| journal, an orphan's deck restored off by | 22.0907 ms | 100 ms |

## 2026-12-20T02:35:42Z, 1bab4a6

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.53 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1330 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.12561 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| a client killed, playback behind real time | -3.4982 ms | 500 ms |
| a worker killed, playback behind real time | 4.8164 ms | 500 ms |
| a file deleted, playback behind real time | -3.50162 ms | 500 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228707 s | 2 s |
| search p50 over 100,000 files | 1.40521 ms | 20 ms |
| search p95 over 100,000 files | 5.52862 ms | 20 ms |
| search slowest over 100,000 files | 7.56571 ms | 20 ms |
| journal, written once its folder is writable again | 110 ms | 400 ms |
| journal, a seek written | 201 ms | 400 ms |
| journal, longest between rewrites while playing | 211 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 20.6492 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| supervisor crash, playback behind real time | -3.75108 ms | 500 ms |
