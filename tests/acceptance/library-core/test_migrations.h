// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Migration lists for the acceptance tests of specs/library-core/spec.md,
// which the tests and the helper program share: the program's own
// migrations, then the tests' (requirement 12 lets open_writer() take any
// list). The tests' migrations are numbered from the program's last, so that
// they hold whatever kSchemaVersion is.

#include <ks/library/database.h>

#include <array>
#include <span>
#include <vector>

namespace ks::library_core::test {

/// The program's version, and the tests' two after it.
inline constexpr int kProgram = library::kSchemaVersion;
inline constexpr int kNext = kProgram + 1;
inline constexpr int kAfterNext = kProgram + 2;

/// The program's migrations, then `extra`.
inline std::vector<library::Migration> program_then(std::span<const library::Migration> extra) {
    const std::span<const library::Migration> own = library::migrations();
    std::vector<library::Migration> list{own.begin(), own.end()};
    list.insert(list.end(), extra.begin(), extra.end());
    return list;
}

/// Version kNext adds `test_rows`, which the helper's `write` mode fills in
/// transactions of 1,000 rows (batch, n).
inline std::vector<library::Migration> with_rows() {
    static constexpr library::Migration kRows{
        .version = kNext,
        .sql = "CREATE TABLE test_rows (batch INTEGER NOT NULL, n INTEGER NOT NULL) STRICT;"};
    return program_then(std::span{&kRows, 1});
}

/// How many rows the slow migration inserts.
inline constexpr int kSlowRows = 200'000;

/// Version kNext adds `test_rows` with kSlowRows rows, in one migration that
/// takes long enough to be killed in.
inline std::vector<library::Migration> with_slow_migration() {
    static constexpr library::Migration kSlow{
        .version = kNext,
        .sql = "CREATE TABLE test_rows (n INTEGER NOT NULL) STRICT;\n"
               "WITH RECURSIVE c(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM c WHERE n < 200000)\n"
               "INSERT INTO test_rows SELECT n FROM c;"};
    return program_then(std::span{&kSlow, 1});
}

/// Versions kNext and kAfterNext, each adding a table: `t2` and `t3`.
inline std::vector<library::Migration> with_three() {
    static constexpr std::array<library::Migration, 2> kMore{
        library::Migration{.version = kNext, .sql = "CREATE TABLE t2 (x INTEGER) STRICT;"},
        library::Migration{.version = kAfterNext, .sql = "CREATE TABLE t3 (x INTEGER) STRICT;"},
    };
    return program_then(kMore);
}

/// As with_three(), but migration kAfterNext fails after creating `t3`.
inline std::vector<library::Migration> with_failing_third() {
    static constexpr std::array<library::Migration, 2> kMore{
        library::Migration{.version = kNext, .sql = "CREATE TABLE t2 (x INTEGER) STRICT;"},
        library::Migration{.version = kAfterNext,
                           .sql = "CREATE TABLE t3 (x INTEGER) STRICT;\n"
                                  "INSERT INTO no_such_table VALUES (1);"},
    };
    return program_then(kMore);
}

/// Version kNext only adds `t2`.
inline std::vector<library::Migration> with_two() {
    static constexpr library::Migration kTwo{.version = kNext,
                                             .sql = "CREATE TABLE t2 (x INTEGER) STRICT;"};
    return program_then(std::span{&kTwo, 1});
}

} // namespace ks::library_core::test
