#include "runtime_config.h"
#include "signature_scan.h"

#include <Windows.h>

#include <filesystem>
#include <iostream>
#include <string>

namespace {

struct ModuleGuard {
    HMODULE value{};
    ~ModuleGuard() { if (value != nullptr) FreeLibrary(value); }
};

bool Verify(const wchar_t* label, HMODULE module,
            const hammer_nav::ModuleSignature& signature) {
    std::uintptr_t address = 0;
    std::string diagnostic;
    if (!hammer_nav::FindUniqueModuleSignature(module, signature, address, diagnostic)) {
        std::wcerr << label << L" signature failed: ";
        std::cerr << diagnostic << '\n';
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    std::wcout << label << L" rva=0x" << std::hex << (address - base) << std::dec << L" ";
    std::cout << diagnostic << '\n';
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::wcerr << L"Usage: HammerNavSignatureVerifier <config.ini> "
                      L"<navsystem.dll> <resourcecompiler.dll>\n";
        return 2;
    }

    hammer_nav::RuntimeLayout layout{};
    std::string error;
    if (!hammer_nav::LoadRuntimeLayout(std::filesystem::path(argv[1]), layout, error)) {
        std::cerr << "Runtime configuration failed validation: " << error << '\n';
        return 3;
    }

    ModuleGuard navSystem{LoadLibraryExW(argv[2], nullptr, DONT_RESOLVE_DLL_REFERENCES)};
    ModuleGuard resourceCompiler{
        LoadLibraryExW(argv[3], nullptr, DONT_RESOLVE_DLL_REFERENCES)};
    if (navSystem.value == nullptr || resourceCompiler.value == nullptr) {
        std::wcerr << L"Failed to map one or more modules without executing entry points. error="
                   << GetLastError() << L'\n';
        return 4;
    }

    const bool islandRemoval = Verify(L"nav_gen_island_removal", navSystem.value,
                                      layout.hammer.islandRemovalSignature);
    const bool islandRemovalAllHulls = Verify(
        L"nav_gen_island_removal_all_hulls", navSystem.value,
        layout.hammer.islandRemovalAllHullsSignature);
    const bool officialWriter = Verify(L"save_nav_mesh_to_buffer", resourceCompiler.value,
                                       layout.officialNav.saveNavMeshToBufferSignature);
    if (!islandRemoval || !islandRemovalAllHulls || !officialWriter) return 5;
    std::cout << "All required module signatures resolved uniquely\n";
    return 0;
}
