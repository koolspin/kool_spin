// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/library_app/run.h>

#include <iostream>

int main(int argc, char** argv) {
    return ks::library_app::main_entry(argc, argv, std::cout, std::cerr);
}
