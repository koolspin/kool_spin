// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled into every program that links ks::library, under ThreadSanitizer
// only (src/library/CMakeLists.txt).
//
// SQLite reads its WAL index header without a lock, on purpose: a writer
// writes the header's two copies in one order, with a memory barrier between
// them, and a reader reads them in the other order and compares them,
// retrying if they differ, since the header may be shared between processes,
// where mutexes can't be relied on. SQLite's source calls ThreadSanitizer's
// reports of it false positives (tag-20200519-1 in sqlite3.c), and marks both
// functions SQLITE_NO_TSAN, but that only works when SQLite itself is built
// with ThreadSanitizer, and vcpkg's isn't. So a writer and a reader of one
// library on two threads of one process, as in "Scanner: written in batches",
// are reported. This suppresses those two functions' reports, and nothing
// else.

extern "C" {

// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp): the runtime's name
const char* __tsan_default_suppressions();

// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp): the runtime's name
const char* __tsan_default_suppressions() {
    return "race:walIndexTryHdr\n"
           "race:walIndexWriteHdr\n";
}

} // extern "C"
