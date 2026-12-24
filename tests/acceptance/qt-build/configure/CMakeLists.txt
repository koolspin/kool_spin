# Finds Qt as kool_spin does, and builds nothing: configure.without_qt and
# configure.without_the_ui (../CMakeLists.txt).
cmake_minimum_required(VERSION 3.28)
project(ks_configure_test LANGUAGES NONE)

include("${KS_CMAKE_DIR}/KsQt.cmake")

message(STATUS "KS_BUILD_UI: ${KS_BUILD_UI}")
if(DEFINED Qt6_DIR)
    message(STATUS "Qt: looked for")
else()
    message(STATUS "Qt: not looked for")
endif()
