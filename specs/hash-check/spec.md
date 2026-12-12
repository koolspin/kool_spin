# Feature: The hash on real files

- **Status:** Approved by the maintainer on 2026-12-11. Protected: build loops can't change it.
- **Roadmap:** Phase 2, between steps 3 and 4 (ADR 0004 §11, "the hash on real files")
- **Built by:** interactive

## Goal

Find out, before step 4 stores any hash, whether retagging changes the audio hash of the maintainer's real music, and why when it does. `ks-hash-check` retags copies of every file in a folder and compares their hashes with the original's. It also compares two folders, so that retags by the maintainer's own tagger and DJ software can be checked too. Each cause it finds becomes a test and a rule for the hash.

## Context

- **ADRs that apply:**
  - **ADR 0004 §4:** a track is its audio, not its file. A moved, renamed, or retagged file keeps its hash, and with it its analysis and cue points. Changing what is hashed raises `kAudioHashVersion`, which costs nothing now; once step 4 stores hashes, it means reading every library again.
  - **ADR 0004 §11:** this step: a tool that retags a copy of the maintainer's library, then a test for each cause it finds.
  - **`CLAUDE.md`:** never modify users' music files unless they have opted in. Every failure path gets an automated test, and anything that parses outside input is fuzzed.
- **What exists:**
  - **`read_identity()`** (`specs/read-job/spec.md` requirements 1 to 5): XXH3-128 of the best audio stream's compressed packets, as FFmpeg's demuxer returns them, reading the file as if it ended before an ID3v1 tag at its end and an APEv2 tag before that (`kAudioHashVersion` 2).
  - **Why this step exists:** step 3b's manual check found that retagging a real MP3 changed its hash. Its last frame was cut short, and FFmpeg put the ID3v1 tag after it into the last packet. That was fixed in step 3b, but the check covered one file. The read-job fixtures are clean 1-second tones written by `ffmpeg`; real files come from decades of rippers, encoders, taggers, and DJ software.
  - **What writes into music files:** taggers (Mp3tag, Kid3, MusicBrainz Picard, Apple Music), and DJ software: Serato stores beat grids and overviews in ID3v2 `GEOB` frames, and Traktor stores its data in an ID3v2 `PRIV` frame. MP3Gain changes each frame's global gain field in place, which changes the audio bytes, and records how to undo it in an APEv2 tag.
  - **Developer tools outside the process model:** `ks-tone` and `ks-harness` (`src/apps/tone/`, `src/apps/harness/`). They're built in every preset, tested, and linted like the rest, and are never started by `kool_spin`.
- **What it doesn't decide:** what the hash does about each cause. This spec covers the tool. The maintainer runs it, and each cause it finds is decided then, by amending this spec and `specs/read-job/spec.md` (requirement 20).

## Requirements

### The packets

1. **`read_identity()` can show its packets:** it takes a third, optional argument, `const PacketObserver& observer`, where `PacketObserver` is `std::function<void(const Packet&)>`, in `<ks/decode/identity.h>`. `Packet` holds the payload (`std::span<const std::byte>`), the byte offset in the file that FFmpeg gives for it (`std::optional<std::uint64_t>`, empty when FFmpeg doesn't know it), and its duration in the stream's time base. The observer is called once for each hashed packet, in order, with exactly the bytes that are hashed, and nothing else changes: the hash, the report, the errors, and the calls to `stopping()` are the same with or without it. The worker doesn't pass one.
2. **The tags at the end are found by a function of their own:** the code in `src/decode/identity.cpp` that finds where the audio ends moves to `ks::decode::audio_end(Source&, std::uint64_t size)`, in `<ks/decode/end_tags.h>`, which returns that offset, or the source's error. `read_identity()` uses it unchanged. It never reads before offset 0 or at or past `size`, and the end it returns is never more than `size`. It's fuzzed (requirement 19).

### The tool

3. **`ks-hash-check`,** in `src/apps/hash_check/`, split as the other executables are: a library with everything but argument handling, and a thin `main.cpp`. It links `ks::decode` and TagLib. It doesn't talk to `kool_spin`, and doesn't touch the library database. It isn't installed.
4. **Usage:**
   ```
   ks-hash-check [--temp-dir <path>] retag <folder>...
   ks-hash-check compare <before> <after>
   ks-hash-check --help
   ```
   `--temp-dir` names the folder for the copies (requirement 7); it must exist. It defaults to the system's temporary folder (`std::filesystem::temp_directory_path()`). A missing command, an unknown command or option, a repeated option, no folder for `retag`, anything but two folders for `compare`, and a folder or `--temp-dir` that isn't a directory are usage errors: one line on standard error starting `ks-hash-check: `, nothing on standard output, and status 2.
5. **Which files:** every regular file under each folder, found recursively. Symbolic links are neither followed nor checked. Files and folders whose names begin with `.` are skipped. Files are checked in path order (by `std::filesystem::path`'s comparison), one at a time.
6. **Files that aren't audio:** a file that `read_identity()` refuses is counted by its `RefusalReason`, and isn't retagged. That's not a failure.

### `retag`

7. **The originals are never written:** each original is opened for reading only. Each retag is made on a new copy of the original, in a folder that the tool creates inside `--temp-dir` for the run, with the original's extension, since TagLib picks a file's type by its extension. Each copy is deleted once it has been hashed, and the run's folder is deleted at the end. When the run stops early (a signal, or an error writing a copy), it deletes what it made before it exits.
8. **The retags,** each through TagLib's `FileRef`, saved with TagLib's defaults:
   - `longer`: the title becomes the old title followed by 200 `x`s, so that the tags grow past any padding;
   - `shorter`: the title becomes `x`, and the comment is removed;
   - `picture`: a 300 KB front-cover picture is added (`image/png`; any bytes will do: nothing reads it);
   - `stripped`: every tag TagLib can remove is removed: for an MP3, its ID3v2, ID3v1, and APEv2 tags (`MPEG::File::strip()`); for any other file, every property and picture.

   A retag that TagLib can't open or save counts as `failed` for that file, with TagLib's reason, and the file's other retags still run.
9. **What is compared:** for each audio file, the original's identity (with the observer of requirement 1) against each retagged copy's. A copy whose hash, rate, channels, or frames differ from the original's has **changed**.

### `compare`

10. **Pairs:** each file under `<before>` is paired with the file at the same relative path under `<after>`. Each pair is read with `read_identity()` and compared as in requirement 9. A file under `<before>` with no pair is `missing`; a file under `<after>` with no pair is ignored. Nothing is written, not even a copy.

### What it reports

11. **One block for each file that changed or failed,** on standard output, as soon as that file is done:
    ```
    changed <retag> <path>
      format: <container> <codec>
      packets: <n> -> <m>
      differ: <where>
      shapes: <shape> <shape> ...
    ```
    - `<retag>` is the retag's name (requirement 8), or `compare`.
    - `<path>` is the original's path, as found under the folder given.
    - `<where>` is `count` if the number of packets changed; otherwise the packets whose sizes or bytes differ: `first`, `last`, and `middle`, those that apply, in that order, joined by spaces, followed by `(<k> of <n>)`, where `k` packets of `n` differ. A single packet is both `first` and `last`. If no packet differs (only the length, rate, or channels did), it's `none (0 of <n>)`.
    - `shapes:` lists the original's shapes (requirement 13); with none, it says `none`.

    A file that fails prints `failed <path>: <text>`. A file under `<before>` with no pair prints `missing <path>`. Unchanged files print nothing.
12. **The summary,** after the last file, one `key: value` line each, in this order:
    ```
    files: <n>
    audio: <n>
    not audio: <n> (<reason> <n>, ...)
    failed: <n>
    formats: <container>/<codec> <n>, ...
    changed: <n> (<retag> <n>, ...)
    shapes: <shape> <n>/<n changed>, ...
    ```
    A `<reason>` is the `RefusalReason`'s name in lower case, with a hyphen between words, such as `no-audio`. Lists in parentheses and after `formats:` and `shapes:` are sorted by name, and leave out zeros; an empty list prints `none`. `files` counts every regular file found, and `changed` counts each file once, however many of its retags changed it. For `compare`, it adds `missing: <n>` after `failed:`.
13. **Shapes,** found in the original file's bytes and its packets, and printed by these names:

    | Shape | Found when |
    |---|---|
    | `id3v2` | the file begins with an ID3v2 tag |
    | `id3v2-twice` | that tag is followed at once by another |
    | `junk-before-audio` | an MP3 with bytes between the end of the ID3v2 tags at the start (or the file's start) and its first packet's offset, other than one Xing, Info, or VBRI frame, which FFmpeg reads but doesn't return as a packet (only when FFmpeg gives that offset; other formats have their headers there) |
    | `id3v1` | the last 128 bytes begin `TAG` |
    | `apev2-end` | an APEv2 footer ends where the ID3v1 tag begins, or at the end of the file |
    | `lyrics3` | a Lyrics3v2 tag ends where the ID3v1 tag begins (`LYRICS200`) |
    | `id3v2-end` | an ID3v2 footer (`3DI`) ends where the ID3v1 or APEv2 tag begins, or at the end of the file |
    | `cut-last-frame` | an MP3 whose last packet is shorter than its frame header says |
    | `bytes-after-last-frame` | an MP3 whose last packet is longer than its frame header says, or doesn't begin with a frame header: FFmpeg returns bytes after the last frame, such as an ID3v2 tag at the end, as a packet of their own |
    | `mp3gain` | its APEv2 tag has an `MP3GAIN_UNDO` item: MP3Gain changed its frames |

    Finding a shape never fails a file. A shape that can't be read for sure, such as an ID3v2 tag whose size runs past the end, isn't reported.
14. **Progress:** while standard error is a terminal, a line there, rewritten after each file, shows how many files are done and the path being checked, so that the file being read when the tool crashed is on the screen. The tool reads files in its own process: a file that crashes FFmpeg or TagLib stops the run, and is then the file to look at.
15. **Exit status:** 0 when no hash changed and no file failed or is missing, 1 otherwise, and 2 for a usage error.

### Tests and checks

16. **The packet observer** has acceptance tests in `tests/acceptance/hash-check/` (criteria "The packets").
17. **The tool's acceptance tests** build their folders from the read-job fixtures (`tests/acceptance/read-job/data/`), and write their own files where they need a shape. None of the maintainer's music goes into the repository, and no new fixture is committed.
18. **The comparison** (`<where>`, requirement 11) and **the shape finder** (requirement 13) are functions of the tool's library, over packets and bytes, with unit tests of their own.
19. **Fuzzing:** `ks_end_tags_fuzz` runs `audio_end()` (requirement 2) over a `Source` holding the fuzzer's bytes, and `ks_shapes_fuzz` runs the shape finder over them. Neither reads outside the bytes, and `audio_end()` never returns more than their size. Each runs 1,000,000 inputs under the `fuzz` preset, seeded from the read-job fixtures.
20. **What the maintainer's run finds:** for each cause it finds, by the maintainer's decision, `specs/read-job/spec.md` is amended to say what the hash does, with a criterion and a test whose file the test builds from a fixture, and `kAudioHashVersion` is raised if what is hashed changes. This spec records the run's totals and those decisions, and they ship in this step's pull request.
21. **`CLAUDE.md`** records this step in its status.

## Acceptance criteria

The packets (`tests/acceptance/hash-check/packets_test.cpp`):

- [ ] `[auto]` **The observer sees what is hashed:** for each read-job fixture, the observer is called once for each packet reported in `packets`; XXH3-128 of its payloads, concatenated, is the reported hash; and the hash, frames, and packets are the same as without an observer. For the MP3 and the WAV, every packet has an offset, and the offsets increase. (test: "Packets: the observer sees what is hashed")
- [ ] `[auto]` **The end of the audio:** `audio_end()` gives the file's size for each read-job fixture; for the MP3 fixture followed by a 128-byte ID3v1 tag, the fixture's size; with an APEv2 tag with a header before that ID3v1 tag, the fixture's size; with an APEv2 tag without a header and no ID3v1 tag, the fixture's size. A source that fails gives its error. (test: "Packets: the end of the audio")

The tool (`tests/acceptance/hash-check/tool_test.cpp`):

- [ ] `[auto]` **Clean fixtures hold:** `retag` on a folder holding every read-job fixture prints no `changed` or `failed` block, a summary with `files:` and `audio:` equal to the number of fixtures, `changed: 0 (none)`, and `shapes: id3v2 1/0` (`ffmpeg` wrote an ID3v2 tag at the start of the MP3 fixture, and nothing else has a shape), and exits with status 0. Every original's bytes and modification time are unchanged, and `--temp-dir` is empty afterwards. (test: "Hash check: clean fixtures hold")
- [ ] `[auto]` **Shapes are found:** for a folder of files the test writes, one per shape of requirement 13, each built from the MP3 fixture (and, for `id3v1`, `apev2-end`, and `id3v2`, also from the FLAC fixture), the summary's `shapes:` counts each. (test: "Hash check: shapes are found")
- [ ] `[auto]` **Compare finds a change:** with `<before>` holding a 16-bit WAV the test writes, a copy, a WAV of the same samples with a `LIST` chunk, and a fourth WAV, and `<after>` holding the first with its last sample changed by one, the copy unchanged, the third with another `LIST` chunk, and no fourth file: `compare` prints one `changed compare` block, for the first, with `differ: last (1 of <n>)`; one `missing` line; nothing for the others; `missing: 1` in the summary; and status 1. Neither folder's files change. (test: "Hash check: compare finds a change")
- [ ] `[auto]` **Not audio and failures:** among the fixtures, a text file and a PNG are counted under `not audio` by reason, and don't fail the run; a file without read permission fails with a `failed` line, the files after it are still checked, and the status is 1 (skipped when the test runs as root). A symbolic link to a folder, a file named `.hidden.mp3`, and a folder named `.cache`, aren't counted. (test: "Hash check: not audio and failures")
- [ ] `[auto]` **Stopping cleans up:** `SIGTERM` during a `retag` of a folder holding 1,000 hard links to a copy of the WAV fixture (many files, without the disk space), sent once the tool has made its folder in `--temp-dir` and while it still runs, stops the tool within 2 s, and leaves `--temp-dir` empty. (test: "Hash check: stopping cleans up")
- [ ] `[auto]` **Usage:** each usage error of requirement 4 exits with status 2, one line on standard error starting `ks-hash-check: `, and nothing on standard output; `--help` prints the usage with status 0. (test: "Hash check: usage")

Unit tests (`tests/hash_check/`):

- [ ] `[auto]` **Where packets differ:** packet lists that differ in their first, last, a middle, and several packets, in a packet's size, in their count, and not at all, and a list of one packet, give `first`, `last`, `middle`, a joined list, `count`, and `none`, each but `count` with the right `(<k> of <n>)`. (test: "Hash check: where packets differ")
- [ ] `[auto]` **Shapes from bytes:** each shape of requirement 13 is found in bytes built by the test, and none is found in a buffer of zeros, in a truncated ID3v2 header, or in an ID3v2 tag whose size runs past the end. (test: "Hash check: shapes from bytes")

Everywhere:

- [ ] `[auto]` **Fuzzed:** `ks_end_tags_fuzz` and `ks_shapes_fuzz` run 1,000,000 inputs each, clean, under the `fuzz` preset.
- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [ ] `[manual]` **The maintainer's library, on macOS:** `ks-hash-check retag` on the whole music library runs to the end, and its summary goes in the pull request. Every `changed` cause it finds is decided as requirement 20 says.
- [ ] `[manual]` **The maintainer's own software:** a copied folder of a few dozen files, of each format in the library, retagged in the maintainer's tagger, and analyzed and saved in the DJ software the maintainer uses that writes to files, then checked with `compare` against the originals. Each cause it finds is decided as requirement 20 says.

## Out of scope

- **Running each file in a worker process,** for crash containment: a crash stops a developer's run, and shows the file that caused it (requirement 14).
- **Reading files in parallel.** If a run of the maintainer's library takes too long to wait for, a `--jobs` option can follow.
- **Retags beyond requirement 8,** such as ReplayGain tags, lyrics, or chapter marks. The `compare` check with real software covers what taggers actually write.
- **Deciding the hash for each cause:** requirement 20, once the run has found them.
- **MP3Gain's effect on the hash:** the tool counts the files it changed. Whether such a file is the same track is decided after the run, with the numbers, and may wait for step 4.
- **The decoder** for decks, which reads every byte of a file: unchanged.

## Open questions

None. The maintainer approved these on 2026-12-11, with the spec:

1. **`compare` checks the maintainer's own tagger and DJ software** (requirement 10, and the second `[manual]` criterion). TagLib's defaults aren't what Apple Music, Mp3tag, Serato, or rekordbox write, and it's the only way to check the software that will actually touch the files.
2. **Retags are made on a copy, never in place** (requirement 7). The run writes about four times the library's size to the temporary folder's disk, one file at a time, so it never needs more free space than four copies of the largest file. `--temp-dir` can point at a faster or bigger disk.
3. **One file at a time, in the tool's own process** (requirement 14 and "Out of scope"), for a first run: simpler, and a crash names its file. `--jobs` can follow if the run is too slow.
4. **`audio_end()` is fuzzed here** (requirements 2 and 19). Step 3b added it to the worker without a fuzz target, though it parses outside input; this step moves it to its own function anyway.
5. **The decisions ship in this step's pull request** (requirement 20), with the tool, so that the tool, its findings, and the tests for them are reviewed together. The `[manual]` runs come before the pull request.

Amended by the maintainer on 2026-12-11, with the acceptance tests, from what FFmpeg does with the fixtures (requirements 11, 12, and 13, and the criteria "Clean fixtures hold", "Shapes are found", "Compare finds a change", "Not audio and failures", "Stopping cleans up", and "Where packets differ"): `junk-before-audio` is for MP3s only, and leaves out the Xing or Info frame that FFmpeg reads but doesn't return, since every LAME MP3 has one and every FLAC has its headers there; `bytes-after-last-frame` includes a last packet without a frame header, since FFmpeg returns bytes after the last frame as a packet of their own; the MP3 fixture has an ID3v2 tag; the order of `<where>`, and `none`; the names of refusal reasons; and the tests' wording.

## Results

The maintainer's runs on macOS, 2026-12-11 (requirement 20):

- **`retag`** on the whole music library: `files: 3077`, `audio: 3077`, `not audio: 0 (none)`, `failed: 0`, `formats: mp3/mp3 3077`, `changed: 0 (none)`, `shapes: bytes-after-last-frame 4/0, cut-last-frame 3024/0, id3v1 3077/0, id3v2 3077/0, lyrics3 2/0`.
- **`compare`** of the library against a copy retagged in the maintainer's metadata editor: `files: 3077`, `audio: 3075`, `failed: 0`, `missing: 2`, `changed: 0 (none)`, with the same shapes. The two missing files were renamed by the editor, because their artist changed, so they had no file at the same path to compare with.

No hash changed, so nothing is amended in `specs/read-job/spec.md`, and `kAudioHashVersion` stays 2. The maintainer's decisions:

1. **The hash doesn't change.** Almost every file (3,024 of 3,077) has a last frame cut short, and every one has an ID3v1 tag: step 3b's fix for that shape covers nearly the whole library.
2. **Lyrics3 stays out of scope.** Two files have Lyrics3 tags, which are hashed; no retag changed them. A tagger that removed them would change those two files' hashes.
3. **MP3Gain waits.** No file has MP3Gain's APEv2 item, so whether such a file is the same track is left until a library has some.
