#include "official_nav.h"
#include "signature_scan.h"

#include <Windows.h>

#include <array>
#include <fstream>

namespace hammer_nav {
namespace {

constexpr std::uint32_t kNavMagic = 0xFEEDFACEU;

using UtlBufferConstructor = void* (__fastcall*)(void*, int, int, int);
using SaveNavMeshToBuffer = void (__fastcall*)(void*, void*);
using UtlBufferWriteToFile = bool (__fastcall*)(void*, const char*, bool);
using UtlBufferDetachMemory = void* (__fastcall*)(void*);
using MemAllocFree = void (__cdecl*)(void*);

struct WriterApi {
    UtlBufferConstructor construct{};
    SaveNavMeshToBuffer save{};
    UtlBufferWriteToFile writeToFile{};
    UtlBufferDetachMemory detachMemory{};
    MemAllocFree freeMemory{};
};

bool ResolveWriterApi(const OfficialNavLayout& layout, WriterApi& api, std::string& error) {
    HMODULE resourceCompiler = GetModuleHandleW(L"resourcecompiler.dll");
    HMODULE tier0 = GetModuleHandleW(L"tier0.dll");
    if (resourceCompiler == nullptr || tier0 == nullptr) {
        error = "resourcecompiler.dll or tier0.dll is not loaded";
        return false;
    }
    std::uintptr_t writerAddress = 0;
    std::string signatureDiagnostic;
    if (!FindUniqueModuleSignature(resourceCompiler, layout.saveNavMeshToBufferSignature,
                                   writerAddress, signatureDiagnostic)) {
        error = "official NAV writer signature failed: " + signatureDiagnostic;
        return false;
    }
    api.save = reinterpret_cast<SaveNavMeshToBuffer>(writerAddress);
    api.construct = reinterpret_cast<UtlBufferConstructor>(GetProcAddress(
        tier0, "??0CUtlBuffer@@QEAA@HHW4BufferFlags_t@0@@Z"));
    api.writeToFile = reinterpret_cast<UtlBufferWriteToFile>(GetProcAddress(
        tier0, "?WriteToFile@CUtlBuffer@@QEAA_NPEBD_N@Z"));
    api.detachMemory = reinterpret_cast<UtlBufferDetachMemory>(GetProcAddress(
        tier0, "?DetachMemory@CUtlBuffer@@QEAAPEAXXZ"));
    api.freeMemory = reinterpret_cast<MemAllocFree>(GetProcAddress(tier0, "MemAlloc_FreeFunc"));
    if (api.save == nullptr || api.construct == nullptr || api.writeToFile == nullptr ||
        api.detachMemory == nullptr || api.freeMemory == nullptr) {
        error = "one or more official NAV writer dependencies could not be resolved";
        return false;
    }
    return true;
}

bool CallWriter(const WriterApi& api, std::uintptr_t navMeshAddress,
                const char* outputPath, void*& detachedMemory) {
    alignas(16) std::array<std::byte, 256> bufferStorage{};
    bool written = false;
    __try {
        api.construct(bufferStorage.data(), 0, 0, 0);
        api.save(reinterpret_cast<void*>(navMeshAddress), bufferStorage.data());
        written = api.writeToFile(bufferStorage.data(), outputPath, false);
        detachedMemory = api.detachMemory(bufferStorage.data());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        written = false;
    }
    return written;
}

std::string Utf8Path(const std::filesystem::path& path) {
    const std::wstring value = path.wstring();
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(),
                                         static_cast<int>(value.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}

bool ValidateNavHeader(const std::filesystem::path& path, std::string& error) {
    std::ifstream stream(path, std::ios::binary);
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    stream.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    stream.read(reinterpret_cast<char*>(&version), sizeof(version));
    if (!stream || magic != kNavMagic || version < 30 || version > 36) {
        error = "official writer output failed NAV header validation";
        return false;
    }
    return true;
}

} // namespace

bool WriteOfficialNav(std::uintptr_t navMeshAddress, const OfficialNavLayout& layout,
                      const std::filesystem::path& path, std::string& error) {
    if (navMeshAddress == 0 || layout.saveNavMeshToBufferSignature.length == 0) {
        error = "invalid CNavMesh address or official writer signature";
        return false;
    }
    std::error_code filesystemError;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), filesystemError);
        if (filesystemError) {
            error = "failed to create NAV output directory: " + filesystemError.message();
            return false;
        }
    }
    WriterApi api{};
    if (!ResolveWriterApi(layout, api, error)) return false;
    const std::string outputPath = Utf8Path(path);
    if (outputPath.empty()) {
        error = "failed to convert NAV output path to UTF-8";
        return false;
    }
    void* detachedMemory = nullptr;
    const bool written = CallWriter(api, navMeshAddress, outputPath.c_str(), detachedMemory);
    if (detachedMemory != nullptr) api.freeMemory(detachedMemory);
    if (!written) {
        error = "Valve CUtlBuffer::WriteToFile failed or the official writer faulted";
        return false;
    }
    return ValidateNavHeader(path, error);
}

} // namespace hammer_nav
