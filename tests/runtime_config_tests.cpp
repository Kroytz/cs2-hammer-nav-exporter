#include "runtime_config.h"

#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: HammerNavConfigTests <config.ini>\n";
        return 2;
    }
    hammer_nav::RuntimeLayout layout{};
    std::string error;
    if (!hammer_nav::LoadRuntimeLayout(std::filesystem::path(argv[1]), layout, error)) {
        std::cerr << "Runtime configuration failed validation: " << error << '\n';
        return 1;
    }
    if (layout.size != sizeof(hammer_nav::RuntimeLayout) ||
        layout.version != hammer_nav::kRuntimeLayoutVersion) {
        std::cerr << "Runtime configuration protocol metadata is invalid\n";
        return 1;
    }
    std::cout << "Runtime configuration loaded successfully\n";
    return 0;
}
