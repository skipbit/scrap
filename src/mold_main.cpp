#include "command/driver/CurrentEnvironment.h"
#include "command/mold/MoldProgram.h"

#include <cstddef>
#include <exception>
#include <iostream>
#include <span>

/**
 * Entry point of scrap-mold.
 */
int main(int argc, char* argv[])
{
    try {
        return scrap::Command::runMoldProgram(std::span<const char* const>{ argv, static_cast<std::size_t>(argc) }, scrap::Command::currentRuntimeEnvironment());
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    }
}
