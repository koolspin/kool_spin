# Blocked: library-core, finishing the feature (pass 12)

## What I was doing

Every task in `plan.md` is ticked, so pass 12 ran "Finish the feature": the complete workflows, acceptance tests included, before writing `pr-description.md`.

## What stopped me

`cmake --workflow --preset debug` fails 135 tests, all acceptance tests from earlier phases that start `kool_spin` or open a Unix socket (Supervisor socket, State locks, State orphan, Relaunch, Supervisor crash, Supervisor tracks, client rings, `ks-play: an engine without kool_spin`, and the like). Every one fails before it checks anything, with:

    kool_spin: can't open the supervisor socket: Operation not permitted

That is the sandbox blocking Unix sockets, as `CLAUDE.md` describes; it isn't the loop's to fix. This branch doesn't touch the supervisor, the engine, or the socket code (its only change outside `ks::library` and `ks-library` is `describe()`'s new defaulted `option` parameter in `src/ipc/state_dir.cpp`, task 2).

## What passed

- `debug`: every test matching `Library`/`ks-library`/`library`, unit and acceptance, passes (59 of 59), including all 21 library-core acceptance tests. Every non-acceptance test passes (pass 11: 307).
- `asan` and `rtsan`: every non-acceptance test passes (pass 11: 307 and 309), and all 21 library-core acceptance tests pass in each (pass 11).
- `tsan`: the library tests pass; `fuzz`: `ks_library_args_fuzz` builds and passes (pass 11).
- `tools/lint.sh` is clean (pass 11).

The `asan` and `rtsan` full workflows weren't rerun in pass 12: they would fail the same socket tests.

## What I need from the maintainer

Run outside the sandbox:

    cmake --workflow --preset debug
    cmake --workflow --preset asan
    cmake --workflow --preset rtsan
    tools/lint.sh

If they pass, remove this file and run one more pass (or write `pr-description.md` by hand); the next pass will find every task ticked and, told the socket tests pass outside the sandbox, can write `pr-description.md`. If anything fails, add it to the plan as a task.
