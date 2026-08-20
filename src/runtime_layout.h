#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace hammer_nav {

inline constexpr std::uint32_t kRuntimeLayoutVersion = 3;
inline constexpr std::size_t kMaxSignatureBytes = 64;

enum class SignatureAddressMode : std::uint32_t {
    Match = 0,
    RipRelative32 = 1,
};

struct ModuleSignature {
    std::uint32_t length{};
    SignatureAddressMode addressMode{SignatureAddressMode::Match};
    std::uint32_t displacementOffset{};
    std::uint32_t instructionEndOffset{};
    std::int32_t resultOffset{};
    std::array<std::uint8_t, kMaxSignatureBytes> bytes{};
    std::array<std::uint8_t, kMaxSignatureBytes> masks{};
};

struct HammerLayout {
    ModuleSignature islandRemovalSignature{};
    ModuleSignature islandRemovalAllHullsSignature{};
    std::uint32_t toolDocumentOffset{};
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
    ModuleSignature saveNavMeshToBufferSignature{};
};

struct RuntimeLayout {
    std::uint32_t size = sizeof(RuntimeLayout);
    std::uint32_t version = kRuntimeLayoutVersion;
    HammerLayout hammer{};
    PreviewLayout preview{};
    OfficialNavLayout officialNav{};
};

static_assert(std::is_trivially_copyable_v<ModuleSignature>);
static_assert(std::is_trivially_copyable_v<RuntimeLayout>);

} // namespace hammer_nav
