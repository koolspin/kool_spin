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

## 2026-12-20T17:23:34Z, afde145

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.91 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1304 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.185555 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| a client killed, playback behind real time | 1.94166 ms | 500 ms |
| a worker killed, playback behind real time | -3.50895 ms | 500 ms |
| a file deleted, playback behind real time | -3.49929 ms | 500 ms |
| device mode, a 1 s script returned after | 1028.59 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 10 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 5.16087 ms | 50 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0278131 s | 2 s |
| search p50 over 100,000 files | 1.39308 ms | 20 ms |
| search p95 over 100,000 files | 5.47946 ms | 20 ms |
| search slowest over 100,000 files | 7.56967 ms | 20 ms |
| journal, written once its folder is writable again | 112 ms | 400 ms |
| journal, a seek written | 191 ms | 400 ms |
| journal, longest between rewrites while playing | 208 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 15.1105 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| supervisor crash, playback behind real time | 0.43962 ms | 500 ms |

## 2026-12-20T20:43:10Z, b8c63ca

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 7.13 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1331 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.1256 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| device lost, freewheeling after | 108.477 ms | 1000 ms |
| device back, playing after | 105.706 ms | 2000 ms |
| device lost and back, clock off real time | 5.04263 ms | 50 ms |
| device lost and back, worst block off real time | 0.478292 ms | 50 ms |
| no device, off real time after 300 ms | 3.43558 ms | 50 ms |
| a first device, playing after | 112.197 ms | 2000 ms |
| paced backend, off real time after 500 ms | 6.96021 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.28529 ms | 100 ms |
| a client killed, playback behind real time | 0.13637 ms | 500 ms |
| a worker killed, playback behind real time | -3.47845 ms | 500 ms |
| a file deleted, playback behind real time | 2.30504 ms | 500 ms |
| device mode, a 1 s script returned after | 1030.06 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 20 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 0.168584 ms | 50 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228256 s | 2 s |
| search p50 over 100,000 files | 1.40554 ms | 20 ms |
| search p95 over 100,000 files | 5.55092 ms | 20 ms |
| search slowest over 100,000 files | 7.61688 ms | 20 ms |
| journal, written once its folder is writable again | 108 ms | 400 ms |
| journal, a seek written | 201 ms | 400 ms |
| journal, longest between rewrites while playing | 209 ms | 400 ms |
| journal, a new session recorded | 4 ms | 400 ms |
| journal, an orphan's deck restored off by | 18.7184 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.0761719 % | 100 % |
| supervisor crash, playback behind real time | 1.43029 ms | 500 ms |

## 2026-12-21T17:42:59Z, efb95f6

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 4.33 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1348 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.12571 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| device lost, freewheeling after | 111.975 ms | 1000 ms |
| device back, playing after | 109.265 ms | 2000 ms |
| device lost and back, clock off real time | 10.5092 ms | 50 ms |
| device lost and back, worst block off real time | 5.307 ms | 50 ms |
| no device, off real time after 300 ms | 1.86388 ms | 50 ms |
| a first device, playing after | 118.116 ms | 2000 ms |
| paced backend, off real time after 500 ms | 6.95671 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.28204 ms | 100 ms |
| a client killed, playback behind real time | 2.33429 ms | 500 ms |
| a worker killed, playback behind real time | -0.0366724 ms | 500 ms |
| a file deleted, playback behind real time | 1.75491 ms | 500 ms |
| device mode, a 1 s script returned after | 1031.17 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 21 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 0.228166 ms | 50 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228633 s | 2 s |
| search p50 over 100,000 files | 1.39833 ms | 20 ms |
| search p95 over 100,000 files | 5.53046 ms | 20 ms |
| search slowest over 100,000 files | 7.65692 ms | 20 ms |
| journal, written once its folder is writable again | 108 ms | 400 ms |
| journal, a seek written | 203 ms | 400 ms |
| journal, longest between rewrites while playing | 210 ms | 400 ms |
| journal, a new session recorded | 4 ms | 400 ms |
| journal, an orphan's deck restored off by | 22.1951 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.185156 % | 100 % |
| supervisor crash, playback behind real time | -0.332963 ms | 500 ms |

## 2026-12-28T04:36:44Z, 03a6c10

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.01 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1326 ms | 10000 ms |
| analysis stop by signal | 12 ms | 100 ms |
| analysis stop by closing the socket | 12 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.125661 s | 2 s |
| worker stop while waiting | 23 ms | 100 ms |
| decode stop by signal | 11 ms | 100 ms |
| device lost, freewheeling after | 110.762 ms | 1000 ms |
| device back, playing after | 110.465 ms | 2000 ms |
| device lost and back, clock off real time | 8.56212 ms | 50 ms |
| device lost and back, worst block off real time | 3.33592 ms | 50 ms |
| no device, off real time after 300 ms | 2.69858 ms | 50 ms |
| a first device, playing after | 117.593 ms | 2000 ms |
| paced backend, off real time after 500 ms | 6.95675 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.29121 ms | 100 ms |
| a client killed, playback behind real time | -4.6402 ms | 500 ms |
| a worker killed, playback behind real time | 0.870287 ms | 500 ms |
| a file deleted, playback behind real time | -0.541213 ms | 500 ms |
| device mode, a 1 s script returned after | 1028.97 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 21 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 6.31858 ms | 50 ms |
| read stop by signal | 12 ms | 100 ms |
| read stop by closing the socket | 12 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0228672 s | 2 s |
| search p50 over 100,000 files | 1.41675 ms | 20 ms |
| search p95 over 100,000 files | 5.54867 ms | 20 ms |
| search slowest over 100,000 files | 7.61137 ms | 20 ms |
| journal, written once its folder is writable again | 108 ms | 400 ms |
| journal, a seek written | 197 ms | 400 ms |
| journal, longest between rewrites while playing | 209 ms | 400 ms |
| journal, a new session recorded | 4 ms | 400 ms |
| journal, an orphan's deck restored off by | 25.0667 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.0789094 % | 100 % |
| supervisor crash, playback behind real time | 4.22544 ms | 500 ms |
| waveforms at 3840 x 800 p50 | 0.619417 ms | 4 ms |
| waveforms at 3840 x 800 p99 | 0.914625 ms | 4 ms |

## 2026-12-31T02:22:25Z, d7c288f

- **Machine:** macOS 26.6 arm64; Apple M5; on mains; load 1.33 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1333 ms | 10000 ms |
| analysis stop by signal | 15 ms | 100 ms |
| analysis stop by closing the socket | 15 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.119521 s | 2 s |
| worker stop while waiting | 27 ms | 100 ms |
| decode stop by signal | 12 ms | 100 ms |
| device lost, freewheeling after | 111.33 ms | 1000 ms |
| device back, playing after | 105.412 ms | 2000 ms |
| device lost and back, clock off real time | 8.59958 ms | 50 ms |
| device lost and back, worst block off real time | 4.86367 ms | 50 ms |
| no device, off real time after 300 ms | 1.60279 ms | 50 ms |
| a first device, playing after | 119.365 ms | 2000 ms |
| paced backend, off real time after 500 ms | 1.96596 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.537 ms | 100 ms |
| a client killed, playback behind real time | 1.15405 ms | 500 ms |
| a worker killed, playback behind real time | 4.66945 ms | 500 ms |
| a file deleted, playback behind real time | 0.140704 ms | 500 ms |
| device mode, a 1 s script returned after | 1029.27 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 27 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 6.46212 ms | 50 ms |
| read stop by signal | 15 ms | 100 ms |
| read stop by closing the socket | 15 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.021334 s | 2 s |
| search p50 over 100,000 files | 1.38538 ms | 20 ms |
| search p95 over 100,000 files | 5.51742 ms | 20 ms |
| search slowest over 100,000 files | 7.81883 ms | 20 ms |
| journal, written once its folder is writable again | 112 ms | 400 ms |
| journal, a seek written | 201 ms | 400 ms |
| journal, longest between rewrites while playing | 212 ms | 400 ms |
| journal, a new session recorded | 5 ms | 400 ms |
| journal, an orphan's deck restored off by | 17.138 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.288666 % | 100 % |
| supervisor crash, playback behind real time | 4.78007 ms | 500 ms |
| waveforms at 3840 x 800 p50 | 0.605834 ms | 4 ms |
| waveforms at 3840 x 800 p99 | 1.61862 ms | 4 ms |
