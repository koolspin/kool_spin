# FindEbur128: libebur128, EBU R 128 loudness measurement (MIT).
#
# vcpkg's port installs the header, the library, and a pkg-config file, but
# no CMake package, so this finds them and defines Ebur128::ebur128.

find_path(EBUR128_INCLUDE_DIR ebur128.h)
find_library(EBUR128_LIBRARY NAMES ebur128)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Ebur128 REQUIRED_VARS EBUR128_LIBRARY EBUR128_INCLUDE_DIR)

if(Ebur128_FOUND AND NOT TARGET Ebur128::ebur128)
    add_library(Ebur128::ebur128 UNKNOWN IMPORTED)
    set_target_properties(Ebur128::ebur128 PROPERTIES
        IMPORTED_LOCATION "${EBUR128_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${EBUR128_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "$<$<PLATFORM_ID:Linux>:m>")
endif()

mark_as_advanced(EBUR128_INCLUDE_DIR EBUR128_LIBRARY)
