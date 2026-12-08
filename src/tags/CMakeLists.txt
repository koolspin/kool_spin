# ks::tags: reading files' tags with TagLib (specs/read-job/spec.md). Only
# workers link it (ADR 0002). TagLib stays private: the public header
# includes nothing from it.

add_library(ks_tags STATIC
    tags.cpp)
add_library(ks::tags ALIAS ks_tags)

target_sources(ks_tags PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/tags/tags.h)

find_package(taglib CONFIG REQUIRED)
target_link_libraries(ks_tags
    PUBLIC ks::decode ks::ipc
    PRIVATE TagLib::tag ks::warnings)
