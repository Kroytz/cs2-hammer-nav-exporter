#include "runtime_config.h"

#include <Windows.h>

#include <array>
#include <cerrno>
#include <cstdlib>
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

bool ValidateLayout(const RuntimeLayout& layout, std::string& error) {
    if (layout.hammer.toolVtableRvas[0] == 0 || layout.hammer.toolUiVtableRvas[0] == 0 ||
        layout.hammer.generateNavPolyclipRva == 0 ||
        layout.hammer.islandRemovalRegistrarRva == 0 ||
        layout.hammer.islandRemovalAllHullsRegistrarRva == 0) {
        error = "one or more required module RVAs are zero";
        return false;
    }
    if (layout.preview.headerAreaCountOffset == 0 ||
        layout.preview.headerAreaArrayOffset == 0 ||
        layout.preview.areaConnectionsOffset == 0 ||
        layout.preview.polygonRecordStride == 0 ||
        layout.preview.connectionRecordStride == 0) {
        error = "one or more required preview-layout offsets are zero";
        return false;
    }
    if (layout.officialNav.saveNavMeshToBufferRva == 0) {
        error = "official NAV writer RVA is zero";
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

    std::uint64_t hammerImageBase = 0;
    std::uint64_t navSystemImageBase = 0;
    std::uint64_t resourceCompilerImageBase = 0;
    if (!ReadUnsigned(path, L"Build", L"hammer_ida_image_base", hammerImageBase, error) ||
        !ReadUnsigned(path, L"Build", L"navsystem_ida_image_base", navSystemImageBase, error) ||
        !ReadUnsigned(path, L"Build", L"resourcecompiler_ida_image_base",
                      resourceCompilerImageBase, error)) {
        return false;
    }
    auto readRva = [&](const wchar_t* section, const wchar_t* key,
                       std::uint64_t imageBase, std::uint64_t& output) {
        std::uint64_t va = 0;
        if (!ReadUnsigned(path, section, key, va, error)) return false;
        if (va < imageBase) {
            error = "configured VA is below its IDA image base";
            return false;
        }
        output = va - imageBase;
        return true;
    };

    const std::array<const wchar_t*, 5> toolVtableVaKeys{
        L"tool_vtable_va", L"tool_vtable0_va", L"tool_vtable1_va",
        L"tool_vtable2_va", L"tool_vtable3_va"};
    const std::array<const wchar_t*, 5> toolVtableOffsetKeys{
        L"tool_vptr_offset", L"tool_vptr0_offset", L"tool_vptr1_offset",
        L"tool_vptr2_offset", L"tool_vptr3_offset"};
    const std::array<const wchar_t*, 2> toolUiVtableVaKeys{
        L"ui_vtable_va", L"ui_vtable0_va"};

#define READ_VALUE(section, key, destination) \
    if (!ReadUnsigned(path, section, key, destination, error)) { \
        error += " ["; error += #section; error += "] "; error += #key; return false; \
    }

    for (std::size_t index = 0; index < toolVtableVaKeys.size(); ++index) {
        if (!readRva(L"Hammer", toolVtableVaKeys[index], hammerImageBase,
                     layout.hammer.toolVtableRvas[index])) return false;
        if (!ReadUnsigned(path, L"Hammer", toolVtableOffsetKeys[index],
                          layout.hammer.toolVtableOffsets[index], error)) return false;
    }
    for (std::size_t index = 0; index < toolUiVtableVaKeys.size(); ++index) {
        if (!readRva(L"Hammer", toolUiVtableVaKeys[index], hammerImageBase,
                     layout.hammer.toolUiVtableRvas[index])) return false;
    }

    if (!readRva(L"Hammer", L"generate_nav_polyclip_va", hammerImageBase,
                 layout.hammer.generateNavPolyclipRva) ||
        !readRva(L"NavSystem", L"island_removal_registrar_va", navSystemImageBase,
                 layout.hammer.islandRemovalRegistrarRva) ||
        !readRva(L"NavSystem", L"island_removal_all_hulls_registrar_va",
                 navSystemImageBase, layout.hammer.islandRemovalAllHullsRegistrarRva)) {
        return false;
    }
    READ_VALUE(L"Hammer", L"tool_document_offset", layout.hammer.toolDocumentOffset)
    READ_VALUE(L"Hammer", L"tool_ui_offset", layout.hammer.toolUiOffset)
    READ_VALUE(L"Hammer", L"tool_minimum_readable_size", layout.hammer.toolMinimumReadableSize)
    READ_VALUE(L"Hammer", L"document_minimum_readable_size", layout.hammer.documentMinimumReadableSize)
    READ_VALUE(L"Hammer", L"ui_second_vtable_offset", layout.hammer.uiSecondVtableOffset)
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

    if (!readRva(L"ResourceCompiler", L"save_nav_mesh_to_buffer_va",
                 resourceCompilerImageBase, layout.officialNav.saveNavMeshToBufferRva)) {
        return false;
    }

#undef READ_VALUE

    layout.size = sizeof(RuntimeLayout);
    layout.version = kRuntimeLayoutVersion;
    return ValidateLayout(layout, error);
}

} // namespace hammer_nav
