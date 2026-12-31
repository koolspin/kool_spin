# Hardware tier: linux-desktop

What tools/hardware.sh measured on this machine, newest last (docs/process.md, "Timing: CI and the hardware tier").

## 2026-12-13T19:56:42Z, 157fa6f

- **Machine:** Linux 6.8.0-147-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.52 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| rescan of 10,000 unchanged files | 0.0290486 s | 2 s |

## 2026-12-14T20:24:20Z, c1a1568

- **Machine:** Linux 6.8.0-147-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.60 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| rescan of 10,000 unchanged files | 0.0253915 s | 2 s |
| search p50 over 100,000 files | 2.28169 ms | 20 ms |
| search p95 over 100,000 files | 8.84541 ms | 20 ms |
| search slowest over 100,000 files | 13.1978 ms | 20 ms |

## 2026-12-15T23:26:40Z, 919c847

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.17 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1718 ms | 10000 ms |
| analysis stop by signal | 11 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.025587 s | 2 s |
| search p50 over 100,000 files | 2.11398 ms | 20 ms |
| search p95 over 100,000 files | 8.01366 ms | 20 ms |
| search slowest over 100,000 files | 11.1057 ms | 20 ms |

## 2026-12-18T01:57:32Z, b4dd4d8

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.03 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1835 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.110483 s | 2 s |
| rescan of 10,000 unchanged files | 0.0301413 s | 2 s |
| search p50 over 100,000 files | 2.1177 ms | 20 ms |
| search p95 over 100,000 files | 8.1297 ms | 20 ms |
| search slowest over 100,000 files | 11.4374 ms | 20 ms |

## 2026-12-19T01:38:06Z, a79499a

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.78 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1755 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.103546 s | 2 s |
| rescan of 10,000 unchanged files | 0.0301048 s | 2 s |
| search p50 over 100,000 files | 2.19017 ms | 20 ms |
| search p95 over 100,000 files | 8.53783 ms | 20 ms |
| search slowest over 100,000 files | 13.8365 ms | 20 ms |
| journal, a seek written | 196 ms | 400 ms |
| journal, longest between rewrites while playing | 210 ms | 400 ms |

## 2026-12-19T17:49:31Z, 40ee567

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.66 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1794 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.105657 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| read stop by signal | 20 ms | 100 ms |
| read stop by closing the socket | 20 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0254347 s | 2 s |
| search p50 over 100,000 files | 2.16447 ms | 20 ms |
| search p95 over 100,000 files | 8.25614 ms | 20 ms |
| search slowest over 100,000 files | 11.72 ms | 20 ms |
| journal, a seek written | 209 ms | 400 ms |
| journal, longest between rewrites while playing | 207 ms | 400 ms |

## 2026-12-19T22:06:28Z, 084987e

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.60 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1855 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.0728516 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| read stop by signal | 20 ms | 100 ms |
| read stop by closing the socket | 20 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0293545 s | 2 s |
| search p50 over 100,000 files | 2.38764 ms | 20 ms |
| search p95 over 100,000 files | 9.05812 ms | 20 ms |
| search slowest over 100,000 files | 15.0713 ms | 20 ms |
| journal, written once its folder is writable again | 108 ms | 400 ms |
| journal, a seek written | 202 ms | 400 ms |
| journal, longest between rewrites while playing | 205 ms | 400 ms |
| journal, a new session recorded | 2 ms | 400 ms |
| journal, an orphan's deck restored off by | 14.8342 ms | 100 ms |

## 2026-12-20T02:12:45Z, e193f6a

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.68 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1887 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.10593 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| a client killed, playback behind real time | 3.19087 ms | 500 ms |
| a worker killed, playback behind real time | -2.61747 ms | 500 ms |
| a file deleted, playback behind real time | -2.60158 ms | 500 ms |
| read stop by signal | 30 ms | 100 ms |
| read stop by closing the socket | 30 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.029549 s | 2 s |
| search p50 over 100,000 files | 2.32601 ms | 20 ms |
| search p95 over 100,000 files | 8.58558 ms | 20 ms |
| search slowest over 100,000 files | 12.09 ms | 20 ms |
| journal, written once its folder is writable again | 112 ms | 400 ms |
| journal, a seek written | 194 ms | 400 ms |
| journal, longest between rewrites while playing | 208 ms | 400 ms |
| journal, a new session recorded | 2 ms | 400 ms |
| journal, an orphan's deck restored off by | 21.4834 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| supervisor crash, playback behind real time | 3.13393 ms | 500 ms |

## 2026-12-20T07:12:27Z, 662abcf

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.61 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1787 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.104048 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| a client killed, playback behind real time | -2.61343 ms | 500 ms |
| a worker killed, playback behind real time | -1.74831 ms | 500 ms |
| a file deleted, playback behind real time | -2.53632 ms | 500 ms |
| device mode, a 1 s script returned after | 1033.45 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 20 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 3.26653 ms | 50 ms |
| read stop by signal | 30 ms | 100 ms |
| read stop by closing the socket | 31 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0275361 s | 2 s |
| search p50 over 100,000 files | 2.16225 ms | 20 ms |
| search p95 over 100,000 files | 8.17761 ms | 20 ms |
| search slowest over 100,000 files | 11.387 ms | 20 ms |
| journal, written once its folder is writable again | 114 ms | 400 ms |
| journal, a seek written | 213 ms | 400 ms |
| journal, longest between rewrites while playing | 207 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 21.1524 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| supervisor crash, playback behind real time | -1.80404 ms | 500 ms |

## 2026-12-20T18:55:51Z, e72f64b

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.50 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1734 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.106424 s | 2 s |
| worker stop while waiting | 21 ms | 100 ms |
| decode stop by signal | 11 ms | 100 ms |
| device lost, freewheeling after | 106.286 ms | 1000 ms |
| device back, playing after | 104.031 ms | 2000 ms |
| device lost and back, clock off real time | 2.52598 ms | 50 ms |
| device lost and back, worst block off real time | 0.568924 ms | 50 ms |
| no device, off real time after 300 ms | 3.12191 ms | 50 ms |
| a first device, playing after | 115.307 ms | 2000 ms |
| paced backend, off real time after 500 ms | 11.2622 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.13335 ms | 100 ms |
| a client killed, playback behind real time | 3.14941 ms | 500 ms |
| a worker killed, playback behind real time | -2.61065 ms | 500 ms |
| a file deleted, playback behind real time | -2.08849 ms | 500 ms |
| device mode, a 1 s script returned after | 1029.04 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 17 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 4.6981 ms | 50 ms |
| read stop by signal | 31 ms | 100 ms |
| read stop by closing the socket | 31 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.027185 s | 2 s |
| search p50 over 100,000 files | 2.16687 ms | 20 ms |
| search p95 over 100,000 files | 8.27378 ms | 20 ms |
| search slowest over 100,000 files | 12.6986 ms | 20 ms |
| journal, written once its folder is writable again | 106 ms | 400 ms |
| journal, a seek written | 205 ms | 400 ms |
| journal, longest between rewrites while playing | 212 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 16.1416 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.117778 % | 100 % |
| supervisor crash, playback behind real time | 3.19311 ms | 500 ms |

## 2026-12-21T17:03:44Z, 601112c

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.75 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1772 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.107146 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| device lost, freewheeling after | 109.358 ms | 1000 ms |
| device back, playing after | 110.062 ms | 2000 ms |
| device lost and back, clock off real time | 5.92953 ms | 50 ms |
| device lost and back, worst block off real time | 1.38704 ms | 50 ms |
| no device, off real time after 300 ms | 3.03475 ms | 50 ms |
| a first device, playing after | 115.321 ms | 2000 ms |
| paced backend, off real time after 500 ms | 11.8869 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.11227 ms | 100 ms |
| a client killed, playback behind real time | -2.61188 ms | 500 ms |
| a worker killed, playback behind real time | -2.65102 ms | 500 ms |
| a file deleted, playback behind real time | 3.15534 ms | 500 ms |
| device mode, a 1 s script returned after | 1026.59 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 21 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 0.723652 ms | 50 ms |
| read stop by signal | 30 ms | 100 ms |
| read stop by closing the socket | 30 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0295929 s | 2 s |
| search p50 over 100,000 files | 2.29823 ms | 20 ms |
| search p95 over 100,000 files | 8.94407 ms | 20 ms |
| search slowest over 100,000 files | 13.1683 ms | 20 ms |
| journal, written once its folder is writable again | 106 ms | 400 ms |
| journal, a seek written | 194 ms | 400 ms |
| journal, longest between rewrites while playing | 207 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 20.0081 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.127359 % | 100 % |
| supervisor crash, playback behind real time | 3.19089 ms | 500 ms |

## 2026-12-28T04:40:03Z, f9d3f74

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.58 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1794 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.108276 s | 2 s |
| worker stop while waiting | 20 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| device lost, freewheeling after | 108.611 ms | 1000 ms |
| device back, playing after | 108.648 ms | 2000 ms |
| device lost and back, clock off real time | 5.58436 ms | 50 ms |
| device lost and back, worst block off real time | 1.47642 ms | 50 ms |
| no device, off real time after 300 ms | 0.875055 ms | 50 ms |
| a first device, playing after | 113.563 ms | 2000 ms |
| paced backend, off real time after 500 ms | 11.8223 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.13408 ms | 100 ms |
| a client killed, playback behind real time | 3.67188 ms | 500 ms |
| a worker killed, playback behind real time | 3.19736 ms | 500 ms |
| a file deleted, playback behind real time | -2.61056 ms | 500 ms |
| device mode, a 1 s script returned after | 1031.66 ms | 3000 ms |
| device mode, played of a 1 s script | 1034.67 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 24 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 7.68193 ms | 50 ms |
| read stop by signal | 30 ms | 100 ms |
| read stop by closing the socket | 30 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0280804 s | 2 s |
| search p50 over 100,000 files | 2.2171 ms | 20 ms |
| search p95 over 100,000 files | 8.28908 ms | 20 ms |
| search slowest over 100,000 files | 12.1762 ms | 20 ms |
| journal, written once its folder is writable again | 106 ms | 400 ms |
| journal, a seek written | 197 ms | 400 ms |
| journal, longest between rewrites while playing | 205 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 24.585 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.1485 % | 100 % |
| supervisor crash, playback behind real time | 3.19468 ms | 500 ms |
| waveforms at 3840 x 800 p50 | 0.674893 ms | 4 ms |
| waveforms at 3840 x 800 p99 | 1.95243 ms | 4 ms |

## 2026-12-31T02:28:02Z, d7c288f

- **Machine:** Linux 6.8.0-155-generic x86_64; AMD Ryzen 7 7840HS w/ Radeon 780M Graphics; on mains (no battery); load 0.98 when it started.
- **Result:** every [hardware] test passed.

| Measurement | Value | Limit |
|---|---|---|
| analysis of a 6-minute track | 1803 ms | 10000 ms |
| analysis stop by signal | 10 ms | 100 ms |
| analysis stop by closing the socket | 10 ms | 100 ms |
| analyze with nothing to do, 10,000 tracks | 0.108008 s | 2 s |
| worker stop while waiting | 21 ms | 100 ms |
| decode stop by signal | 10 ms | 100 ms |
| device lost, freewheeling after | 108.091 ms | 1000 ms |
| device back, playing after | 109.453 ms | 2000 ms |
| device lost and back, clock off real time | 5.83344 ms | 50 ms |
| device lost and back, worst block off real time | 4.07632 ms | 50 ms |
| no device, off real time after 300 ms | 0.615296 ms | 50 ms |
| a first device, playing after | 114.286 ms | 2000 ms |
| paced backend, off real time after 500 ms | 11.8492 ms | 50 ms |
| paced backend, 200 ms caught up after | 1.10953 ms | 100 ms |
| a client killed, playback behind real time | 3.22939 ms | 500 ms |
| a worker killed, playback behind real time | -2.6229 ms | 500 ms |
| a file deleted, playback behind real time | -2.24176 ms | 500 ms |
| device mode, a 1 s script returned after | 1023.2 ms | 3000 ms |
| device mode, played of a 1 s script | 1024 ms | 1250 ms |
| device mode, late blocks | 0 blocks | 0 blocks |
| device mode, returned after a stop | 25 ms | 500 ms |
| miniaudio device, off real time after 500 ms | 0.198687 ms | 50 ms |
| read stop by signal | 30 ms | 100 ms |
| read stop by closing the socket | 30 ms | 100 ms |
| rescan of 10,000 unchanged files | 0.0252561 s | 2 s |
| search p50 over 100,000 files | 2.19523 ms | 20 ms |
| search p95 over 100,000 files | 8.33791 ms | 20 ms |
| search slowest over 100,000 files | 13.31 ms | 20 ms |
| journal, written once its folder is writable again | 105 ms | 400 ms |
| journal, a seek written | 193 ms | 400 ms |
| journal, longest between rewrites while playing | 208 ms | 400 ms |
| journal, a new session recorded | 3 ms | 400 ms |
| journal, an orphan's deck restored off by | 20.9291 ms | 100 ms |
| orphan stopped, sound missing from its recording | 0 frames | 0 frames |
| render core, late blocks of 100 that do nothing | 0 blocks | 0 blocks |
| render core, peak load of blocks that do nothing | 0.122288 % | 100 % |
| supervisor crash, playback behind real time | 3.17093 ms | 500 ms |
| waveforms at 3840 x 800 p50 | 0.672242 ms | 4 ms |
| waveforms at 3840 x 800 p99 | 1.90281 ms | 4 ms |
