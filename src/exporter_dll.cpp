#include "export_protocol.h"
#include "nav_extract.h"
#include "official_nav.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <filesystem>
#include <fstream>
#include <exception>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstring>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

void AppendLog(const wchar_t* path, const std::string& message) {
    if (path == nullptr || *path == L'\0') {
        return;
    }
    std::ofstream stream(std::filesystem::path(path), std::ios::binary | std::ios::app);
    if (stream) {
        stream << message << '\n';
    }
}

void AppendLogLiteral(const wchar_t* path, const char* message) {
    AppendLog(path, std::string(message));
}

bool CopyRequest(const void* parameter, hammer_nav::ExportRequest& request) {
    __try {
        request = *static_cast<const hammer_nav::ExportRequest*>(parameter);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CopyGenerateRequest(const void* parameter, hammer_nav::GenerateRequest& request) {
    __try {
        request = *static_cast<const hammer_nav::GenerateRequest*>(parameter);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr UINT kGenerateMessage = WM_APP + 0x54A;
constexpr UINT_PTR kSecondStageTimer = 0x54B;

std::atomic<bool> g_generateActive{false};
WNDPROC g_originalWindowProc = nullptr;
HWND g_dispatchWindow = nullptr;
HANDLE g_generateDone = nullptr;
std::uintptr_t g_toolObject = 0;
std::uintptr_t g_generateFunction = 0;
DWORD g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::UiDispatchFailed);
wchar_t g_uiLogPath[hammer_nav::kPathCapacity]{};
bool g_probeActionsOnly = false;
bool g_probeStatusOnly = false;
bool g_openNavigationOnly = false;
int g_uiStage = 0;
bool* g_navEditingFlag = nullptr;
bool g_savedNavEditingFlag = false;
bool g_navEditingFlagOverridden = false;
hammer_nav::RuntimeLayout g_runtimeLayout{};

std::string PointerText(const char* label, std::uintptr_t value);

bool IsReadableAddress(std::uintptr_t address, std::size_t size) {
    MEMORY_BASIC_INFORMATION region{};
    if (address == 0 || VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) == 0 ||
        region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        return false;
    }
    const auto end = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
    return address <= end && size <= end - address;
}

bool IsWritableRegion(DWORD protection) {
    if ((protection & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    switch (protection & 0xFF) {
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

bool SafeReadPointer(std::uintptr_t address, std::uintptr_t& value) {
    if (!IsReadableAddress(address, sizeof(value))) return false;
    __try {
        value = *reinterpret_cast<const std::uintptr_t*>(address);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::uintptr_t FindHammerNavTool(std::uintptr_t hammerBase,
                                 const hammer_nav::HammerLayout& layout,
                                 std::string& diagnostic) {
    const std::array<std::pair<std::size_t, std::uintptr_t>, 5> expected{{
        {layout.toolVtableOffsets[0], hammerBase + layout.toolVtableRvas[0]},
        {layout.toolVtableOffsets[1], hammerBase + layout.toolVtableRvas[1]},
        {layout.toolVtableOffsets[2], hammerBase + layout.toolVtableRvas[2]},
        {layout.toolVtableOffsets[3], hammerBase + layout.toolVtableRvas[3]},
        {layout.toolVtableOffsets[4], hammerBase + layout.toolVtableRvas[4]},
    }};
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    auto cursor = reinterpret_cast<std::uintptr_t>(info.lpMinimumApplicationAddress);
    const auto maximum = reinterpret_cast<std::uintptr_t>(info.lpMaximumApplicationAddress);
    constexpr std::size_t kChunkSize = 4 * 1024 * 1024;
    std::vector<std::byte> buffer(kChunkSize);
    const auto needle = expected[0].second;
    const auto firstByte = static_cast<unsigned char>(needle & 0xFF);
    std::uint64_t scannedBytes = 0;
    std::uint64_t mainVtableOccurrences = 0;
    std::ostringstream candidateDetails;
    while (cursor < maximum) {
        MEMORY_BASIC_INFORMATION region{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &region, sizeof(region)) == 0) break;
        const auto base = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto size = static_cast<std::size_t>(region.RegionSize);
        if (region.State == MEM_COMMIT && IsWritableRegion(region.Protect)) {
            for (std::size_t offset = 0; offset < size; offset += kChunkSize) {
                const std::size_t request = (std::min)(kChunkSize, size - offset);
                SIZE_T bytesRead = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + offset),
                                       buffer.data(), request, &bytesRead)) {
                    continue;
                }
                scannedBytes += bytesRead;
                const auto* search = buffer.data();
                const auto* end = buffer.data() + bytesRead;
                while (search + sizeof(needle) <= end) {
                    const void* foundByte = std::memchr(search, firstByte,
                        static_cast<std::size_t>(end - search));
                    if (foundByte == nullptr) break;
                    const auto* found = static_cast<const std::byte*>(foundByte);
                    if (found + sizeof(needle) <= end &&
                        std::memcmp(found, &needle, sizeof(needle)) == 0) {
                        ++mainVtableOccurrences;
                        const auto position = static_cast<std::size_t>(found - buffer.data());
                        const auto candidate = base + offset + position;
                        bool matches = true;
                        std::size_t matchedFields = 0;
                        for (const auto& [fieldOffset, value] : expected) {
                            std::uintptr_t actual = 0;
                            if (!SafeReadPointer(candidate + fieldOffset, actual) || actual != value) {
                                matches = false;
                            } else {
                                ++matchedFields;
                            }
                        }
                        if (mainVtableOccurrences <= 8) {
                            std::uintptr_t mapDocument = 0;
                            std::uintptr_t ui = 0;
                            SafeReadPointer(candidate + layout.toolDocumentOffset, mapDocument);
                            SafeReadPointer(candidate + layout.toolUiOffset, ui);
                            candidateDetails << " candidate=0x" << std::hex << candidate
                                             << std::dec << " matched_vptrs=" << matchedFields
                                             << " map=0x" << std::hex << mapDocument
                                             << " ui=0x" << ui << std::dec;
                        }
                        if (matches) {
                            std::uintptr_t mapDocument = 0;
                            std::uintptr_t ui = 0;
                            if (SafeReadPointer(candidate + layout.toolDocumentOffset, mapDocument) &&
                                mapDocument != 0 &&
                                SafeReadPointer(candidate + layout.toolUiOffset, ui) && ui != 0 &&
                                IsReadableAddress(mapDocument, layout.documentMinimumReadableSize)) {
                                std::ostringstream stream;
                                stream << "located CToolNavMeshPolyclip after scanning "
                                       << scannedBytes << " writable bytes; main_vtable_occurrences="
                                       << mainVtableOccurrences;
                                diagnostic = stream.str();
                                return candidate;
                            }
                        }
                    }
                    search = found + 1;
                }
            }
        }
        const auto next = base + size;
        if (next <= cursor) break;
        cursor = next;
    }
    std::ostringstream stream;
    stream << "scanned " << scannedBytes
           << " writable bytes without a validated CToolNavMeshPolyclip; main_vtable_occurrences="
           << mainVtableOccurrences << candidateDetails.str();
    diagnostic = stream.str();
    return 0;
}

std::uintptr_t FindHammerNavToolFromUi(std::uintptr_t hammerBase,
                                       const hammer_nav::HammerLayout& layout,
                                       std::string& diagnostic) {
    constexpr std::size_t kChunkSize = 4 * 1024 * 1024;
    const auto uiVtable = hammerBase + layout.toolUiVtableRvas[0];
    const auto uiVtable0 = hammerBase + layout.toolUiVtableRvas[1];
    const auto firstByte = static_cast<unsigned char>(uiVtable & 0xFF);
    std::vector<std::byte> buffer(kChunkSize);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    auto cursor = reinterpret_cast<std::uintptr_t>(info.lpMinimumApplicationAddress);
    const auto maximum = reinterpret_cast<std::uintptr_t>(info.lpMaximumApplicationAddress);
    std::uint64_t scannedBytes = 0;
    std::uint64_t occurrences = 0;

    while (cursor < maximum) {
        MEMORY_BASIC_INFORMATION region{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &region, sizeof(region)) == 0) break;
        const auto base = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto size = static_cast<std::size_t>(region.RegionSize);
        if (region.State == MEM_COMMIT && IsWritableRegion(region.Protect)) {
            for (std::size_t offset = 0; offset < size; offset += kChunkSize) {
                const std::size_t request = (std::min)(kChunkSize, size - offset);
                SIZE_T bytesRead = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + offset),
                                       buffer.data(), request, &bytesRead)) continue;
                scannedBytes += bytesRead;
                const auto* search = buffer.data();
                const auto* end = buffer.data() + bytesRead;
                while (search + sizeof(uiVtable) <= end) {
                    const void* foundByte = std::memchr(search, firstByte,
                        static_cast<std::size_t>(end - search));
                    if (foundByte == nullptr) break;
                    const auto* found = static_cast<const std::byte*>(foundByte);
                    if (found + sizeof(uiVtable) <= end &&
                        std::memcmp(found, &uiVtable, sizeof(uiVtable)) == 0) {
                        ++occurrences;
                        const auto position = static_cast<std::size_t>(found - buffer.data());
                        const auto ui = base + offset + position;
                        std::uintptr_t secondVtable = 0;
                        std::uintptr_t tool = 0;
                        std::uintptr_t mapDocument = 0;
                        if (SafeReadPointer(ui + layout.uiSecondVtableOffset, secondVtable) &&
                            secondVtable == uiVtable0 &&
                            SafeReadPointer(ui + layout.uiToolOffset, tool) && tool != 0 &&
                            IsReadableAddress(tool, layout.toolMinimumReadableSize) &&
                            SafeReadPointer(tool + layout.toolDocumentOffset, mapDocument) &&
                            mapDocument != 0 &&
                            IsReadableAddress(mapDocument, layout.documentMinimumReadableSize)) {
                            std::ostringstream stream;
                            stream << "located CQToolNavMeshPolyclipUI after scanning "
                                   << scannedBytes << " writable bytes; occurrences=" << occurrences;
                            diagnostic = stream.str();
                            return tool;
                        }
                    }
                    search = found + 1;
                }
            }
        }
        const auto next = base + size;
        if (next <= cursor) break;
        cursor = next;
    }
    std::ostringstream stream;
    stream << "scanned " << scannedBytes
           << " writable bytes without a validated CQToolNavMeshPolyclipUI; occurrences="
           << occurrences;
    diagnostic = stream.str();
    return 0;
}

struct WindowCandidate {
    DWORD processId{};
    HWND window{};
    int score{-1};
};

BOOL CALLBACK FindWindowCallback(HWND window, LPARAM parameter) {
    auto& candidate = *reinterpret_cast<WindowCandidate*>(parameter);
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId != candidate.processId) return TRUE;
    wchar_t className[128]{};
    wchar_t title[256]{};
    GetClassNameW(window, className, static_cast<int>(std::size(className)));
    GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    int score = IsWindowVisible(window) ? 100 : 0;
    if (GetWindow(window, GW_OWNER) == nullptr) score += 30;
    if (wcsstr(className, L"Qt") != nullptr) score += 40;
    if (title[0] != L'\0') score += 10;
    if (score > candidate.score) {
        candidate.window = window;
        candidate.score = score;
    }
    return TRUE;
}

void FindThreadWindow(WindowCandidate& candidate) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == candidate.processId) {
                EnumThreadWindows(entry.th32ThreadID, FindWindowCallback,
                                  reinterpret_cast<LPARAM>(&candidate));
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

bool ReadQtPointerList(const void* listObject, std::vector<void*>& values) {
    values.clear();
    if (listObject == nullptr || !IsReadableAddress(reinterpret_cast<std::uintptr_t>(listObject),
                                                    sizeof(std::uintptr_t))) return false;
    std::uintptr_t data = 0;
    if (!SafeReadPointer(reinterpret_cast<std::uintptr_t>(listObject), data) || data == 0 ||
        !IsReadableAddress(data, g_runtimeLayout.hammer.qtListDataOffset)) return false;
    std::int32_t begin = 0;
    std::int32_t end = 0;
    __try {
        begin = *reinterpret_cast<const std::int32_t*>(
            data + g_runtimeLayout.hammer.qtListBeginOffset);
        end = *reinterpret_cast<const std::int32_t*>(
            data + g_runtimeLayout.hammer.qtListEndOffset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (begin < 0 || end < begin || end - begin > 1'000'000) return false;
    const auto array = data + g_runtimeLayout.hammer.qtListDataOffset +
        static_cast<std::uintptr_t>(begin) * sizeof(std::uintptr_t);
    if (!IsReadableAddress(array, static_cast<std::size_t>(end - begin) * sizeof(std::uintptr_t))) {
        return false;
    }
    values.reserve(static_cast<std::size_t>(end - begin));
    for (std::int32_t index = begin; index < end; ++index) {
        std::uintptr_t value = 0;
        if (SafeReadPointer(data + g_runtimeLayout.hammer.qtListDataOffset +
                            static_cast<std::uintptr_t>(index) * sizeof(std::uintptr_t),
                            value) && value != 0) {
            values.push_back(reinterpret_cast<void*>(value));
        }
    }
    return true;
}

bool ClickQtButtonByText(const char* wantedText) {
    HMODULE qtCore = GetModuleHandleW(L"Qt5Core.dll");
    HMODULE qtWidgets = GetModuleHandleW(L"Qt5Widgets.dll");
    if (qtCore == nullptr || qtWidgets == nullptr) {
        AppendLog(g_uiLogPath, "Qt5Core.dll or Qt5Widgets.dll is not loaded");
        return false;
    }
    using TopLevelWidgetsFn = void(__fastcall*)(void* result);
    using ChildrenFn = const void*(__fastcall*)(const void* object);
    using InheritsFn = bool(__fastcall*)(const void* object, const char* className);
    using ButtonTextFn = void(__fastcall*)(const void* button, void* result);
    using ActionTextFn = void(__fastcall*)(const void* action, void* result);
    using LabelTextFn = void(__fastcall*)(const void* label, void* result);
    using QStringSizeFn = int(__fastcall*)(const void* stringObject);
    using QStringUtf16Fn = const unsigned short*(__fastcall*)(const void* stringObject);
    using QStringDtorFn = void(__fastcall*)(void* stringObject);
    using ButtonClickFn = void(__fastcall*)(void* button);
    using WidgetIsVisibleFn = bool(__fastcall*)(const void* widget);
    using ActionIsVisibleFn = bool(__fastcall*)(const void* action);

    auto topLevelWidgets = reinterpret_cast<TopLevelWidgetsFn>(GetProcAddress(
        qtWidgets, "?topLevelWidgets@QApplication@@SA?AV?$QList@PEAVQWidget@@@@XZ"));
    auto children = reinterpret_cast<ChildrenFn>(GetProcAddress(
        qtCore, "?children@QObject@@QEBAAEBV?$QList@PEAVQObject@@@@XZ"));
    auto inherits = reinterpret_cast<InheritsFn>(GetProcAddress(
        qtCore, "?inherits@QObject@@QEBA_NPEBD@Z"));
    auto buttonText = reinterpret_cast<ButtonTextFn>(GetProcAddress(
        qtWidgets, "?text@QAbstractButton@@QEBA?AVQString@@XZ"));
    auto actionText = reinterpret_cast<ActionTextFn>(GetProcAddress(
        qtWidgets, "?text@QAction@@QEBA?AVQString@@XZ"));
    auto labelText = reinterpret_cast<LabelTextFn>(GetProcAddress(
        qtWidgets, "?text@QLabel@@QEBA?AVQString@@XZ"));
    auto stringSize = reinterpret_cast<QStringSizeFn>(GetProcAddress(
        qtCore, "?size@QString@@QEBAHXZ"));
    auto stringUtf16 = reinterpret_cast<QStringUtf16Fn>(GetProcAddress(
        qtCore, "?utf16@QString@@QEBAPEBGXZ"));
    auto stringDtor = reinterpret_cast<QStringDtorFn>(GetProcAddress(
        qtCore, "??1QString@@QEAA@XZ"));
    auto buttonClick = reinterpret_cast<ButtonClickFn>(GetProcAddress(
        qtWidgets, "?click@QAbstractButton@@QEAAXXZ"));
    auto widgetIsVisible = reinterpret_cast<WidgetIsVisibleFn>(GetProcAddress(
        qtWidgets, "?isVisible@QWidget@@QEBA_NXZ"));
    auto actionIsVisible = reinterpret_cast<ActionIsVisibleFn>(GetProcAddress(
        qtWidgets, "?isVisible@QAction@@QEBA_NXZ"));
    if (!topLevelWidgets || !children || !inherits || !buttonText || !stringSize ||
        !stringUtf16 || !stringDtor || !buttonClick || !actionText || !labelText ||
        !widgetIsVisible || !actionIsVisible) {
        AppendLog(g_uiLogPath, "failed to resolve one or more Qt object-tree exports");
        return false;
    }

    std::uintptr_t topLevelListData = 0;
    topLevelWidgets(&topLevelListData);
    std::vector<void*> pending;
    std::vector<void*> roots;
    if (!ReadQtPointerList(&topLevelListData, roots)) {
        AppendLog(g_uiLogPath, "failed to parse QApplication::topLevelWidgets result");
        return false;
    }
    pending = roots;
    std::unordered_set<void*> visited;
    std::size_t buttonCount = 0;
    std::size_t actionCount = 0;
    bool activationAttempted = false;
    while (!pending.empty() && visited.size() < 200'000) {
        void* object = pending.back();
        pending.pop_back();
        if (object == nullptr || !visited.insert(object).second) continue;
        if (wantedText != nullptr && !activationAttempted &&
            inherits(object, "CQToolNavMeshPolyclipUI") && widgetIsVisible(object)) {
            activationAttempted = true;
            std::uintptr_t tool = 0;
            std::uintptr_t document = 0;
            std::uintptr_t documentOwner = 0;
            std::uintptr_t documentState = 0;
            std::uintptr_t targetMesh = 0;
            const auto& layout = g_runtimeLayout.hammer;
            if (SafeReadPointer(reinterpret_cast<std::uintptr_t>(object) + layout.uiToolOffset,
                                tool) &&
                tool != 0 && SafeReadPointer(tool + layout.toolDocumentOffset, document) &&
                document != 0 &&
                SafeReadPointer(document + layout.documentOwnerOffset, documentOwner) &&
                documentOwner != 0) {
                documentState = documentOwner + layout.documentStateOffset;
                SafeReadPointer(documentState + layout.documentTargetMeshOffset, targetMesh);
                AppendLog(g_uiLogPath, PointerText("nav_tool_object", tool));
                AppendLog(g_uiLogPath, PointerText("nav_polyclip_source", targetMesh));
                auto* navEditingFlag = reinterpret_cast<bool*>(
                    documentState + layout.documentNavEditingFlagOffset);
                MEMORY_BASIC_INFORMATION flagRegion{};
                if (IsReadableAddress(reinterpret_cast<std::uintptr_t>(navEditingFlag), sizeof(bool)) &&
                    VirtualQuery(navEditingFlag, &flagRegion, sizeof(flagRegion)) != 0 &&
                    IsWritableRegion(flagRegion.Protect)) {
                    g_navEditingFlag = navEditingFlag;
                    g_savedNavEditingFlag = *navEditingFlag;
                    *navEditingFlag = true;
                    g_navEditingFlagOverridden = true;
                    AppendLog(g_uiLogPath, std::string("temporarily set document nav-editing flag from ") +
                        (g_savedNavEditingFlag ? "1 to 1" : "0 to 1"));
                } else {
                    AppendLog(g_uiLogPath, "document nav-editing flag is not writable");
                }
            } else {
                AppendLog(g_uiLogPath,
                    "CQToolNavMeshPolyclipUI found, but its current-document chain is invalid");
            }
        }
        if ((g_probeActionsOnly || g_probeStatusOnly) && inherits(object, "QLabel") &&
            widgetIsVisible(object)) {
            std::uintptr_t labelData = 0;
            labelText(object, &labelData);
            const int labelLength = stringSize(&labelData);
            const unsigned short* labelCharacters = stringUtf16(&labelData);
            std::wstring labelValue;
            if (labelCharacters != nullptr && labelLength > 0 && labelLength < 4096) {
                labelValue.assign(reinterpret_cast<const wchar_t*>(labelCharacters),
                                  static_cast<std::size_t>(labelLength));
            }
            stringDtor(&labelData);
            if (!labelValue.empty()) {
                std::string labelNarrow;
                labelNarrow.reserve(labelValue.size());
                for (const wchar_t character : labelValue) {
                    labelNarrow.push_back(character >= 0 && character <= 0x7F
                        ? static_cast<char>(character) : '?');
                }
                AppendLog(g_uiLogPath, "Qt visible label: " + labelNarrow);
            }
        }
        if (inherits(object, "QAction")) {
            ++actionCount;
            std::uintptr_t stringData = 0;
            actionText(object, &stringData);
            const int length = stringSize(&stringData);
            const unsigned short* text = stringUtf16(&stringData);
            std::wstring value;
            if (text != nullptr && length > 0 && length < 4096) {
                value.assign(reinterpret_cast<const wchar_t*>(text), static_cast<std::size_t>(length));
            }
            stringDtor(&stringData);
            if (!value.empty()) {
                std::string narrow;
                narrow.reserve(value.size());
                for (const wchar_t character : value) {
                    narrow.push_back(character >= 0 && character <= 0x7F
                        ? static_cast<char>(character) : '?');
                }
                if (g_probeActionsOnly) {
                    AppendLog(g_uiLogPath, std::string(actionIsVisible(object)
                        ? "Qt visible action: " : "Qt hidden action: ") + narrow);
                }
            }
        }
        if (inherits(object, "QAbstractButton")) {
            ++buttonCount;
            std::uintptr_t stringData = 0;
            buttonText(object, &stringData);
            const int length = stringSize(&stringData);
            const unsigned short* text = stringUtf16(&stringData);
            std::wstring value;
            if (text != nullptr && length > 0 && length < 4096) {
                value.assign(reinterpret_cast<const wchar_t*>(text), static_cast<std::size_t>(length));
            }
            stringDtor(&stringData);
            if (!value.empty()) {
                std::string narrow;
                narrow.reserve(value.size());
                for (const wchar_t character : value) {
                    narrow.push_back(character >= 0 && character <= 0x7F
                        ? static_cast<char>(character) : '?');
                }
                if (g_probeActionsOnly) {
                    AppendLog(g_uiLogPath, std::string(widgetIsVisible(object)
                        ? "Qt visible button: " : "Qt hidden button: ") + narrow);
                }
            }
            std::wstring wanted;
            if (wantedText != nullptr) {
                for (const unsigned char character : std::string(wantedText)) {
                    wanted.push_back(static_cast<wchar_t>(character));
                }
            }
            if (wantedText != nullptr && value == wanted && widgetIsVisible(object)) {
                AppendLog(g_uiLogPath, "invoking visible Qt button: " + std::string(wantedText));
                buttonClick(object);
                return true;
            }
        }
        const void* childList = children(object);
        std::vector<void*> childValues;
        if (ReadQtPointerList(childList, childValues)) {
            pending.insert(pending.end(), childValues.begin(), childValues.end());
        }
    }
    if (wantedText == nullptr) {
        AppendLog(g_uiLogPath, "Qt control probe traversed objects=" +
                               std::to_string(visited.size()) + " buttons=" +
                               std::to_string(buttonCount) + " actions=" +
                               std::to_string(actionCount));
        return true;
    }
    AppendLog(g_uiLogPath, "visible Nav Preview button not found; traversed objects=" +
                           std::to_string(visited.size()) + " buttons=" +
                           std::to_string(buttonCount));
    return false;
}

bool ResolveConVarByte(std::uintptr_t navSystemBase, std::uintptr_t registrarRva,
                       std::uint32_t valueOffset, bool*& storage) {
    std::uintptr_t pointer = 0;
    const auto livePointerAddress = navSystemBase + registrarRva;
    if (!SafeReadPointer(livePointerAddress, pointer) || pointer == 0) {
        return false;
    }
    const std::array<std::uintptr_t, 2> candidates{pointer + valueOffset, pointer};
    for (const auto candidate : candidates) {
        MEMORY_BASIC_INFORMATION region{};
        if (!IsReadableAddress(candidate, sizeof(bool)) ||
            VirtualQuery(reinterpret_cast<const void*>(candidate), &region, sizeof(region)) == 0 ||
            !IsWritableRegion(region.Protect)) continue;
        unsigned char value = 0xFF;
        __try {
            value = *reinterpret_cast<const unsigned char*>(candidate);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        if (value <= 1) {
            storage = reinterpret_cast<bool*>(candidate);
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK GenerateWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    WNDPROC original = g_originalWindowProc;
    const bool secondStageTimer = message == WM_TIMER && wParam == kSecondStageTimer;
    if (message != kGenerateMessage && !secondStageTimer) {
        return original ? CallWindowProcW(original, window, message, wParam, lParam)
                        : DefWindowProcW(window, message, wParam, lParam);
    }
    if (secondStageTimer) {
        KillTimer(window, kSecondStageTimer);
    }

    g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::GenerationFaulted);
    if (!g_probeActionsOnly && !g_probeStatusOnly && !g_openNavigationOnly && g_uiStage == 0) {
        bool navigationClicked = false;
        __try {
            navigationClicked = ClickQtButtonByText("Navigation");
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            navigationClicked = false;
        }
        if (navigationClicked) {
            g_uiStage = 1;
            AppendLogLiteral(g_uiLogPath,
                "Navigation clicked; scheduling second-stage Nav Preview timer");
            if (SetTimer(window, kSecondStageTimer, 1000, nullptr) != 0) {
                return 0;
            }
            AppendLogLiteral(g_uiLogPath, "failed to schedule second-stage UI timer");
        }
        g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::UiDispatchFailed);
    } else {
        __try {
            const char* wantedText = (g_probeActionsOnly || g_probeStatusOnly) ? nullptr
                : (g_openNavigationOnly ? "Navigation" : "Nav Preview");
            if (ClickQtButtonByText(wantedText)) {
                g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::Success);
            } else {
                g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::UiDispatchFailed);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_uiResult = static_cast<DWORD>(hammer_nav::GenerateResult::GenerationFaulted);
        }
    }
    if (original != nullptr) {
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
    }
    g_originalWindowProc = nullptr;
    g_dispatchWindow = nullptr;
    if (g_navEditingFlagOverridden && g_navEditingFlag != nullptr) {
        *g_navEditingFlag = g_savedNavEditingFlag;
        AppendLogLiteral(g_uiLogPath, "restored document nav-editing flag");
    }
    g_navEditingFlag = nullptr;
    g_navEditingFlagOverridden = false;
    if (g_generateDone != nullptr) SetEvent(g_generateDone);
    return 0;
}

std::string PointerText(const char* label, std::uintptr_t value) {
    std::ostringstream stream;
    stream << label << "=0x" << std::hex << value;
    return stream.str();
}

} // namespace

extern "C" __declspec(dllexport) DWORD WINAPI HammerNavGenerateStart(void* parameter) {
    using namespace hammer_nav;
    if (parameter == nullptr || g_generateActive.exchange(true)) {
        return static_cast<DWORD>(parameter == nullptr ? GenerateResult::InvalidRequest
                                                       : GenerateResult::Busy);
    }
    struct ActiveGuard {
        ~ActiveGuard() { g_generateActive = false; }
    } activeGuard;

    GenerateRequest request{};
    if (!CopyGenerateRequest(parameter, request) || request.size != sizeof(GenerateRequest) ||
        request.version != kProtocolVersion || request.logPath[0] == L'\0' ||
        request.action > 3 || (request.options & ~kGenerateKeepAllIslands) != 0 ||
        request.layout.size != sizeof(RuntimeLayout) ||
        request.layout.version != kRuntimeLayoutVersion) {
        return static_cast<DWORD>(GenerateResult::InvalidRequest);
    }
    g_runtimeLayout = request.layout;

    HMODULE hammer = GetModuleHandleW(L"hammer.dll");
    if (hammer == nullptr) {
        AppendLog(request.logPath, "hammer.dll is not loaded");
        return static_cast<DWORD>(GenerateResult::HammerModuleMissing);
    }
    HMODULE navSystem = GetModuleHandleW(L"navsystem.dll");
    if (navSystem == nullptr) {
        AppendLog(request.logPath, "navsystem.dll is not loaded");
        return static_cast<DWORD>(GenerateResult::NavSystemModuleMissing);
    }

    const auto hammerBase = reinterpret_cast<std::uintptr_t>(hammer);
    const auto navSystemBase = reinterpret_cast<std::uintptr_t>(navSystem);
    bool* islandRemoval = nullptr;
    bool* islandRemovalAllHulls = nullptr;
    const bool probeActionsOnly = request.action == 1;
    const bool openNavigationOnly = request.action == 2;
    const bool probeStatusOnly = request.action == 3;
    const bool uiOnly = probeActionsOnly || probeStatusOnly || openNavigationOnly;
    const bool keepAllIslands = (request.options & kGenerateKeepAllIslands) != 0;
    const bool conVarsResolved = !uiOnly && keepAllIslands &&
        ResolveConVarByte(navSystemBase, request.layout.hammer.islandRemovalRegistrarRva,
                          request.layout.hammer.conVarValueOffset, islandRemoval) &&
        ResolveConVarByte(navSystemBase,
                          request.layout.hammer.islandRemovalAllHullsRegistrarRva,
                          request.layout.hammer.conVarValueOffset, islandRemovalAllHulls);
    AppendLog(request.logPath, PointerText("navsystem_base", navSystemBase));
    AppendLog(request.logPath, PointerText("island_removal_storage",
        reinterpret_cast<std::uintptr_t>(islandRemoval)));
    AppendLog(request.logPath, PointerText("island_removal_all_hulls_storage",
        reinterpret_cast<std::uintptr_t>(islandRemovalAllHulls)));
    if (keepAllIslands && !conVarsResolved && !uiOnly) {
        AppendLog(request.logPath,
            "keep-all-islands was requested but the island-removal ConVars could not be resolved");
        return static_cast<DWORD>(GenerateResult::ConVarStorageNotFound);
    }
    if (!keepAllIslands && !uiOnly) {
        AppendLog(request.logPath,
            "leaving island-removal ConVars unchanged; staged walkable seeds select reachable islands");
    }

    WindowCandidate candidate{};
    candidate.processId = GetCurrentProcessId();
    EnumWindows(FindWindowCallback, reinterpret_cast<LPARAM>(&candidate));
    if (candidate.window == nullptr) FindThreadWindow(candidate);
    if (candidate.window == nullptr) {
        AppendLog(request.logPath, "no top-level UI window was found for the target process");
        return static_cast<DWORD>(GenerateResult::UiWindowNotFound);
    }

    AppendLog(request.logPath, PointerText("dispatch_window", reinterpret_cast<std::uintptr_t>(candidate.window)));

    const bool savedIslandRemoval = conVarsResolved ? *islandRemoval : false;
    const bool savedIslandRemovalAllHulls = conVarsResolved ? *islandRemovalAllHulls : false;
    if (conVarsResolved) {
        *islandRemoval = false;
        *islandRemovalAllHulls = false;
        AppendLog(request.logPath,
            "keep-all-islands: temporarily set nav_gen_island_removal=0 and nav_gen_island_removal_all_hulls=0");
    }

    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (event == nullptr) {
        if (conVarsResolved) {
            *islandRemoval = savedIslandRemoval;
            *islandRemovalAllHulls = savedIslandRemovalAllHulls;
        }
        AppendLog(request.logPath, "CreateEventW failed");
        return static_cast<DWORD>(GenerateResult::UiDispatchFailed);
    }
    g_generateDone = event;
    wcsncpy_s(g_uiLogPath, request.logPath, _TRUNCATE);
    g_probeActionsOnly = probeActionsOnly;
    g_probeStatusOnly = probeStatusOnly;
    g_openNavigationOnly = openNavigationOnly;
    g_uiStage = 0;
    g_toolObject = 0;
    g_generateFunction = hammerBase + request.layout.hammer.generateNavPolyclipRva;
    g_uiResult = static_cast<DWORD>(GenerateResult::UiDispatchFailed);
    g_dispatchWindow = candidate.window;
    SetLastError(ERROR_SUCCESS);
    g_originalWindowProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        candidate.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GenerateWindowProc)));
    if (g_originalWindowProc == nullptr && GetLastError() != ERROR_SUCCESS) {
        CloseHandle(event);
        g_generateDone = nullptr;
        if (conVarsResolved) {
            *islandRemoval = savedIslandRemoval;
            *islandRemovalAllHulls = savedIslandRemovalAllHulls;
        }
        AppendLog(request.logPath, "failed to subclass Hammer UI window");
        return static_cast<DWORD>(GenerateResult::UiDispatchFailed);
    }
    if (!PostMessageW(candidate.window, kGenerateMessage, 0, 0)) {
        SetWindowLongPtrW(candidate.window, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_originalWindowProc));
        g_originalWindowProc = nullptr;
        CloseHandle(event);
        g_generateDone = nullptr;
        if (conVarsResolved) {
            *islandRemoval = savedIslandRemoval;
            *islandRemovalAllHulls = savedIslandRemovalAllHulls;
        }
        AppendLog(request.logPath, "failed to post generation message to Hammer UI thread");
        return static_cast<DWORD>(GenerateResult::UiDispatchFailed);
    }

    WaitForSingleObject(event, INFINITE);
    CloseHandle(event);
    g_generateDone = nullptr;
    g_uiLogPath[0] = L'\0';
    g_probeActionsOnly = false;
    g_probeStatusOnly = false;
    g_openNavigationOnly = false;
    g_uiStage = 0;
    if (conVarsResolved) {
        *islandRemoval = savedIslandRemoval;
        *islandRemovalAllHulls = savedIslandRemovalAllHulls;
        AppendLog(request.logPath, "restored island-removal ConVar values");
    }
    if (g_uiResult == static_cast<DWORD>(GenerateResult::Success)) {
        AppendLog(request.logPath, probeActionsOnly
            ? "Qt control probe returned on the Hammer UI thread"
            : (probeStatusOnly ? "Qt status probe returned on the Hammer UI thread"
            : (openNavigationOnly ? "Qt Navigation click returned on the Hammer UI thread"
                                  : "Qt Nav Preview click returned on the Hammer UI thread")));
    } else {
        AppendLog(request.logPath, "GenerateNavPolyclip raised a structured exception");
    }
    return g_uiResult;
}

extern "C" __declspec(dllexport) DWORD WINAPI HammerNavExportStart(void* parameter) {
    using namespace hammer_nav;
    if (parameter == nullptr) {
        return static_cast<DWORD>(ExportResult::InvalidRequest);
    }

    ExportRequest request{};
    if (!CopyRequest(parameter, request)) {
        return static_cast<DWORD>(ExportResult::InvalidRequest);
    }
    if (request.size != sizeof(ExportRequest) || request.version != kProtocolVersion ||
        request.outputPath[0] == L'\0' || request.expectedAreaCount == 0 ||
        request.layout.size != sizeof(RuntimeLayout) ||
        request.layout.version != kRuntimeLayoutVersion ||
        ((request.options & kExportJson) != 0 && request.jsonOutputPath[0] == L'\0')) {
        return static_cast<DWORD>(ExportResult::InvalidRequest);
    }

    try {
        ExtractOptions options{};
        options.expectedAreaCount = request.expectedAreaCount;
        options.layout = request.layout.preview;
        std::string scanDiagnostic;
        const std::uintptr_t header = FindPreviewHeader(options, scanDiagnostic);
        AppendLog(request.logPath, scanDiagnostic);
        if (header == 0) {
            return static_cast<DWORD>(ExportResult::PreviewNotFound);
        }

        std::string error;
        if (!WriteOfficialNav(header, request.layout.officialNav,
                              std::filesystem::path(request.outputPath), error)) {
            AppendLog(request.logPath, error);
            return static_cast<DWORD>(ExportResult::OfficialWriteFailed);
        }
        AppendLog(request.logPath, "official NAV export completed");

        if ((request.options & kExportJson) == 0) {
            return static_cast<DWORD>(ExportResult::Success);
        }

        NavPreview preview;
        if (!ExtractPreview(header, options, preview, error)) {
            AppendLog(request.logPath, error);
            return static_cast<DWORD>(ExportResult::ExtractionFailed);
        }
        if (!WritePreviewJson(std::filesystem::path(request.jsonOutputPath), preview, error)) {
            AppendLog(request.logPath, error);
            return static_cast<DWORD>(ExportResult::JsonWriteFailed);
        }
        AppendLog(request.logPath, "optional JSON export completed with " +
                                   std::to_string(preview.areas.size()) + " areas");
        return static_cast<DWORD>(ExportResult::Success);
    } catch (const std::exception& exception) {
        AppendLog(request.logPath, std::string("exception: ") + exception.what());
        return static_cast<DWORD>(ExportResult::InternalError);
    } catch (...) {
        AppendLog(request.logPath, "unknown exporter exception");
        return static_cast<DWORD>(ExportResult::InternalError);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
