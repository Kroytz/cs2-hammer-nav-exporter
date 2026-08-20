#pragma once

#include "runtime_layout.h"

#include <cstddef>
#include <cstdint>

namespace hammer_nav {

inline constexpr std::uint32_t kProtocolVersion = 5;
inline constexpr std::size_t kPathCapacity = 1024;
inline constexpr std::uint32_t kExportJson = 1U;
inline constexpr std::uint32_t kGenerateKeepAllIslands = 1U;

struct ExportRequest {
    std::uint32_t size = sizeof(ExportRequest);
    std::uint32_t version = kProtocolVersion;
    std::uint32_t expectedAreaCount = 0;
    std::uint32_t options = 0;
    RuntimeLayout layout{};
    wchar_t outputPath[kPathCapacity]{};
    wchar_t jsonOutputPath[kPathCapacity]{};
    wchar_t logPath[kPathCapacity]{};
};

struct GenerateRequest {
    std::uint32_t size = sizeof(GenerateRequest);
    std::uint32_t version = kProtocolVersion;
    std::uint32_t action = 0; // 1 = controls; 2 = Navigation; 3 = visible labels.
    std::uint32_t options = 0;
    RuntimeLayout layout{};
    wchar_t logPath[kPathCapacity]{};
};

enum class ExportResult : std::uint32_t {
    Success = 0,
    InvalidRequest = 1,
    PreviewNotFound = 2,
    OfficialWriteFailed = 3,
    ExtractionFailed = 4,
    JsonWriteFailed = 5,
    InternalError = 6,
};

enum class GenerateResult : std::uint32_t {
    Success = 0,
    InvalidRequest = 1,
    HammerModuleMissing = 2,
    NavSystemModuleMissing = 3,
    ToolObjectNotFound = 4,
    MapDocumentNotReady = 5,
    ConVarStorageNotFound = 6,
    UiWindowNotFound = 7,
    UiDispatchFailed = 8,
    GenerationFaulted = 9,
    Busy = 10,
    InternalError = 11,
};

} // namespace hammer_nav
