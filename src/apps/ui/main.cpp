// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/run.h>

#include <iostream>

int main(int argc, char** argv) {
    return ks::ui::main_entry(argc, argv, std::cout, std::cerr);
}
