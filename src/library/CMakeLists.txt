# ks::library: the library database and the music folders
# (specs/library-core/spec.md). No Qt, and no audio-thread code: ks-library
# hosts it now, and the UI process from Phase 3 (ADR 0004 §1).

add_library(ks_library STATIC
    backups.cpp
    database.cpp
    files.cpp
    folders.cpp
    open.cpp
    paths.cpp
    reading.cpp
    scan.cpp
    walk.cpp)
add_library(ks::library ALIAS ks_library)

target_sources(ks_library PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/library/database.h
        include/ks/library/files.h
        include/ks/library/folders.h
        include/ks/library/paths.h
        include/ks/library/scan.h)

find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(SQLiteCpp CONFIG REQUIRED)
# database.h exposes the SQLiteCpp connection, and scan.h and files.h
# ks::ipc's messages, so both are public.
target_link_libraries(ks_library
    PUBLIC SQLiteCpp unofficial::sqlite3::sqlite3 ks::ipc
    PRIVATE ks::warnings)
