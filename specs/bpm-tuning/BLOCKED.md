# Blocked: bpm-tuning, finishing the feature (pass 7)

## What I was doing

Every task in `plan.md` is ticked, so pass 7 ran "Finish the feature": the complete suite, acceptance tests included, before writing `pr-description.md`.

## What stopped me

169 tests fail in each of `debug`, `asan`, and `rtsan`, the same ones in all three. The sandbox blocks Unix sockets, and all of them need one:

- 168 acceptance tests from earlier features, the same number that passes 1 to 6 saw fail;
- one other test, "Supervisor signals: none interrupts real-time code".

In `debug`'s log, all but 10 say `can't open the supervisor socket: Operation not permitted`, or fail waiting for the socket to appear. I read the other 10: each fails when the test itself opens a socket or a session, or because `kool_spin` never started ("ks-play: no kool_spin", four "Supervisor socket: …", two "State locks: …", "Hang: a heartbeat that never starts gets a grace period", "Supervisor crash: a reused slot isn't mistaken for ours", and "Journal write: no state folder").

`CLAUDE.md` says that this isn't the loop's to fix, and to write this file rather than retry. The handoff needs every test to pass, so I haven't written `pr-description.md`.

**These tests matter to this branch:** some of the 168 run the changed analyzer in a real worker ("Library jobs: analyzing a file", "ks-library analyze-file", "ks-library analyze: real files"), and the loop has never seen them pass with it. The spec says that the prototype passed the whole `release` suite, but the loop's code isn't the prototype's.

## What passed

- **`debug`:** every other test, among them all 19 BPM ones. "The tuning half" and "slow tracks" ran on the audio folder, and didn't skip.
- **`asan` and `rtsan`:** every other test. `asan` reported nothing, and `rtsan` only what its canary guardrail provokes on purpose.
- **`tools/lint.sh`:** clean.
- **Not run in this pass:** `tsan`, macOS, and the fuzz targets. Pass 3 ran both of this feature's fuzz targets clean, and the source hasn't changed since.

## What I need from the maintainer

Outside the sandbox, on this branch:

    cmake --workflow --preset debug
    cmake --workflow --preset asan
    cmake --workflow --preset rtsan

Then:

- **If they pass:** replace this file with a note in `plan.md` that they did, commit it, and run the loop again. Its next pass can then write `pr-description.md`, without needing those tests to pass in the sandbox.
- **If one fails:** add it to `plan.md` as an unchecked task, delete this file, commit, and run the loop again.

The spec's requirement 15 (the held-out half, the golden values, the baselines, and the hardware tier) is still to do, after the loop.
