# Acceptance tests for specs/qt-build/spec.md: finding Qt, ks-ui and its
# window, and Qt staying out of every other program. No test opens a window on
# a real display: each one that starts Qt asks for the offscreen platform
# itself (requirement 20).

# ---- Configuring without Qt (requirements 6 to 8) --------------------------

# A small project that includes cmake/KsQt.cmake, and is told to look for Qt
# in an empty folder only, whatever the machine has installed.
set(empty ${CMAKE_CURRENT_BINARY_DIR}/empty)
file(MAKE_DIRECTORY ${empty})
set(configure_without_qt
    ${CMAKE_COMMAND} -E env --unset=CMAKE_PREFIX_PATH --unset=Qt6_DIR --unset=Qt6_ROOT KS_QT_ROOT=${empty}
    ${CMAKE_COMMAND} --fresh -G Ninja -S ${CMAKE_CURRENT_SOURCE_DIR}/configure
    -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}
    -DKS_CMAKE_DIR=${PROJECT_SOURCE_DIR}/cmake
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF)

ks_acceptance_test(configure.without_qt EXIT 1
    EXPECT
        [[tools/qt\.sh]]
        [[-DKS_BUILD_UI=OFF]]
        [[!Qt6Config\.cmake]]
    COMMAND ${configure_without_qt} -B ${CMAKE_CURRENT_BINARY_DIR}/without_qt)

ks_acceptance_test(configure.without_the_ui EXIT 0
    EXPECT
        [[^-- KS_BUILD_UI: OFF$]]
        [[^-- Qt: not looked for$]]
    COMMAND ${configure_without_qt} -B ${CMAKE_CURRENT_BINARY_DIR}/without_the_ui
            -DKS_BUILD_UI=OFF)

if(NOT KS_BUILD_UI)
    return()
endif()

# ---- The window (requirements 11 and 14) -----------------------------------

ks_add_test(ks_qt_build_acceptance_tests
    SOURCES window_test.cpp
    LIBRARIES ks::ui)

# ---- ks-ui (requirements 11 to 13) -----------------------------------------

set(ks_ui ${CMAKE_COMMAND} -E env QT_QPA_PLATFORM=offscreen $<TARGET_FILE:ks-ui>)

ks_acceptance_test(ks-ui.help EXIT 0
    EXPECT
        [[^Usage: ks-ui]]
        [[!window open]]
    COMMAND ${ks_ui} --help)

ks_acceptance_test(ks-ui.rejects_unknown_arguments EXIT 2
    EXPECT
        [[^ks-ui: .*'--bogus']]
        [[!window open]]
    COMMAND ${ks_ui} --bogus)
# A hang here would be a window that opened.
set_tests_properties(ks-ui.help ks-ui.rejects_unknown_arguments PROPERTIES TIMEOUT 60)

add_test(NAME "ks-ui: opens its window"
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/opens_window.sh
            $<TARGET_FILE:ks-ui> ${Qt6_VERSION})

# ---- Qt stays in the UI (requirement 9) ------------------------------------

add_test(NAME programs.only_ks_ui_uses_qt
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/only_ks_ui_uses_qt.sh
            $<TARGET_FILE:ks-ui>
            $<TARGET_FILE:kool_spin>
            $<TARGET_FILE:ks-engine>
            $<TARGET_FILE:ks-worker>
            $<TARGET_FILE:ks-play>
            $<TARGET_FILE:ks-library>)
