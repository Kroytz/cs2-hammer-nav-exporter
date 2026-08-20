#include "runtime_config.h"
#include "signature_scan.h"

#include <Windows.h>
#include <TlHelp32.h>
#include <Unknwn.h>
#include <OleAuto.h>
#include <UIAutomation.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct ComInit {
    HRESULT result{CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)};
    ~ComInit() { if (SUCCEEDED(result)) CoUninitialize(); }
};

template <typename T>
struct ComPtr {
    T* value{};
    ~ComPtr() { if (value) value->Release(); }
    T** put() { return &value; }
    T* operator->() const { return value; }
    explicit operator bool() const { return value != nullptr; }
};

struct WindowList {
    DWORD processId{};
    std::vector<HWND> windows;
};

BOOL CALLBACK CollectWindows(HWND window, LPARAM parameter) {
    auto& list = *reinterpret_cast<WindowList*>(parameter);
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (list.processId == 0 || processId == list.processId) list.windows.push_back(window);
    return TRUE;
}

void CollectThreadWindows(DWORD processId, WindowList& list) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == processId) {
                EnumThreadWindows(entry.th32ThreadID, CollectWindows,
                                  reinterpret_cast<LPARAM>(&list));
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    std::sort(list.windows.begin(), list.windows.end());
    list.windows.erase(std::unique(list.windows.begin(), list.windows.end()), list.windows.end());
}

std::wstring TakeBstr(BSTR value) {
    if (value == nullptr) return {};
    std::wstring result(value, SysStringLen(value));
    SysFreeString(value);
    return result;
}

std::wstring WindowText(HWND window) {
    const int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<std::size_t>(std::max(length, 0)) + 1, L'\0');
    if (!text.empty()) GetWindowTextW(window, text.data(), static_cast<int>(text.size()));
    if (!text.empty()) text.resize(wcslen(text.c_str()));
    return text;
}

struct RemoteModule {
    std::uintptr_t base{};
    std::size_t size{};
};

RemoteModule FindRemoteModule(DWORD processId, const wchar_t* moduleName) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    RemoteModule result{};
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, moduleName) == 0) {
                result.base = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
                result.size = entry.modBaseSize;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

void ProbeConVars(DWORD processId, const hammer_nav::HammerLayout& layout) {
    const std::array<std::pair<const wchar_t*, const hammer_nav::ModuleSignature*>, 2> signatures{{
        {L"nav_gen_island_removal", &layout.islandRemovalSignature},
        {L"nav_gen_island_removal_all_hulls", &layout.islandRemovalAllHullsSignature},
    }};
    const auto module = FindRemoteModule(processId, L"navsystem.dll");
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, processId);
    std::wcout << L"navsystem_base=0x" << std::hex << module.base << std::dec << L"\n";
    if (module.base == 0 || module.size == 0 || process == nullptr) {
        std::wcerr << L"Unable to open target or find navsystem.dll. error=" << GetLastError() << L"\n";
        if (process) CloseHandle(process);
        return;
    }
    std::vector<std::byte> image(module.size);
    SIZE_T imageBytesRead = 0;
    if (ReadProcessMemory(process, reinterpret_cast<const void*>(module.base), image.data(),
                          image.size(), &imageBytesRead) == FALSE ||
        imageBytesRead != image.size()) {
        std::wcerr << L"Unable to read the complete remote navsystem.dll image. error="
                   << GetLastError() << L"\n";
        CloseHandle(process);
        return;
    }
    for (const auto& [name, signature] : signatures) {
        std::uintptr_t address = 0;
        std::string diagnostic;
        if (!hammer_nav::FindUniqueSignatureInRange(
                image.data(), image.size(), module.base, *signature, address, diagnostic)) {
            std::wcout << L"name=" << name << L" signature=<failed> ";
            std::cout << diagnostic << '\n';
            continue;
        }
        std::uintptr_t value = 0;
        SIZE_T bytesRead = 0;
        const bool ok = ReadProcessMemory(process, reinterpret_cast<const void*>(address),
                                          &value, sizeof(value), &bytesRead) != FALSE &&
                        bytesRead == sizeof(value);
        std::wcout << L"name=" << name << L" rva=0x" << std::hex << (address - module.base)
                   << L" runtime=0x" << address
                   << L" qword=" << (ok ? L"0x" : L"<read-failed>")
                   << (ok ? value : 0) << std::dec;
        if (ok && value != 0) {
            unsigned char first = 0xFF;
            unsigned char valueByte = 0xFF;
            ReadProcessMemory(process, reinterpret_cast<const void*>(value), &first, 1, nullptr);
            ReadProcessMemory(process,
                reinterpret_cast<const void*>(value + layout.conVarValueOffset),
                &valueByte, 1, nullptr);
            std::wcout << L" pointee_byte0=" << static_cast<unsigned int>(first)
                       << L" value_byte=" << static_cast<unsigned int>(valueByte);
        }
        std::wcout << L"\n";
    }
    CloseHandle(process);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const bool listAllWindows = argc == 2 && std::wstring(argv[1]) == L"--all-windows";
    const bool probeConVars = argc == 5 && std::wstring(argv[1]) == L"--convars" &&
                              std::wstring(argv[3]) == L"--config";
    if (!listAllWindows && !probeConVars &&
        (argc != 3 || std::wstring(argv[1]) != L"--pid")) {
        std::wcerr << L"Usage: HammerNavUiProbe --pid <pid> | "
                      L"--convars <pid> --config <ini> | --all-windows\n";
        return 2;
    }
    const DWORD processId = listAllWindows ? 0 : std::wcstoul(argv[2], nullptr, 10);
    if (probeConVars) {
        hammer_nav::RuntimeLayout layout{};
        std::string error;
        if (!hammer_nav::LoadRuntimeLayout(argv[4], layout, error)) {
            std::cerr << "Failed to load runtime configuration: " << error << "\n";
            return 2;
        }
        ProbeConVars(processId, layout.hammer);
        return 0;
    }
    WindowList list{processId};
    EnumWindows(CollectWindows, reinterpret_cast<LPARAM>(&list));
    if (!listAllWindows && list.windows.empty()) CollectThreadWindows(processId, list);
    std::wcout << L"top_level_windows=" << list.windows.size() << L"\n";

    if (listAllWindows) {
        for (HWND window : list.windows) {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            wchar_t className[128]{};
            GetClassNameW(window, className, static_cast<int>(std::size(className)));
            const std::wstring title = WindowText(window);
            if (!IsWindowVisible(window) && title.empty() && wcsstr(className, L"Qt") == nullptr) continue;
            std::wcout << L"WINDOW pid=" << owner << L" hwnd=0x" << std::hex
                       << reinterpret_cast<std::uintptr_t>(window) << std::dec
                       << L" visible=" << IsWindowVisible(window) << L" class=\""
                       << className << L"\" title=\"" << title << L"\"\n";
        }
        return 0;
    }

    ComInit com;
    if (FAILED(com.result)) {
        std::wcerr << L"CoInitializeEx failed: 0x" << std::hex << com.result << L"\n";
        return 3;
    }
    ComPtr<IUIAutomation> automation;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(automation.put()));
    if (FAILED(hr)) {
        std::wcerr << L"CoCreateInstance(CUIAutomation) failed: 0x" << std::hex << hr << L"\n";
        return 4;
    }
    ComPtr<IUIAutomationCondition> condition;
    hr = automation->CreateTrueCondition(condition.put());
    if (FAILED(hr)) return 5;

    for (HWND window : list.windows) {
        std::wcout << L"WINDOW hwnd=0x" << std::hex << reinterpret_cast<std::uintptr_t>(window)
                   << std::dec << L" visible=" << IsWindowVisible(window)
                   << L" title=\"" << WindowText(window) << L"\"\n";
        ComPtr<IUIAutomationElement> root;
        if (FAILED(automation->ElementFromHandle(window, root.put()))) continue;
        ComPtr<IUIAutomationElementArray> elements;
        if (FAILED(root->FindAll(TreeScope_Subtree, condition.value, elements.put()))) continue;
        int count = 0;
        elements->get_Length(&count);
        for (int index = 0; index < count; ++index) {
            ComPtr<IUIAutomationElement> element;
            if (FAILED(elements->GetElement(index, element.put()))) continue;
            BSTR nameRaw = nullptr;
            BSTR idRaw = nullptr;
            CONTROLTYPEID controlType = 0;
            BOOL enabled = FALSE;
            BOOL offscreen = TRUE;
            element->get_CurrentName(&nameRaw);
            element->get_CurrentAutomationId(&idRaw);
            element->get_CurrentControlType(&controlType);
            element->get_CurrentIsEnabled(&enabled);
            element->get_CurrentIsOffscreen(&offscreen);
            const std::wstring name = TakeBstr(nameRaw);
            const std::wstring id = TakeBstr(idRaw);
            if (name.empty() && id.empty()) continue;
            RECT bounds{};
            element->get_CurrentBoundingRectangle(&bounds);
            std::wcout << L"  ELEMENT type=" << controlType << L" enabled=" << enabled
                       << L" offscreen=" << offscreen << L" bounds=" << bounds.left << L','
                       << bounds.top << L',' << bounds.right << L',' << bounds.bottom
                       << L" name=\"" << name << L"\" id=\"" << id << L"\"\n";
        }
    }
    return 0;
}
