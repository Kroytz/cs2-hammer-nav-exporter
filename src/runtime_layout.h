#pragma once

#include <array>
#include <cstdint>

namespace hammer_nav {

inline constexpr std::uint32_t kRuntimeLayoutVersion = 2;

struct HammerLayout {
    std::array<std::uint64_t, 5> toolVtableRvas{};
    std::array<std::uint32_t, 5> toolVtableOffsets{};
    std::array<std::uint64_t, 2> toolUiVtableRvas{};
    std::uint64_t generateNavPolyclipRva{};
    std::uint64_t islandRemovalRegistrarRva{};
    std::uint64_t islandRemovalAllHullsRegistrarRva{};
    std::uint32_t toolDocumentOffset{};
    std::uint32_t toolUiOffset{};
    std::uint32_t toolMinimumReadableSize{};
    std::uint32_t documentMinimumReadableSize{};
    std::uint32_t uiSecondVtableOffset{};
    std::uint32_t uiToolOffset{};
    std::uint32_t documentOwnerOffset{};
    std::uint32_t documentStateOffset{};
    std::uint32_t documentTargetMeshOffset{};
    std::uint32_t documentNavEditingFlagOffset{};
    std::uint32_t conVarValueOffset{};
    std::uint32_t qtListBeginOffset{};
    std::uint32_t qtListEndOffset{};
    std::uint32_t qtListDataOffset{};
};

struct PreviewLayout {
    std::uint32_t headerAreaCountOffset{};
    std::uint32_t headerAreaArrayOffset{};
    std::uint32_t areaPolygonIndexOffset{};
    std::uint32_t areaCenterOffset{};
    std::uint32_t areaFlagsOffset{};
    std::uint32_t areaMeshOffset{};
    std::uint32_t areaStoredIndexOffset{};
    std::uint32_t areaConnectionsOffset{};
    std::uint32_t areaConnectionSlotStride{};
    std::uint32_t meshVertexArrayOffset{};
    std::uint32_t meshPolygonRecordsOffset{};
    std::uint32_t polygonRecordStride{};
    std::uint32_t polygonVertexCountOffset{};
    std::uint32_t polygonVertexIndexStride{};
    std::uint32_t connectionCountOffset{};
    std::uint32_t connectionRecordsOffset{};
    std::uint32_t connectionRecordStride{};
    std::uint32_t connectionTargetAreaOffset{};
    std::uint32_t connectionTargetEdgeOffset{};
};

struct OfficialNavLayout {
    std::uint64_t saveNavMeshToBufferRva{};
};

struct RuntimeLayout {
    std::uint32_t size = sizeof(RuntimeLayout);
    std::uint32_t version = kRuntimeLayoutVersion;
    HammerLayout hammer{};
    PreviewLayout preview{};
    OfficialNavLayout officialNav{};
};

} // namespace hammer_nav
