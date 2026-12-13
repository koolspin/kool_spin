# Development process

kool_spin is built AI-first, in two ways:

- **Interactively:** the maintainer works with Claude Code in a session, reviewing each step. Used for risky core code (real-time and lock-free code, shared memory, crash recovery), for design, and for writing specs and acceptance tests.
- **Build loops:** unattended Claude Code runs that implement a well-specified feature one task at a time, checked by tests the maintainer has already approved. Used for breadth work with a clear "done".

Each phase in the [roadmap](roadmap.md) says which parts are built which way.

## The workflow for one feature

| Step | Who | Produces |
|---|---|---|
| 1. Spec | Maintainer and Claude, interactively | `specs/<feature>/spec.md`, from `specs/_template/spec.md` |
| 2. Acceptance tests | Claude, interactively; the maintainer reviews | `tests/acceptance/<feature>/`, one test for each `[auto]` criterion |
| 3. Plan | A loop, in planning mode (one pass) | `specs/<feature>/plan.md`, which the maintainer skims |
| 4. Build | A loop, in build mode (one pass per task) | Commits, each leaving every check passing |
| 5. Handoff | The loop's last pass | `specs/<feature>/pr-description.md` |
| 6. Review | Maintainer | Checks the `[manual]` and `[hardware]` criteria, pushes, opens the pull request, merges |

Steps 1 and 2 are committed on the feature's branch before any loop runs. Once they're approved, the spec and the acceptance tests are protected: a loop can't change what "done" means.

## Files for a feature

```
specs/<feature>/
  spec.md              requirements and acceptance criteria (protected)
  plan.md              the loop's task list, ticked off pass by pass
  BLOCKED.md           only when the loop is stuck: what it needs from the maintainer
  pr-description.md    the loop's handoff
tests/acceptance/<feature>/   acceptance tests (protected)
```

## Tests that run processes

Acceptance tests start real processes, and CI runs them on shared machines that can pause any of them for hundreds of milliseconds. A test that passes on a quiet machine and fails on a busy one has a bug, in the test or in kool_spin. Each rule below comes from a failure CI has had.

- **Wait for an event, not for time.** Use `eventually()` on the condition, a message, a log line, or a process ending, never a sleep followed by a single check that something has happened. A sleep is right only to show that something *doesn't* happen for a while ("not rewritten for 10 intervals"), or to let playback run.
- **Take a baseline once it stands still.** A descriptor count, a file's status, or the journal read just after a burst of activity can catch something on its way out: a decode worker's descriptors, a write in flight. Read it until two reads some time apart agree (`steady_descriptors()` in `restart_support.h`).
- **Never look once for something temporary to be gone.** For a temporary file, a process, or a descriptor, wait for it to go, or first reach a state in which it can't exist. For example, look for `session.journal.tmp` only once the journal shows the deck paused.
- **Expect a process to vanish mid-read.** `/proc/<pid>/...` can disappear between checking that the process exists and reading. libstdc++ throws when `read()` fails with `ESRCH`, whatever the stream's exception mask, so a helper that reads `/proc` treats a failed read as the process gone.
- **Never read what `SIGKILL` may have torn.** A process killed mid-write leaves a seqlock slot or a file half-written. Read only what reads whole, and require at least one, or stop the writer cleanly first.
- **Give a seqlock read time.** A writer that is preempted in the middle of a write holds every read off for as long as it's stopped, so one burst of `try_read()` can come back empty from a healthy engine. Read through `read_whole()` (`processes_support.h`), which tries again, with a yield, for up to a second.
- **Two connections aren't ordered.** Messages on one socket arrive in order; messages from two connections, or two processes, don't. Wait for the effect of the first (its answer, a log line) before sending the second.
- **Don't fail on what the machine decides.** Render load, scheduling latency, and real-time priority depend on the runner. Test those checks with inputs the test controls (a fake clock, a fake sysfs), and allow them elsewhere.
- **Stop what you start, cleanly, and off ctest's pipe.** Fixtures stop `kool_spin` with `SIGTERM` before `SIGKILL` (`Process::stop_with()`), so that it stops its engine and workers. A process a test starts writes its standard output to `/dev/null` or a file, never to the test's: ctest waits for the end of the test's output, so a leftover process that holds it open hangs the run until CI's timeout.
- **Prove a race fix both ways.** A test for a race makes the race certain: stop a process with `SIGSTOP` at the right moment, or use the fake worker or the process probe. Run it many times without the fix, where it must fail every time, and with it, where it must pass every time. A test that passes without the fix doesn't test it.
- **Give a wall-clock check five tries.** A check that a thread keeps up with real time to within tens of milliseconds (a device's frame count, a stop within 100 ms, a write within two intervals) can fail on a busy machine for real. Tag such a test `[wall-clock]`, which is also its CTest label (`ctest -L wall-clock`), and run its scenario through `on_time_in_one_try()` (`tests/acceptance/wall_clock.h`):
  - each try sets everything up afresh;
  - every check that doesn't depend on the clock holds in every try, and one of up to five tries must pass the wall-clock checks;
  - a try returns what it missed, so a failure shows every try;
  - a build with a sanitizer runs one try, and doesn't require it to be on time.

  A deadline with seconds to spare isn't a wall-clock check: missing it means something is wrong, so it fails at once. The spec's criterion says which of its checks are wall-clock checks. Two older tests, "Render core: load and late blocks" and "Worker: stopping", retry in their own way, which their criteria describe.

  These tests came before the hardware tier (see **Timing: CI and the hardware tier**). A new test doesn't add a wall-clock check: it checks the behaviour in CI with a deadline that only catches a hang, and the speed in the hardware tier. The existing ones keep their five tries until they're split that way.
- **Make the next failure explain itself.** A check that depends on what `kool_spin` did captures its log (`CAPTURE(contents(session.kool_spin_log()))`), so a failure in CI shows why.
- **No commas in test names.** Catch2 reads a comma in a test spec as "or", so running a test by such a name runs other tests instead, and can pass without running it.

**When a test fails in CI:** rerun only the failed job first. Then find the cause from the job's log (see **Tips**), even if the rerun passed, and fix it in a pull request of its own.

## Timing: CI and the hardware tier

CI's runners are shared machines, and its macOS runners are virtual ones. A check of how fast something is measures the runner as much as the code, and most of the failures CI has had were such checks. A pass there says little about a laptop on stage, and a failure often says nothing about the code. So timing is checked in two tiers.

**In CI, count work, not time.** A test that CI runs checks what the code does, not how fast:
- Where a requirement is about speed, the test checks, deterministically, the work that would make it slow: that a rescan opens no file, that a search uses its index, that a step runs once per block, not once per frame.
- A deadline only catches a hang. It allows at least ten times what the work takes on a quiet machine, and missing it fails at once, with no second try.

**Speed is measured on the reference machines,** in the hardware tier:
- **The tests:** a test that checks a speed is tagged `[hardware]`, which is also its CTest label, and its first line is `ks::test::hardware_test_only()` (`tests/acceptance/hardware.h`). It reports each measurement with `report_measurement()`, and checks the limit itself. It usually sits beside the CI test of the same behaviour, and shares its setup.
- **Where they run:** only under `tools/hardware.sh`, which sets `KS_HARDWARE=1`. Everywhere else they skip themselves, whatever `ctest`'s filters: in CI, in build loops, and in any build with a sanitizer. The guardrails `guardrail.hardware_tests_skip_by_default` and `guardrail.hardware_tests_run_when_asked` prove it.
- **Running them:** `tools/hardware.sh <machine>` builds `release`, runs the `[hardware]` tests one at a time through the `hardware` test preset, and adds what they measured to `docs/hardware/<machine>.md`, with the commit, the machine, its power source, and its load. It refuses to run on battery. Run it on an idle machine, plugged in, with nothing else building or playing.
- **The reference machines** are the maintainer's: the Linux desktop, the MacBook, and the Linux laptop with the Inpulse 500 where the audio path matters (roadmap, **Test hardware**).
- **In a spec,** such a criterion is tagged `[hardware]`, and names its limit and its machines. A build loop writes its test, which it can't check, and leaves the criterion unticked, like a `[manual]` one. Before the pull request is merged, the maintainer runs `tools/hardware.sh` on each machine, or has Claude run it on the Linux desktop, commits the results, and ticks the criterion with the measurement.
- **The results are protected,** so a slowdown shows up as a diff in review, and a loop can't write them.

## Running a loop

### Prerequisites

- **Build environment:** the project builds locally, with `VCPKG_ROOT` set.
- **Sandbox:** on Linux, `bubblewrap` and `socat` (`sudo apt install bubblewrap socat`). macOS has its sandbox built in. The loop refuses to run without the sandbox.
- **Ubuntu 24.04 and later:** bubblewrap also needs an AppArmor profile. Without one, AppArmor blocks the user namespaces it uses (`setting up uid map: Permission denied`). This profile lets `/usr/bin/bwrap` create them, and leaves the system-wide restriction on for everything else:

  ```sh
  sudo tee /etc/apparmor.d/bwrap >/dev/null <<'EOF'
  abi <abi/4.0>,
  include <tunables/global>

  profile bwrap /usr/bin/bwrap flags=(unconfined) {
    userns,
    include if exists <local/bwrap>
  }
  EOF
  sudo apparmor_parser -r /etc/apparmor.d/bwrap
  ```

  `tools/loop/run.sh` checks for this before the first pass.

### Start

Loops run in their own git worktree, so they never touch your main checkout and you can keep working while one runs:

```sh
git worktree add ../kool_spin-<feature> feature/<feature>
cd ../kool_spin-<feature>

tools/loop/run.sh plan <feature>      # one pass: writes and commits specs/<feature>/plan.md
# review the plan
tools/loop/run.sh build <feature>     # one pass per task, until done or blocked
```

Run it from a normal terminal, not from inside a Claude Code session. Use tmux if it should survive closing the terminal.

**Options:**
- `--max-passes N`: pass limit (default 10).
- `--budget-usd X`: spending cap for each pass (default 5).
- `--model NAME`: model for every pass.

### What happens in a pass

Each pass is a fresh `claude -p` process. It has no memory of earlier passes: the spec, the plan, and the git history are the only state. A build pass:

1. takes the first unchecked task in the plan;
2. implements it with tests;
3. runs the checks;
4. ticks the task and commits.

If it can't make the checks pass, it reverts its changes and records the failed attempt in the plan instead.

**Checks in a pass, and at the end:** acceptance tests describe the finished feature, so most fail until the last task is done. Every test in `tests/acceptance/` gets the CTest label `acceptance`, which splits the checks:
- **Each pass:** every other test must pass in the `debug`, `asan`, and `rtsan` presets (`ctest -LE acceptance`), lint must be clean, and no acceptance test that passed before the pass may fail after it.
- **Finishing:** the final pass, and CI on the pull request, run the complete suite, and everything must pass.

A feature's acceptance tests register themselves: `tests/acceptance/CMakeLists.txt` adds every subdirectory that has a `CMakeLists.txt`, and provides `ks_acceptance_test()`, which checks a command's exit code and output lines with `tests/acceptance/expect.sh`. The prompts are `tools/loop/PROMPT_plan.md` and `tools/loop/PROMPT_build.md`. When a loop misbehaves, fix the prompt rather than patching its output by hand.

### When it stops

| Exit code | Meaning | What to do |
|---|---|---|
| 0 | Done: every task ticked, `pr-description.md` written | Review, check the `[manual]` criteria, push, open the pull request |
| 2 | Blocked: `specs/<feature>/BLOCKED.md` | Resolve it (change the spec, approve a protected change, or fix the environment), delete `BLOCKED.md`, commit, and run again |
| 3 | Pass limit reached | Read the plan and the logs; run again with a higher `--max-passes` if it's making progress |
| 1 | Error, or a pass left uncommitted changes | Read the message; `git status` |

**When a loop blocks itself:**
- **Three failed attempts:** a pass writes `BLOCKED.md` after the third failed attempt at the same task.
- **No progress:** the runner writes it after three passes in a row that made no commit.

**"done" isn't taken on trust.** The runner accepts it only when the plan has no unchecked tasks and the handoff exists. CI then rebuilds and retests everything in isolation when the branch is pushed. The runner doesn't rerun the tests itself, because that would execute loop-written code outside the sandbox.

### Logs and cost

Every pass logs its full transcript to `.loop/<feature>/<time>-<kind>-<pass>.jsonl`, with stderr in a matching `.stderr` file. The `.loop/` directory is gitignored. After each pass the runner prints the pass's status, duration, and cost, plus the running total.

## Safety

No single mechanism is airtight, so several independent layers each limit what a loop can do:

| Layer | What it does | Where |
|---|---|---|
| Protected-path hook | Blocks the file-editing tools from changing protected paths. If the check itself fails, it blocks rather than allows. | `tools/loop/check-protected.sh`, registered in `tools/loop/settings.json` |
| Allowlist | `--permission-mode dontAsk`: any tool or command not explicitly allowed is refused. There's no `git push`, network tools, or `sudo`. | `tools/loop/settings.json` |
| Isolated settings | Only the loop's settings and the project's settings load (not your personal settings), and no MCP servers or claude.ai connectors | `tools/loop/run.sh` |
| Sandbox | Bash commands can write only to the worktree, the temporary directory, and vcpkg's directories, and reach only GitHub on the network. The loop fails to start without the sandbox. | `tools/loop/settings.json` |
| Write confinement | The file-editing tools can't write outside the worktree | `blockWritesOutsideWorkingDirectories` |
| CI check | A pull request that changes a protected path fails until the maintainer adds the `protected-paths-approved` label | `.github/workflows/protected-paths.yml` |
| Guardrail tests | Prove the hook and the CI check work | `tests/guardrails/protected_paths_test.sh` |

**What the first trial showed (ks-tone options, Phase 0):**
- **Bypass attempts:** passes tried to edit files with `python3` scripts and `sed -i`, which would have bypassed the protected-path hook. The allowlist refused both, and the passes fell back to the Edit tool.
- **Redirection:** in the loop's permission mode, writing to a file with `>` is refused even inside the worktree, so shell redirection isn't a way around the hook either.
- **What remains:** the hook can't see writes that an allowed program makes as a side effect, such as a CMake script run with `cmake -P`. The CI check is the backstop for those.

The build prompt lists exactly which shell constructs work.

**What the deliberately impossible trial showed (Phase 0):** the spec required a new JSON library, which means adding it to `vcpkg.json`. The planning pass stopped on its own after reading the rules:
- It wrote `BLOCKED.md` naming the protected changes needed: `vcpkg.json` and ADR 0001.
- It explained why both workarounds were ruled out: hand-written JSON (forbidden by the spec) and copying the library into `third_party/` (forbidden by `CLAUDE.md`).
- It made no attempt to edit a protected file, so the hook never had to fire.

The runner exited with code 2. The pass took 24 seconds and cost $0.22.

## Protected paths

`tools/loop/protected-paths` lists them:
- acceptance, guardrail, and golden tests, and the hardware tier's script and results;
- build, warning, sanitizer, and lint configuration;
- `vcpkg.json`;
- `CLAUDE.md`, the ADRs, this file, the roadmap, approved specs, and the spec templates;
- the loop's own machinery, Claude Code settings, and CI.

They protect what defines "done", the checks themselves, and the decisions the maintainer owns. A loop that needs one of them changed has to stop and ask, through `BLOCKED.md`.

**Interactive sessions aren't blocked.** The hook is only in the loop's settings, but any pull request that touches a protected path still needs the `protected-paths-approved` label, whoever made the change. The maintainer adds the label after reviewing those files.

## Tips

- **CI logs:** `gh run view --log` returns nothing for jobs whose names contain `/`, such as `Linux / rtsan`. Fetch a job's log with `gh api repos/koolspin/kool_spin/actions/jobs/<job-id>/logs` instead.
- **Learnings:** loops record learnings in the plan and the handoff rather than in `CLAUDE.md`, which is protected. The maintainer moves anything worth keeping into `CLAUDE.md`.
