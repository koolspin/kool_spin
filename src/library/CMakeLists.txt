# ks::library: the library database and the music folders
# (specs/library-core/spec.md). No Qt, and no audio-thread code: ks-library
# hosts it now, and the UI process from Phase 3 (ADR 0004 §1).

add_library(ks_library STATIC
    analyses.cpp
    analysis_cache.cpp
    analyze.cpp
    analyze_plan.cpp
    backups.cpp
    database.cpp
    files.cpp
    folders.cpp
    match.cpp
    open.cpp
    paths.cpp
    query.cpp
    reading.cpp
    rows.cpp
    scan.cpp
    search.cpp
    walk.cpp)
add_library(ks::library ALIAS ks_library)

target_sources(ks_library PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/library/analyses.h
        include/ks/library/analysis_cache.h
        include/ks/library/analyze.h
        include/ks/library/database.h
        include/ks/library/files.h
        include/ks/library/folders.h
        include/ks/library/paths.h
        include/ks/library/scan.h
        include/ks/library/search.h)

find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(SQLiteCpp CONFIG REQUIRED)
# database.h exposes the SQLiteCpp connection, scan.h and files.h ks::ipc's
# messages, and analyze.h the analysis results, so all three are public.
# ks::analysis_results has no dependencies: not the analyzers, which only
# workers link (specs/analysis-storage/spec.md requirement 29).
target_link_libraries(ks_library
    PUBLIC SQLiteCpp unofficial::sqlite3::sqlite3 ks::ipc ks::analysis_results
    PRIVATE ks::warnings)

# Under ThreadSanitizer, every program that links ks::library suppresses the
# reports of SQLite's lock-free WAL index header (tsan_suppressions.cpp). An
# interface source, so it's compiled into each program: from a static
# library, the linker wouldn't take it in place of the runtime's weak default.
if(KS_SANITIZER STREQUAL "tsan")
    target_sources(ks_library INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/tsan_suppressions.cpp)
endif()
