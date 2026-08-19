#include "export_protocol.h"
#include "runtime_config.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <filesystem>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

struct UniqueHandle {
    HANDLE value{nullptr};
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : value(handle) {}
    ~UniqueHandle() { if (value != nullptr && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    operator bool() const { return value != nullptr && value != INVALID_HANDLE_VALUE; }
};

std::optional<std::uintptr_t> FindRemoteModule(DWORD processId, const wchar_t* moduleName) {
    UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId));
    if (!snapshot) return std::nullopt;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Module32FirstW(snapshot.value, &entry)) return std::nullopt;
    do {
        if (_wcsicmp(entry.szModule, moduleName) == 0) {
            return reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
        }
    } while (Module32NextW(snapshot.value, &entry));
    return std::nullopt;
}

std::wstring ProcessBaseName(DWORD processId) {
    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
    if (!process) return {};
    std::vector<wchar_t> path(32768);
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process.value, 0, path.data(), &size)) return {};
    return std::filesystem::path(std::wstring(path.data(), size)).filename().wstring();
}

std::uintptr_t RemoteKernelProcedure(DWORD processId, const char* procedure) {
    HMODULE localKernel = GetModuleHandleW(L"kernel32.dll");
    FARPROC localProcedure = GetProcAddress(localKernel, procedure);
    const auto remoteKernel = FindRemoteModule(processId, L"kernel32.dll");
    if (localKernel == nullptr || localProcedure == nullptr || !remoteKernel) return 0;
    const auto offset = reinterpret_cast<std::uintptr_t>(localProcedure) -
                        reinterpret_cast<std::uintptr_t>(localKernel);
    return *remoteKernel + offset;
}

bool RunRemoteThread(HANDLE process, std::uintptr_t start, void* parameter,
                     DWORD timeoutMilliseconds, DWORD& exitCode) {
    UniqueHandle thread(CreateRemoteThread(process, nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(start), parameter, 0, nullptr));
    if (!thread) return false;
    const DWORD waitResult = WaitForSingleObject(thread.value, timeoutMilliseconds);
    if (waitResult != WAIT_OBJECT_0) {
        if (waitResult == WAIT_TIMEOUT) SetLastError(ERROR_TIMEOUT);
        return false;
    }
    return GetExitCodeThread(thread.value, &exitCode) != FALSE;
}

void PrintUsage() {
    std::wcerr
        << L"This loader is inert unless both --inject and --allow-injection are supplied.\n"
        << L"Usage:\n"
        << L"  HammerNavInjector --inject --allow-injection --pid <pid> --dll <path> --config <ini>\n"
        << L"    --out <nav path> [--json <optional json path>] [--log <log path>]\n"
        << L"    --expected-areas <count>\n"
        << L"  HammerNavInjector --inject --allow-injection --generate-only --pid <pid>\n"
        << L"    --dll <path> --config <ini> --log <log path> [--keep-all-islands]\n"
        << L"  HammerNavInjector --inject --allow-injection --probe-actions --pid <pid>\n"
        << L"    --dll <path> --config <ini> --log <log path>\n"
        << L"  HammerNavInjector --inject --allow-injection --probe-status --pid <pid>\n"
        << L"    --dll <path> --config <ini> --log <log path>\n"
        << L"  HammerNavInjector --inject --allow-injection --open-navigation --pid <pid>\n"
        << L"    --dll <path> --config <ini> --log <log path>\n";
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool inject = false;
    bool allowed = false;
    bool generateOnly = false;
    bool probeActions = false;
    bool probeStatus = false;
    bool openNavigation = false;
    bool keepAllIslands = false;
    DWORD processId = 0;
    std::uint32_t expectedAreas = 0;
    std::filesystem::path dllPath;
    std::filesystem::path configPath;
    std::filesystem::path outputPath;
    std::filesystem::path jsonOutputPath;
    std::filesystem::path logPath;

    for (int index = 1; index < argc; ++index) {
        const std::wstring argument = argv[index];
        auto requireValue = [&](const wchar_t* name) -> const wchar_t* {
            if (index + 1 >= argc) {
                std::wcerr << L"Missing value for " << name << L"\n";
                std::exit(2);
            }
            return argv[++index];
        };
        if (argument == L"--inject") inject = true;
        else if (argument == L"--allow-injection") allowed = true;
        else if (argument == L"--generate-only") generateOnly = true;
        else if (argument == L"--probe-actions") { generateOnly = true; probeActions = true; }
        else if (argument == L"--probe-status") { generateOnly = true; probeStatus = true; }
        else if (argument == L"--open-navigation") { generateOnly = true; openNavigation = true; }
        else if (argument == L"--keep-all-islands") keepAllIslands = true;
        else if (argument == L"--pid") processId = std::stoul(requireValue(L"--pid"));
        else if (argument == L"--dll") dllPath = requireValue(L"--dll");
        else if (argument == L"--config") configPath = requireValue(L"--config");
        else if (argument == L"--out") outputPath = requireValue(L"--out");
        else if (argument == L"--json") jsonOutputPath = requireValue(L"--json");
        else if (argument == L"--log") logPath = requireValue(L"--log");
        else if (argument == L"--expected-areas") expectedAreas = std::stoul(requireValue(L"--expected-areas"));
        else { std::wcerr << L"Unknown argument: " << argument << L"\n"; return 2; }
    }

    if (!inject || !allowed) {
        PrintUsage();
        return 3;
    }
    if (processId == 0 || dllPath.empty() || configPath.empty() ||
        (!generateOnly && (outputPath.empty() || expectedAreas == 0)) ||
        (generateOnly && logPath.empty())) {
        if (!generateOnly && expectedAreas == 0) {
            std::wcerr << L"--expected-areas must be a non-zero count shown by Nav Preview.\n";
        }
        PrintUsage();
        return 2;
    }
    if (keepAllIslands && (!generateOnly || probeActions || probeStatus || openNavigation)) {
        std::wcerr << L"--keep-all-islands is valid only with --generate-only.\n";
        return 2;
    }

    const std::wstring processName = ProcessBaseName(processId);
    if (_wcsicmp(processName.c_str(), L"cs2.exe") != 0 &&
        _wcsicmp(processName.c_str(), L"csgocfg.exe") != 0) {
        std::wcerr << L"Refusing target process: " << processName << L"\n";
        return 4;
    }

    dllPath = std::filesystem::absolute(dllPath);
    configPath = std::filesystem::absolute(configPath);
    if (!outputPath.empty()) outputPath = std::filesystem::absolute(outputPath);
    if (!jsonOutputPath.empty()) jsonOutputPath = std::filesystem::absolute(jsonOutputPath);
    if (logPath.empty()) logPath = outputPath.wstring() + L".log";
    else logPath = std::filesystem::absolute(logPath);
    if (!std::filesystem::is_regular_file(dllPath)) {
        std::wcerr << L"DLL does not exist: " << dllPath << L"\n";
        return 5;
    }
    hammer_nav::RuntimeLayout runtimeLayout{};
    std::string configError;
    if (!hammer_nav::LoadRuntimeLayout(configPath, runtimeLayout, configError)) {
        std::wcerr << L"Failed to load runtime configuration " << configPath << L"\n";
        std::cerr << configError << "\n";
        return 5;
    }

    UniqueHandle process(OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                     PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                     FALSE, processId));
    if (!process) {
        std::wcerr << L"OpenProcess failed: " << GetLastError() << L"\n";
        return 6;
    }

    const std::wstring dllString = dllPath.wstring();
    const SIZE_T dllBytes = (dllString.size() + 1) * sizeof(wchar_t);
    void* remoteDllPath = VirtualAllocEx(process.value, nullptr, dllBytes,
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remoteDllPath == nullptr ||
        !WriteProcessMemory(process.value, remoteDllPath, dllString.c_str(), dllBytes, nullptr)) {
        std::wcerr << L"Failed to stage DLL path: " << GetLastError() << L"\n";
        return 7;
    }

    const std::uintptr_t loadLibrary = RemoteKernelProcedure(processId, "LoadLibraryW");
    DWORD remoteModule32 = 0;
    if (loadLibrary == 0 || !RunRemoteThread(process.value, loadLibrary, remoteDllPath, 60'000, remoteModule32)) {
        std::wcerr << L"Remote LoadLibraryW failed: " << GetLastError() << L"\n";
        return 8;
    }
    VirtualFreeEx(process.value, remoteDllPath, 0, MEM_RELEASE);

    const auto remoteModule = FindRemoteModule(processId, dllPath.filename().c_str());
    if (!remoteModule) {
        std::wcerr << L"Injected module was not found in target module list.\n";
        return 9;
    }

    HMODULE localImage = LoadLibraryExW(dllPath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    const char* exportName = generateOnly ? "HammerNavGenerateStart" : "HammerNavExportStart";
    FARPROC localExport = localImage ? GetProcAddress(localImage, exportName) : nullptr;
    if (localImage == nullptr || localExport == nullptr) {
        std::wcerr << L"Failed to resolve " << exportName << L".\n";
        return 10;
    }
    const std::uintptr_t exportOffset = reinterpret_cast<std::uintptr_t>(localExport) -
                                        reinterpret_cast<std::uintptr_t>(localImage);
    FreeLibrary(localImage);

    std::vector<std::byte> requestBytes;
    if (generateOnly) {
        hammer_nav::GenerateRequest request{};
        request.action = probeActions ? 1U : (openNavigation ? 2U : (probeStatus ? 3U : 0U));
        if (keepAllIslands) request.options |= hammer_nav::kGenerateKeepAllIslands;
        request.layout = runtimeLayout;
        wcsncpy_s(request.logPath, logPath.c_str(), _TRUNCATE);
        const auto* begin = reinterpret_cast<const std::byte*>(&request);
        requestBytes.assign(begin, begin + sizeof(request));
    } else {
        hammer_nav::ExportRequest request{};
        request.expectedAreaCount = expectedAreas;
        request.layout = runtimeLayout;
        if (!jsonOutputPath.empty()) request.options |= hammer_nav::kExportJson;
        wcsncpy_s(request.outputPath, outputPath.c_str(), _TRUNCATE);
        if (!jsonOutputPath.empty()) {
            wcsncpy_s(request.jsonOutputPath, jsonOutputPath.c_str(), _TRUNCATE);
        }
        wcsncpy_s(request.logPath, logPath.c_str(), _TRUNCATE);
        const auto* begin = reinterpret_cast<const std::byte*>(&request);
        requestBytes.assign(begin, begin + sizeof(request));
    }
    void* remoteRequest = VirtualAllocEx(process.value, nullptr, requestBytes.size(),
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remoteRequest == nullptr ||
        !WriteProcessMemory(process.value, remoteRequest, requestBytes.data(), requestBytes.size(), nullptr)) {
        std::wcerr << L"Failed to stage export request: " << GetLastError() << L"\n";
        return 11;
    }

    DWORD exportResult = 0;
    const DWORD callTimeout = generateOnly ? 3'600'000 : 180'000;
    const bool called = RunRemoteThread(process.value, *remoteModule + exportOffset,
                                        remoteRequest, callTimeout, exportResult);
    VirtualFreeEx(process.value, remoteRequest, 0, MEM_RELEASE);

    if (!called) {
        std::wcerr << L"Remote operation did not complete; DLL is intentionally left loaded "
                      L"to avoid unloading code beneath a live thread. Error: "
                   << GetLastError() << L"\n";
        return 12;
    }

    const std::uintptr_t freeLibrary = RemoteKernelProcedure(processId, "FreeLibrary");
    DWORD ignored = 0;
    if (freeLibrary != 0) {
        RunRemoteThread(process.value, freeLibrary,
                        reinterpret_cast<void*>(*remoteModule), 30'000, ignored);
    }

    if (exportResult != 0) {
        std::wcerr << (generateOnly ? L"Generator" : L"Exporter")
                   << L" returned code " << exportResult << L"; see " << logPath << L"\n";
        return 20 + static_cast<int>(exportResult);
    }
    if (probeActions) std::wcout << L"Qt control probe completed.\n";
    else if (probeStatus) std::wcout << L"Qt status probe completed.\n";
    else if (openNavigation) std::wcout << L"Qt Navigation click completed.\n";
    else if (generateOnly) std::wcout << L"Generation call completed.\n";
    else {
        std::wcout << L"Official NAV export completed: " << outputPath << L"\n";
        if (!jsonOutputPath.empty()) {
            std::wcout << L"Optional JSON export completed: " << jsonOutputPath << L"\n";
        }
    }
    return 0;
}
