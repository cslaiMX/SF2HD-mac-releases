#include "program.h"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    std::string error;
    const int result = SF2HDProgramMain(argc, argv, nullptr, &error);
    if (result != 0 && !error.empty()) std::cerr << error << '\n';
    return result;
}
