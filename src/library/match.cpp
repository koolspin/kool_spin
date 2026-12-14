// SPDX-License-Identifier: GPL-3.0-or-later
// A search's terms as an FTS5 `MATCH` expression, through the index's own
// tokenizer (specs/search/spec.md requirements 6 to 8).

#include "query.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <sqlite3.h>

#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library::detail {

namespace {

struct Finalize {
    void operator()(sqlite3_stmt* statement) const noexcept { ::sqlite3_finalize(statement); }
};

/// The index's tokenizer arguments, as migration 3 declares them.
constexpr const char* kTokenizerName = "unicode61";

/// Collects a tokenizer's tokens into a std::vector<std::string>. A C
/// callback, so nothing may throw out of it.
int collect_token(void* context, int flags, const char* token, int size, int /*start*/,
                  int /*end*/) noexcept {
    // A colocated token is a synonym at the previous token's position;
    // unicode61 makes none, and a phrase has one token per position.
    if ((flags & FTS5_TOKEN_COLOCATED) != 0) {
        return SQLITE_OK;
    }
    if (size <= 0) {
        return SQLITE_OK;
    }
    try {
        static_cast<std::vector<std::string>*>(context)->emplace_back(
            token, static_cast<std::size_t>(size));
    } catch (const std::bad_alloc&) {
        return SQLITE_NOMEM;
    }
    return SQLITE_OK;
}

/// Appends `token` to `out` as an FTS5 string: double-quoted, with each `"`
/// doubled.
void append_quoted(std::string& out, std::string_view token) {
    out.push_back('"');
    for (const char c : token) {
        if (c == '"') {
            out.push_back('"');
        }
        out.push_back(c);
    }
    out.push_back('"');
}

} // namespace

Tokenizer::Tokenizer(const SQLite::Database& db) {
    sqlite3* const handle = db.getHandle();
    sqlite3_stmt* raw = nullptr;
    int result = ::sqlite3_prepare_v2(handle, "SELECT fts5(?1)", -1, &raw, nullptr);
    const std::unique_ptr<sqlite3_stmt, Finalize> statement{raw};
    if (result != SQLITE_OK) {
        throw SQLite::Exception(handle, result);
    }
    fts5_api* api = nullptr;
    result = ::sqlite3_bind_pointer(statement.get(), 1, static_cast<void*>(&api), "fts5_api_ptr",
                                    nullptr);
    if (result != SQLITE_OK) {
        throw SQLite::Exception(handle, result);
    }
    result = ::sqlite3_step(statement.get());
    steps_ = static_cast<std::uint64_t>(
        ::sqlite3_stmt_status(statement.get(), SQLITE_STMTSTATUS_VM_STEP, 0));
    if (result != SQLITE_ROW) {
        throw SQLite::Exception(handle, result);
    }
    if (api == nullptr || api->iVersion < 2) {
        throw SQLite::Exception("FTS5 isn't available");
    }
    void* user_data = nullptr;
    result = api->xFindTokenizer(api, kTokenizerName, &user_data, &methods_);
    if (result != SQLITE_OK) {
        throw SQLite::Exception("FTS5 has no unicode61 tokenizer", result);
    }
    std::array<const char*, 2> arguments{"remove_diacritics", "2"};
    result = methods_.xCreate(user_data, arguments.data(), static_cast<int>(arguments.size()),
                              &instance_);
    if (result != SQLITE_OK || instance_ == nullptr) {
        instance_ = nullptr;
        throw SQLite::Exception("can't create FTS5's unicode61 tokenizer", result);
    }
}

Tokenizer::~Tokenizer() {
    if (instance_ != nullptr) {
        methods_.xDelete(instance_);
    }
}

std::vector<std::string> Tokenizer::tokens(std::string_view text) const {
    std::vector<std::string> tokens;
    if (text.empty()) {
        return tokens;
    }
    if (text.size() > static_cast<std::size_t>(INT_MAX)) {
        throw SQLite::Exception("the text is too long to tokenize");
    }
    const int result = methods_.xTokenize(instance_, &tokens, FTS5_TOKENIZE_QUERY, text.data(),
                                          static_cast<int>(text.size()), &collect_token);
    if (result != SQLITE_OK) {
        throw SQLite::Exception("FTS5's unicode61 tokenizer failed", result);
    }
    return tokens;
}

std::optional<std::string> match_expression(const Tokenizer& tokenizer,
                                            std::span<const Term> terms) {
    std::string expression;
    for (const Term& term : terms) {
        const std::vector<std::string> tokens = tokenizer.tokens(term.text);
        if (tokens.empty()) {
            continue;
        }
        if (!expression.empty()) {
            expression += " AND ";
        }
        if (term.column) {
            expression += column_name(*term.column);
            expression += " : (";
        }
        bool first = true;
        for (const std::string& token : tokens) {
            if (!first) {
                expression += " + ";
            }
            first = false;
            append_quoted(expression, token);
        }
        expression += '*';
        if (term.column) {
            expression += ')';
        }
    }
    if (expression.empty()) {
        return std::nullopt;
    }
    return expression;
}

} // namespace ks::library::detail
