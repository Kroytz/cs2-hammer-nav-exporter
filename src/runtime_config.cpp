#include "runtime_config.h"

#include <Windows.h>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cwctype>
#include <limits>
#include <sstream>

namespace hammer_nav {
namespace {

template <typename T>
bool ReadUnsigned(const std::filesystem::path& path, const wchar_t* section,
                  const wchar_t* key, T& output, std::string& error) {
    std::array<wchar_t, 128> text{};
    const DWORD length = GetPrivateProfileStringW(section, key, L"", text.data(),
                                                   static_cast<DWORD>(text.size()),
                                                   path.c_str());
    if (length == 0) {
        std::ostringstream stream;
        stream << "missing INI value";
        error = stream.str();
        return false;
    }
    wchar_t* end = nullptr;
    errno = 0;
    const unsigned long long value = std::wcstoull(text.data(), &end, 0);
    if (errno != 0 || end == text.data() || *end != L'\0' ||
        value > static_cast<unsigned long long>((std::numeric_limits<T>::max)())) {
        error = "invalid unsigned INI value";
        return false;
    }
    output = static_cast<T>(value);
    return true;
}

bool ReadSigned(const std::filesystem::path& path, const wchar_t* section,
                const wchar_t* key, std::int32_t& output, std::string& error) {
    std::array<wchar_t, 128> text{};
    const DWORD length = GetPrivateProfileStringW(section, key, L"", text.data(),
                                                   static_cast<DWORD>(text.size()),
                                                   path.c_str());
    if (length == 0) {
        error = "missing signed INI value";
        return false;
    }
    wchar_t* end = nullptr;
    errno = 0;
    const long long value = std::wcstoll(text.data(), &end, 0);
    if (errno != 0 || end == text.data() || *end != L'\0' ||
        value < (std::numeric_limits<std::int32_t>::min)() ||
        value > (std::numeric_limits<std::int32_t>::max)()) {
        error = "invalid signed INI value";
        return false;
    }
    output = static_cast<std::int32_t>(value);
    return true;
}

bool ReadText(const std::filesystem::path& path, const wchar_t* section,
              const std::wstring& key, std::wstring& output, std::string& error) {
    std::array<wchar_t, 4096> text{};
    const DWORD length = GetPrivateProfileStringW(section, key.c_str(), L"", text.data(),
                                                   static_cast<DWORD>(text.size()),
                                                   path.c_str());
    if (length == 0 || length >= text.size() - 1) {
        error = "missing or oversized text INI value";
        return false;
    }
    output.assign(text.data(), length);
    return true;
}

bool ReadSignature(const std::filesystem::path& path, const wchar_t* section,
                   const wchar_t* prefix, ModuleSignature& signature,
                   std::string& error) {
    signature = {};
    const std::wstring keyPrefix(prefix);
    std::wstring pattern;
    if (!ReadText(path, section, keyPrefix + L"_pattern", pattern, error)) {
        error += " [signature pattern]";
        return false;
    }

    std::wistringstream stream(pattern);
    std::wstring token;
    while (stream >> token) {
        if (signature.length >= kMaxSignatureBytes) {
            error = "signature pattern exceeds kMaxSignatureBytes";
            return false;
        }
        const std::size_t index = signature.length++;
        if (token == L"?" || token == L"??") {
            signature.masks[index] = 0;
            continue;
        }
        if (token.size() != 2 || !std::iswxdigit(token[0]) || !std::iswxdigit(token[1])) {
            error = "signature pattern contains an invalid byte token";
            return false;
        }
        wchar_t* end = nullptr;
        const unsigned long value = std::wcstoul(token.c_str(), &end, 16);
        if (end == token.c_str() || *end != L'\0' || value > 0xFF) {
            error = "signature pattern byte is invalid";
            return false;
        }
        signature.bytes[index] = static_cast<std::uint8_t>(value);
        signature.masks[index] = 0xFF;
    }
    if (signature.length == 0) {
        error = "signature pattern is empty";
        return false;
    }
    std::size_t fixedBytes = 0;
    for (std::size_t index = 0; index < signature.length; ++index) {
        if (signature.masks[index] != 0) ++fixedBytes;
    }
    if (fixedBytes < 4) {
        error = "signature pattern must contain at least four fixed bytes";
        return false;
    }

    std::wstring mode;
    if (!ReadText(path, section, keyPrefix + L"_address_mode", mode, error)) return false;
    if (_wcsicmp(mode.c_str(), L"match") == 0) {
        signature.addressMode = SignatureAddressMode::Match;
    } else if (_wcsicmp(mode.c_str(), L"rip_relative32") == 0) {
        signature.addressMode = SignatureAddressMode::RipRelative32;
    } else {
        error = "signature address mode must be match or rip_relative32";
        return false;
    }

    const std::wstring displacementKey = keyPrefix + L"_displacement_offset";
    const std::wstring instructionEndKey = keyPrefix + L"_instruction_end_offset";
    const std::wstring resultKey = keyPrefix + L"_result_offset";
    if (!ReadUnsigned(path, section, displacementKey.c_str(),
                      signature.displacementOffset, error) ||
        !ReadUnsigned(path, section, instructionEndKey.c_str(),
                      signature.instructionEndOffset, error) ||
        !ReadSigned(path, section, resultKey.c_str(), signature.resultOffset, error)) {
        error += " [signature address metadata]";
        return false;
    }
    if (signature.addressMode == SignatureAddressMode::RipRelative32 &&
        (signature.displacementOffset > signature.length ||
         sizeof(std::int32_t) > signature.length - signature.displacementOffset ||
         signature.instructionEndOffset > signature.length)) {
        error = "RIP-relative signature metadata exceeds the pattern length";
        return false;
    }
    return true;
}

bool ValidateLayout(const RuntimeLayout& layout, std::string& error) {
    if (layout.hammer.islandRemovalSignature.length == 0 ||
        layout.hammer.islandRemovalAllHullsSignature.length == 0) {
        error = "one or more required NavSystem signatures are empty";
        return false;
    }
    constexpr std::uint32_t kMaximumObjectOffset = 1024 * 1024;
    const std::array<std::uint32_t, 11> objectOffsets{
        layout.hammer.toolDocumentOffset,
        layout.hammer.uiToolOffset,
        layout.hammer.documentOwnerOffset,
        layout.hammer.documentStateOffset,
        layout.hammer.documentTargetMeshOffset,
        layout.hammer.documentNavEditingFlagOffset,
        layout.hammer.conVarValueOffset,
        layout.hammer.qtListBeginOffset,
        layout.hammer.qtListEndOffset,
        layout.hammer.qtListDataOffset,
        layout.preview.headerAreaArrayOffset,
    };
    for (const std::uint32_t offset : objectOffsets) {
        if (offset == 0 || offset > kMaximumObjectOffset) {
            error = "one or more object-layout offsets are outside the supported range";
            return false;
        }
    }
    if (layout.preview.headerAreaCountOffset == 0 ||
        layout.preview.headerAreaArrayOffset == 0 ||
        layout.preview.areaConnectionsOffset == 0 ||
        layout.preview.polygonRecordStride == 0 ||
        layout.preview.connectionRecordStride == 0) {
        error = "one or more required preview-layout offsets are zero";
        return false;
    }
    if (layout.officialNav.saveNavMeshToBufferSignature.length == 0) {
        error = "official NAV writer signature is empty";
        return false;
    }
    return true;
}

} // namespace

bool LoadRuntimeLayout(const std::filesystem::path& path, RuntimeLayout& layout,
                       std::string& error) {
    layout = {};
    if (!std::filesystem::is_regular_file(path)) {
        error = "runtime configuration file does not exist";
        return false;
    }

#define READ_VALUE(section, key, destination) \
    if (!ReadUnsigned(path, section, key, destination, error)) { \
        error += " ["; error += #section; error += "] "; error += #key; return false; \
    }

    if (!ReadSignature(path, L"NavSystemSignatures", L"island_removal",
                       layout.hammer.islandRemovalSignature, error) ||
        !ReadSignature(path, L"NavSystemSignatures", L"island_removal_all_hulls",
                       layout.hammer.islandRemovalAllHullsSignature, error)) {
        return false;
    }
    READ_VALUE(L"Hammer", L"tool_document_offset", layout.hammer.toolDocumentOffset)
    READ_VALUE(L"Hammer", L"ui_tool_offset", layout.hammer.uiToolOffset)
    READ_VALUE(L"Hammer", L"document_owner_offset", layout.hammer.documentOwnerOffset)
    READ_VALUE(L"Hammer", L"document_state_offset", layout.hammer.documentStateOffset)
    READ_VALUE(L"Hammer", L"document_target_mesh_offset", layout.hammer.documentTargetMeshOffset)
    READ_VALUE(L"Hammer", L"document_nav_editing_flag_offset", layout.hammer.documentNavEditingFlagOffset)
    READ_VALUE(L"NavSystem", L"convar_value_offset", layout.hammer.conVarValueOffset)
    READ_VALUE(L"Qt", L"list_begin_offset", layout.hammer.qtListBeginOffset)
    READ_VALUE(L"Qt", L"list_end_offset", layout.hammer.qtListEndOffset)
    READ_VALUE(L"Qt", L"list_data_offset", layout.hammer.qtListDataOffset)

    READ_VALUE(L"Preview", L"header_area_count_offset", layout.preview.headerAreaCountOffset)
    READ_VALUE(L"Preview", L"header_area_array_offset", layout.preview.headerAreaArrayOffset)
    READ_VALUE(L"Preview", L"area_polygon_index_offset", layout.preview.areaPolygonIndexOffset)
    READ_VALUE(L"Preview", L"area_center_offset", layout.preview.areaCenterOffset)
    READ_VALUE(L"Preview", L"area_flags_offset", layout.preview.areaFlagsOffset)
    READ_VALUE(L"Preview", L"area_mesh_offset", layout.preview.areaMeshOffset)
    READ_VALUE(L"Preview", L"area_stored_index_offset", layout.preview.areaStoredIndexOffset)
    READ_VALUE(L"Preview", L"area_connections_offset", layout.preview.areaConnectionsOffset)
    READ_VALUE(L"Preview", L"area_connection_slot_stride", layout.preview.areaConnectionSlotStride)
    READ_VALUE(L"Preview", L"mesh_vertex_array_offset", layout.preview.meshVertexArrayOffset)
    READ_VALUE(L"Preview", L"mesh_polygon_records_offset", layout.preview.meshPolygonRecordsOffset)
    READ_VALUE(L"Preview", L"polygon_record_stride", layout.preview.polygonRecordStride)
    READ_VALUE(L"Preview", L"polygon_vertex_count_offset", layout.preview.polygonVertexCountOffset)
    READ_VALUE(L"Preview", L"polygon_vertex_index_stride", layout.preview.polygonVertexIndexStride)
    READ_VALUE(L"Preview", L"connection_count_offset", layout.preview.connectionCountOffset)
    READ_VALUE(L"Preview", L"connection_records_offset", layout.preview.connectionRecordsOffset)
    READ_VALUE(L"Preview", L"connection_record_stride", layout.preview.connectionRecordStride)
    READ_VALUE(L"Preview", L"connection_target_area_offset", layout.preview.connectionTargetAreaOffset)
    READ_VALUE(L"Preview", L"connection_target_edge_offset", layout.preview.connectionTargetEdgeOffset)

    if (!ReadSignature(path, L"ResourceCompilerSignatures", L"save_nav_mesh_to_buffer",
                       layout.officialNav.saveNavMeshToBufferSignature, error)) {
        return false;
    }

#undef READ_VALUE

    layout.size = sizeof(RuntimeLayout);
    layout.version = kRuntimeLayoutVersion;
    return ValidateLayout(layout, error);
}

} // namespace hammer_nav
