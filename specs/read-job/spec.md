# Feature: The read job (step 3a)

- **Status:** Approved by the maintainer on 2026-12-07. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 3a (ADR 0004 §11, step 3)
- **Built by:** interactive

## Goal

Teach `ks-worker` its first library job: given an open audio file, read its tags with TagLib and identify its audio with an XXH3-128 hash of its compressed packets, without decoding them, and reply with both. A worker started for library work lowers its own priority first. Step 3b connects it: the supervisor's library queue and pool start these workers for `ks-library`.

## Context

- **ADRs that apply:**
  - **ADR 0004 §2:** library jobs run in `ks-worker`, one job per process. Reading a file reads its tags with TagLib and hashes its audio. Small results, such as tags and a hash, travel in messages. Results are untrusted: `ks-library` validates everything a worker sends, and the result parsers are fuzzed.
  - **ADR 0004 §3:** a worker started for library work lowers its own priority before it does anything else: `nice` 10 (amended in step 3a: it was `PRIO_DARWIN_BG` on macOS).
  - **ADR 0004 §4:** a track is its audio, not its file. The worker reads the compressed audio packets through FFmpeg, without decoding them, and hashes them in order with XXH3, 128 bits. Tags, cover art, and container headers aren't part of the hash, so a moved, renamed, or retagged file is the same track; a re-encoded or edited one is a new track.
  - **ADR 0004 §5:** music files are opened read-only, and only workers parse them.
  - **ADR 0002:** workers are disposable, and allowed FFmpeg, TagLib, qm-dsp, libebur128, and xxHash.
- **What exists:**
  - **`ks-worker`** (`specs/decode-worker/spec.md`): one job per process, a `Probe` and then a `Decode`, from a supervisor on a socket pair, with its lines in a log segment.
  - **`ks::decode`** (same spec): `Source` and `FdSource`, and `Decoder::open()`, which finds a file's best audio stream through FFmpeg with custom I/O, and refuses files it can't use with a `Refusal`.
  - **The dependencies** (step 1, `tests/deps/`): TagLib 2.3.1 and xxHash 0.8.4 from vcpkg, with smoke tests.
  - **The socket protocol:** types 1 to 29 are taken (`<ks/ipc/messages.h>`). A body is at most 64 KiB.
- **The maintainer's design choices** (2026-12-07):
  - step 3 is split in two: this step, the worker's side, tested with the test as the supervisor, as the decode worker was (Phase 1b step 5a); and step 3b, the supervisor's queue and pool, the client's messages, and `ks-library read`;
  - in step 3b, `ks-library` opens a file and passes the supervisor its descriptor, which the supervisor passes on to a worker. The supervisor never opens library files, and the file's status that `ks-library` stores comes from the descriptor the worker read. This step's `ReadFile` therefore carries a descriptor and nothing else;
  - the tags are a fixed set for DJs (requirement 12), each raw text as the file has it.
- **The API exists before the code:** the acceptance tests compile against the public headers, whose bodies are stubs until this spec and the tests are approved, so every acceptance test fails until then.

## Requirements

### The audio hash

1. **`<ks/decode/identity.h>`,** in `ks::decode`, holds `read_identity(std::unique_ptr<Source> source, const std::function<bool()>& stopping)`. It returns an `AudioIdentity`, a `Refusal` (`<ks/decode/decoder.h>`), or a `ReadError`, with a one-line text.
2. **Opening:** it opens the file and finds its best audio stream as `Decoder::open()` does, and refuses what that refuses, with the same reasons and texts, except `TooLong`: a file longer than a track can be is still read.
3. **The hash** is XXH3-128, seed 0, of the payload bytes of every packet of that stream, concatenated in the order FFmpeg's demuxer returns them (`av_read_frame()`). Nothing else goes in: no packet sizes, timestamps, or side data, and no packets of other streams, such as cover art. It's computed as the packets arrive, without holding them, and without decoding any. It reads the file as if it ended before the tags at its end: an ID3v1 tag (the last 128 bytes, if they begin `TAG`), and before that an APEv2 tag whose footer ends where the ID3v1 tag begins, or at the end of the file (its header too, if it has one). This holds for every format. Those bytes are never audio, but FFmpeg puts them in a stream's last packet: in FLAC always, and in an MP3 whose last frame was cut short. `kAudioHashVersion` is 2 (amended in step 3b: it was 1, before tags at the end were left out). Any change to what is hashed, including a change of FFmpeg that changes the packets for a file, must raise it, since every track's identity changes with it (criterion "Golden hashes").
4. **What it reports,** in `AudioIdentity`:
   - `hash`: the 128 bits, as two 64-bit halves, `low` and `high`, as xxHash's `XXH128_hash_t` gives them;
   - `container`: FFmpeg's short name for the file's format (`AVInputFormat::name`), such as `mp3` or `mov,mp4,m4a,3gp,3g2,mj2`;
   - `codec`: the stream's codec name, as `DecoderInfo::codec` gives it;
   - `sample_rate` and `channels`: as `DecoderInfo` gives them;
   - `frames`: the stream's length, the sum of its packets' durations, converted to frames at its rate and rounded to the nearest frame, at most `kMaxReadFrames` (2⁴⁰). If any packet has no duration, it is FFmpeg's estimate before reading, as `DecoderInfo::estimated_frames` is, without the cap. For a lossless file it's the frames a decode gives; for a lossy one it may include the encoder's delay and padding;
   - `packets`: how many packets were hashed.
5. **Stopping and errors:** it calls `stopping()` at least every 1,000 packets and at least every 10 ms of reading, and if it returns true, it returns a `ReadError` saying so. If the source fails, or FFmpeg reports an error that isn't the end of the file, it returns a `ReadError` with the error's text. A packet FFmpeg flags as corrupt is hashed like any other.

### The tags

6. **`ks::tags`,** a static library in `src/tags/`, with its public header `<ks/tags/tags.h>`. It links TagLib privately, and its header includes nothing from TagLib. It uses `ks::decode`'s `Source`, and nothing in it runs on an audio thread.
7. **`read_tags(Source& source, std::string_view container, std::string_view codec)`** reads the file's tags through TagLib, reading the file through `source` only, never by path, and never writing. It returns `Tags` (requirement 12), which is empty when the file has none.
8. **The file type** comes from what FFmpeg found, not from the file's name or from TagLib guessing:

   | `container` | `codec` | TagLib's file type |
   |---|---|---|
   | `mp3` | any | `MPEG::File`: ID3v2, then APE, then ID3v1 |
   | `flac` | any | `FLAC::File` |
   | `ogg` | `vorbis` | `Ogg::Vorbis::File` |
   | `ogg` | `opus` | `Ogg::Opus::File` |
   | `ogg` | `flac` | `Ogg::FLAC::File` |
   | `mov,mp4,m4a,3gp,3g2,mj2` | any | `MP4::File` |
   | `wav` | any | `RIFF::WAV::File`: ID3v2, then INFO |
   | `aiff` | any | `RIFF::AIFF::File` |

   Any other pair, and a file that TagLib finds invalid as its type, has no tags. Neither is an error.
9. **Through TagLib's properties:** each tag is the value of a TagLib property (`File::properties()`), whose names TagLib maps to each format's own fields:

   | Field | Property |
   |---|---|
   | `title` | `TITLE` |
   | `artist` | `ARTIST` |
   | `album` | `ALBUM` |
   | `album_artist` | `ALBUMARTIST` |
   | `genre` | `GENRE` |
   | `comment` | `COMMENT` |
   | `composer` | `COMPOSER` |
   | `remixer` | `REMIXER` |
   | `label` | `LABEL` |
   | `grouping` | `GROUPING`; in an MP3 or WAV file's ID3v2 tag with no `GROUPING`, `WORK` (ID3v2's `TIT1`, which DJ software has long used for grouping) |
   | `year` | `DATE` |
   | `track_number` | `TRACKNUMBER` |
   | `bpm` | `BPM` |
   | `key` | `INITIALKEY` |

   A property with several values gives them joined with `; `, in TagLib's order.
10. **Text:** each field is UTF-8, converted by `ks::tags` from TagLib's own UTF-16 text (`String::toWString()`), not by TagLib's `to8Bit()`, which gives an empty string for a whole value with one bad character. It's made safe for a message:
    - every U+0000 is removed;
    - anything that isn't a whole, valid code point (such as half of a surrogate pair from a UTF-16 tag) becomes U+FFFD;
    - the result is cut, at a code point's boundary, to the field's limit: `kMaxCommentSize` (4,096 bytes) for `comment`, and `kMaxTagSize` (2,048 bytes) for the others.

    Nothing else changes: no trimming, and no other characters removed. Values are the file's raw text: `year` may be `2008-05-12`, and `track_number` `3/12`.
11. **Failures are contained:** TagLib's exceptions, if any, are caught inside `ks::tags`, and give empty `Tags`. A file whose tags TagLib can't read still has its hash read.
12. **`Tags`** is a struct of 14 `std::string` fields, in this order: `title`, `artist`, `album`, `album_artist`, `genre`, `comment`, `composer`, `remixer`, `label`, `grouping`, `year`, `track_number`, `bpm`, `key`. The message (requirement 13) carries them in the same order.

### Messages

13. **Two new types,** following `specs/socket-protocol/spec.md` requirements 20 and 21:

    | Type | Number | From, to | Body | Descriptors | Request ID |
    |---|---|---|---|---|---|
    | `ReadFile` | 30 | Supervisor to worker (and, in step 3b, client to supervisor) | Empty | 1: the file, open for reading | Non-zero |
    | `FileRead` | 31 | Worker to supervisor (and, in step 3b, supervisor to client) | See below | 0 | The `ReadFile`'s |

    `FileRead`'s body, in order:
    - `hash_low`, `hash_high`: u64 each;
    - `hash_version`: u32, `kAudioHashVersion`;
    - `sample_rate`: u32; `channels`: u32; `frames`: u64;
    - `codec`: text, 1 to 32 bytes;
    - the 14 tags of requirement 12: text each, 0 to `kMaxTagSize` bytes, and `comment` 0 to `kMaxCommentSize`.

    `decode()` refuses, with `BadField`: a `hash_version` of 0; a `sample_rate` outside `kMinTrackRate` to `kMaxTrackRate`; `channels` of 0 or above `kMaxProbedChannels`; `frames` above `kMaxReadFrames`; a `codec` empty or above 32 bytes; and a tag above its limit. Text follows the protocol's rules: valid UTF-8, with no NUL. The largest `FileRead` is under 32 KiB, well inside a body's 64 KiB.

    A refusal is the existing `Error` `Refused`, with the reason's text.

### The worker

14. **`--library`:** `ks-worker` takes a new option, `--library`, which says it was started for library work. Repeating it is a usage error.
15. **Lower priority first:** with `--library`, before anything else, even before it blocks its signals (`specs/decode-worker/spec.md` requirement 17), the worker lowers its own priority:
    `setpriority(PRIO_PROCESS, 0, n)`, where `n` is 10, or its current nice value if that is already higher: it never raises its priority. The same on Linux and macOS: on macOS, `PRIO_DARWIN_BG` made a library worker take about 300 ms to notice a stop, against requirement 18's 100 ms.

    If that fails, it carries on, and logs a warning once its log is open. Once it's open, it logs the result at info. Without `--library`, its priority doesn't change.
16. **Which job:** a worker with `--library` takes `ReadFile`, and answers `Probe` and `Decode` with `Error` `NotSupported`; one without it takes `Probe` and `Decode`, as now, and answers `ReadFile` with `Error` `NotSupported`. Either way, the job carries on. Everything else of `specs/decode-worker/spec.md` requirements 16 to 19 holds as it is: one job per process, `Ping` answered with `Pong` at every stage, and frames refused as requirement 7 of `specs/processes/spec.md` says.
17. **The read job:**
    1. It waits for a `ReadFile`. (A `ReadFile` frame without its descriptor never gets this far: the protocol refuses it with `Error` `BadMessage`, and closes the connection, as `specs/processes/spec.md` requirement 7 says.)
    2. It runs `read_identity()` on an `FdSource` for the file, then `read_tags()` on another, over a duplicate of the descriptor, with the container and codec `read_identity()` found.
    3. It replies `FileRead`, with the identity and the tags, and exits with status 0. If `read_identity()` refused the file, or returned a `ReadError`, it replies `Error` `Refused`, with its text, and exits with status 0, without reading the tags. (Amended in step 3b: when reading the file itself failed, as a drive does when it's unplugged, it replies `Error` `Unavailable` instead: `specs/library-jobs/spec.md` requirement 12.)

    A second `ReadFile` can't arrive: the worker exits when it has replied.
18. **Stopping:** as for decoding (`specs/decode-worker/spec.md` requirement 19). A stop signal stops it within 100 ms, without replying, and it exits with status 0: while it hashes, `stopping()` returns true. The supervisor's socket closing, at any stage, ends the job the same way: no one would read the reply. While it hashes, it reads the socket and checks for a signal at least every 10 ms, through `stopping()`.
19. **Its lines,** following `specs/decode-worker/spec.md` requirement 20:
    - **info:** the priority it set; the result: the codec, rate, channels, length in seconds, packets, the hash as 32 lowercase hexadecimal digits (`high` then `low`), how many of the 14 tags have a value, and how long the job took;
    - **warning:** lowering its priority failed, with `errno`'s text; a refusal or `ReadError`, with its text; a stop signal or the socket closing during the job; a `ReadFile` sent to a worker without `--library`, or a `Probe` or `Decode` sent to one with it.

    These lines contain these phrases: `priority lowered` for the info line of requirement 15; `read ` before the codec in the result; `hash ` before the hash; `refused: ` before a refusal's or a `ReadError`'s text.

### Fuzzing

20. **The tag reader** is fuzzed: `ks_tag_reader_fuzz` takes its input's first byte to choose a row of requirement 8's table, and the rest as the file's bytes, in memory, through a `Source` over them. `read_tags()` must never crash or trip a sanitizer, and every field it returns must be valid UTF-8 with no NUL, within its limit. It runs 1,000,000 inputs under the `fuzz` preset, from a seed corpus of the tagged fixtures. TagLib comes from vcpkg without the sanitizers' instrumentation, so this finds crashes in TagLib and errors in our own code, not every bad read inside TagLib; the worker's process is what contains those.
21. **The messages:** the socket-protocol fuzz target decodes the new types, and checks their round trip, as it does every type's.

## Acceptance criteria

The fixtures are in `tests/acceptance/read-job/data/`, made by `make.sh` there with the `ffmpeg` command-line tool, and committed, so that their bytes, and their hashes, never change: 1-second, 1 kHz sine tones at −6 dBFS, stereo at 44.1 kHz, one for each row of requirement 8's table, plus ALAC and AAC in MP4. Tests tag their own copies of them with TagLib, and write their own WAV files where they need exact samples.

The hash (`identity_test.cpp`):

- [ ] `[auto]` **Golden hashes:** each fixture's hash, container, codec, rate, channels, and frames equal values recorded in the test. A new FFmpeg that changes any hash fails this test, and needs `kAudioHashVersion` raised. (test: "Audio identity: golden hashes")
- [ ] `[auto]` **Retagging keeps the hash:** for each fixture, a copy tagged by the test with TagLib, with all 14 tags, a 200 KB cover picture, and then every tag changed again, so that its tags grow, shrink, and move, has the same hash, rate, channels, and frames as the fixture. For the MP3, that holds with ID3v2 alone, with ID3v1 added, and with an APEv2 tag added; for the WAV, with ID3v2 and with INFO. (test: "Audio identity: retagging keeps the hash")
- [ ] `[auto]` **Tags at the end aren't audio:** the MP3 fixture with its last 100 bytes cut off, so that its last frame is cut short, and with an ID3v1 tag, an APEv2 tag, and both, each written by TagLib and then retagged with a title of a different length, has the same hash, rate, channels, and frames as the same cut file with no tags at its end; and so does the FLAC fixture with an ID3v1 tag, retagged. (test: "Audio identity: tags at the end aren't audio")
- [ ] `[auto]` **The container can move:** the AAC fixture remuxed by `make.sh` with its index at the front (`-movflags +faststart`), and the FLAC and Ogg Vorbis fixtures copied into new files by `ffmpeg -c copy`, have the same hash as the originals. (test: "Audio identity: remuxed without re-encoding")
- [ ] `[auto]` **Different audio, a different hash:** a 16-bit WAV that the test writes, and a copy with one sample changed by one, have different hashes; a copy with only its `LIST` chunk changed has the same. The fixtures' hashes are all different, except the FLAC and the Ogg FLAC, which hold the same FLAC frames in two containers, and so must have the same hash. (test: "Audio identity: the audio decides")
- [ ] `[auto]` **The length:** the lossless fixtures (WAV, AIFF, FLAC, ALAC, Ogg FLAC) report exactly 44,100 frames; the lossy ones report within 2,048 frames of what `Decoder` decodes from them. A sparse 8-bit mono WAV at 8 kHz holding `kMaxTrackFrames` + 1 frames is read, not refused, and reports that length. (test: "Audio identity: the length")
- [ ] `[auto]` **Refused and failed:** a text file and an empty file are refused as `Unreadable`, a PNG image as `NoAudio`, and a 4 kHz WAV as `BadRate`. A source that fails with `EIO` halfway gives a `ReadError`. `stopping()` true from its first call gives a `ReadError` before the end of a 10-minute WAV. (test: "Audio identity: refused and failed")
- [ ] `[auto]` **Read sizes don't matter:** with a source that returns at most 1, 37, or 4,096 bytes from each `read_at()` (fewer than asked, but more than 0, until the end), each fixture hashes the same. (test: "Audio identity: the hash doesn't depend on read sizes")

The tags (`tags_test.cpp`):

- [ ] `[auto]` **Every field, every format:** for each row of requirement 8's table, a copy of its fixture with all 14 properties set by TagLib to distinct values, with non-ASCII text, reads back each value in its field. A file with no tags reads as empty `Tags`. (test: "Tags: every field in every format")
- [ ] `[auto]` **The rules of text:** with tags the test sets: a property with three values reads joined with `; `; a value with a NUL inside reads with no NUL (TagLib ends a Vorbis comment's value there, and ID3v2.4 separates values with it); a 10,000-byte title is cut to 2,048 bytes, and a 10,000-byte comment to 4,096, each at a code point's boundary (the text is made of 3-byte characters, so the cut is exact); an ID3v2 tag in UTF-16 with a lone surrogate reads with U+FFFD in its place; leading and trailing spaces are kept. (test: "Tags: text is made safe")
- [ ] `[auto]` **Grouping:** an MP3 with only `TIT1` reads it as `grouping`; one with `GRP1` and `TIT1` reads `GRP1`; an MP4 with only its `©wrk` set has no grouping. (test: "Tags: grouping")
- [ ] `[auto]` **Never by name, never written:** a fixture copied to a file named `song.txt` reads its tags; after reading every tagged copy, each file's bytes and modification time are unchanged. A container TagLib has no type for in the table (a WAV named `.mp3`, read with the container `matroska`) gives empty `Tags`, not an error. (test: "Tags: what the file is, not its name")
- [ ] `[auto]` **Fuzzed:** `ks_tag_reader_fuzz` runs 1,000,000 inputs clean under the `fuzz` preset. (fuzz target: `ks_tag_reader_fuzz`)

Messages (`messages_test.cpp`):

- [ ] `[auto]` **The new types:** `ReadFile` and a `FileRead` with every tag at its limit encode and decode back to themselves, with their descriptor counts and request IDs; `decode()` refuses each value requirement 13 names, with `BadField`, and each type with the wrong request ID or descriptor count. (test: "Messages: reading a file")
- [ ] `[auto]` **Fuzzed:** the socket-protocol fuzz target decodes the new types, and still runs 1,000,000 inputs clean under the `fuzz` preset. (test: `ks_socket_protocol_fuzz`)

The worker (`worker_test.cpp`), with the test as its supervisor:

- [ ] `[auto]` **A read:** given a tagged FLAC copy, a worker with `--library` replies `FileRead` with the hash, rate, channels, frames, codec, and tags that `read_identity()` and `read_tags()` give in the test's own process, and exits with status 0; its log has `priority lowered`, `read flac`, and `hash ` with the hash. (test: "Worker: reading a file")
- [ ] `[auto]` **Lower priority:** the worker's nice value (`getpriority(PRIO_PROCESS, pid)`) is 10 while it waits for `ReadFile`, or the test's own nice value if that's higher; a worker without `--library` has the test's. (test: "Worker: lower priority for library work")
- [ ] `[auto]` **Refusals:** a text file gets `Error` `Refused` with the refusal's text, the worker exits with status 0, and its log has `refused: `; a `ReadFile` frame that carries no descriptor gets `Error` `BadMessage`, and the worker exits with status 0. (test: "Worker: refusing to read a file")
- [ ] `[auto]` **The wrong job:** with `--library`, `Probe` and `Decode` get `Error` `NotSupported`, and a `ReadFile` after them is still read; without it, `ReadFile` gets `Error` `NotSupported`, and a `Probe` after it is still probed. `Ping` gets `Pong` before and during the job. (test: "Worker: library jobs only with --library")
- [ ] `[auto]` **Stopping:** while reading a 10-minute WAV, paused with `SIGSTOP` partway as in "Worker: stopping" (`specs/decode-worker/spec.md`), `SIGTERM` and `SIGCONT` make the worker exit with status 0, without replying; closing the socket instead does the same, and the worker's log has no hash. A worker that had finished hashing when it was paused is tried again, up to 20 times. The deadlines only catch a worker that doesn't stop. (test: "Worker: stopping a read")
- [ ] `[hardware]` **Stopping in time:** the same, timed from `SIGCONT` to the worker's exit: within 100 ms on the Linux desktop and the MacBook, the slowest of three each way. (test: "Worker: stopping a read in time")
- [ ] `[auto]` **The command line:** `--library` twice is a usage error, with status 2. (test: "Worker: --library on the command line")

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.

## Out of scope

- **The supervisor's side,** the library queue and pool, timeouts for a hung worker, a worker's crash reported to the client, the client's messages, and `ks-library read`: step 3b.
- **The database:** files, tags, and tracks tables, the fast path, and flags: step 4.
- **Cover art,** ReplayGain tags, and ratings: not read.
- **Parsing** `year`, `track_number`, `bpm`, and `key` into numbers: step 4 decides what it stores.
- **Analysis,** and the bulk-result segment: step 6.
- **Formats** outside requirement 8's table: they're hashed if FFmpeg reads them, with no tags.
- **Lyrics3 tags,** which some old taggers put before an ID3v1 tag: hashed like any other bytes. TagLib doesn't write them.
- **Real files by hand:** step 3b's `[manual]` check reads the maintainer's own music through `ks-library read`, and retags some in a tagger to check that their hashes hold. This step has no `[manual]` criterion.

## Open questions

None. The maintainer approved these on 2026-12-07, with the spec:

1. **`frames` is the sum of the packets' durations** (requirement 4), not FFmpeg's estimate: exact for lossless files, and right for a VBR MP3 without a Xing header.
2. **A file longer than a track can be is read, not refused** (requirement 2), so that the library can list it; step 4 decides what to do with it.
3. **Grouping falls back to ID3v2's `TIT1`** when there's no `GROUPING` (requirement 9), as Serato, rekordbox, and Traktor write it.
4. **The tag reader's fuzz target runs 1,000,000 inputs** from a seed corpus of the fixtures (requirement 20).
5. **Real files are checked by hand in step 3b,** through `ks-library read`, not here.

Amended by the maintainer on 2026-12-08, with ADR 0004 §3: a library worker lowers its priority to nice 10 on macOS too (requirement 15). With `PRIO_DARWIN_BG`, it took about 300 ms to notice a stop on the maintainer's Mac, against requirement 18's 100 ms; turning off macOS's disk throttling didn't change that, and nice 10 passed.

Amended by the maintainer on 2026-12-10, in step 3b (requirement 3, criterion "Tags at the end aren't audio", and ADR 0004 §4): the hash leaves out ID3v1 and APEv2 tags at the end of the file, and `kAudioHashVersion` is 2. Step 3b's `[manual]` check found it: retagging the title of a real MP3, whose last frame was cut short and which had an ID3v1 tag, changed its hash. FFmpeg puts the bytes after a cut-short MP3 frame, and after a FLAC file's last frame, in the last packet.
