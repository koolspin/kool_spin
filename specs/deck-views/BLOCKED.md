# Blocked: deck-views, finishing the feature (loop pass 8 after the review)

## What I was doing

Every task in `plan.md` is ticked, so this pass ran "Finish the feature": the complete suites, acceptance tests included, before writing `pr-description.md`.

## What stopped me

The complete suites can't pass in the loop's sandbox, which blocks Unix sockets. These need one, for `kool_spin`, a private PipeWire, or an X server:

| Preset | Tests | Failed | Of those, acceptance |
|---|---|---|---|
| `debug` | 1,275 | 223 | 216 |
| `asan` | 1,270 | 223 | 216 |
| `rtsan` | 1,199 | 203 | 200 |

- **No failure is new.** By name, `debug`'s 216 all failed before pass 1 too, and the other 7 are the ones that the plan's **Learnings** list from before pass 1. Nothing fails in `asan` or `rtsan` that doesn't fail in `debug`.
- **Three are this feature's:** "Deck views: the crossfader's sides", "Deck views: a real session", and "Renderer: two rows". The first two stop at `can't open the supervisor socket: Operation not permitted`, and the third because its X server never becomes ready.

`CLAUDE.md` says that this isn't the loop's to fix, and to write this file rather than retry. The handoff needs every test to pass, so I haven't written `pr-description.md`.

**These tests matter to this branch.** The loop has never seen any of them pass with its code:

- "Deck views: a real session" is the only test of the new window against a real engine.
- The earlier steps' window tests ("Waveform window: …", "Keys: back from a field", and those of `ui-process`) find items by name in a window that has been rebuilt. "Waveform window: follows the engine" is also the check that the cue point's mark moves with the waveform (requirement 11).

## What passed

- **The feature's other 14 acceptance tests:** all 14 in `debug` and `asan`. `rtsan` has no UI, so there it's the 8 of the model.
- **Every other test** in the three presets, but for those that skip themselves, such as the `[hardware]` ones.
- **`tools/lint.sh`:** clean.
- **Not run:** `release`, `tsan`, the fuzz targets, and macOS.

## What I need from the maintainer

Outside the sandbox, on this branch:

    cmake --workflow --preset debug
    cmake --workflow --preset asan
    cmake --workflow --preset rtsan

Then:

- **If they pass:** delete this file, add a note to `plan.md` that they did, and at which commit, commit both, and run the loop again. Its next pass can then write `pr-description.md`, without needing those tests to pass in the sandbox.
- **If one fails:** add it to `plan.md` as an unchecked task, with the failure's output, delete this file, commit, and run the loop again.

The two `[manual]` criteria, the display's refresh rate and a mix on both machines, are still to do after that.
