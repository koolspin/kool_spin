// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for libpipewire that gives a version and has nothing else
// (specs/pipewire-backend/spec.md requirement 2).

extern "C" {
const char* pw_get_library_version();

const char* pw_get_library_version() {
    return KS_FAKE_VERSION;
}
}
