# ks-ui: the desktop UI (specs/qt-build/spec.md). Everything is in ks::ui, so
# tests can use it.

add_executable(ks-ui main.cpp)
target_link_libraries(ks-ui PRIVATE ks::ui ks::warnings)

# Next to kool_spin (requirement 10).
set_target_properties(ks-ui PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
