#include "nav_extract.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

hammer_nav::PreviewLayout SyntheticLayout() {
    hammer_nav::PreviewLayout layout{};
    layout.headerAreaCountOffset = 8;
    layout.headerAreaArrayOffset = 16;
    layout.areaPolygonIndexOffset = 8;
    layout.areaCenterOffset = 24;
    layout.areaFlagsOffset = 64;
    layout.areaMeshOffset = 80;
    layout.areaStoredIndexOffset = 100;
    layout.areaConnectionsOffset = 144;
    layout.areaConnectionSlotStride = 8;
    layout.meshVertexArrayOffset = 40;
    layout.meshPolygonRecordsOffset = 112;
    layout.polygonRecordStride = 20;
    layout.polygonVertexCountOffset = 16;
    layout.polygonVertexIndexStride = 4;
    layout.connectionCountOffset = 0;
    layout.connectionRecordsOffset = 8;
    layout.connectionRecordStride = 16;
    layout.connectionTargetAreaOffset = 0;
    layout.connectionTargetEdgeOffset = 8;
    return layout;
}

template <typename T, std::size_t Size>
void Put(std::array<std::byte, Size>& buffer, std::size_t offset, const T& value) {
    std::memcpy(buffer.data() + offset, &value, sizeof(value));
}

struct alignas(8) SyntheticArea {
    std::array<std::byte, 256> bytes{};
    std::array<std::byte, 128> mesh{};
    std::array<std::byte, 20> polygon{};
    std::array<hammer_nav::Vec3, 4> vertices{};
    std::array<std::byte, 32> connection{};
};

void InitializeArea(SyntheticArea& area, std::uint32_t id,
                    const std::array<hammer_nav::Vec3, 4>& vertices) {
    area.vertices = vertices;
    const std::int32_t polygonIndex = 0;
    const std::uint64_t flags = 0;
    hammer_nav::Vec3 center{};
    for (const auto& vertex : vertices) {
        center.x += vertex.x * 0.25F;
        center.y += vertex.y * 0.25F;
        center.z += vertex.z * 0.25F;
    }
    const std::uintptr_t meshPointer = reinterpret_cast<std::uintptr_t>(area.mesh.data());
    Put(area.bytes, 8, polygonIndex);
    Put(area.bytes, 24, center);
    Put(area.bytes, 64, flags);
    Put(area.bytes, 80, meshPointer);
    Put(area.bytes, 100, id);

    const std::uintptr_t vertexPointer = reinterpret_cast<std::uintptr_t>(area.vertices.data());
    const std::uintptr_t polygonPointer = reinterpret_cast<std::uintptr_t>(area.polygon.data());
    Put(area.mesh, 40, vertexPointer);
    Put(area.mesh, 112, polygonPointer);
    for (std::int32_t index = 0; index < 4; ++index) Put(area.polygon, index * 4, index);
    const std::uint8_t vertexCount = 4;
    Put(area.polygon, 16, vertexCount);
}

} // namespace

int main() {
    using namespace hammer_nav;
    SyntheticArea first{};
    SyntheticArea second{};
    InitializeArea(first, 0, {{{0, 0, 0}, {64, 0, 0}, {64, 64, 0}, {0, 64, 0}}});
    InitializeArea(second, 1, {{{64, 0, 0}, {128, 0, 0}, {128, 64, 0}, {64, 64, 0}}});

    const std::uint32_t connectionCount = 1;
    const std::uintptr_t secondPointer = reinterpret_cast<std::uintptr_t>(second.bytes.data());
    const std::uint8_t targetEdge = 3;
    Put(first.connection, 0, connectionCount);
    Put(first.connection, 8, secondPointer);
    Put(first.connection, 16, targetEdge);
    const std::uintptr_t firstConnection = reinterpret_cast<std::uintptr_t>(first.connection.data());
    Put(first.bytes, 144 + 8, firstConnection);

    std::array<std::uintptr_t, 2> areaPointers{
        reinterpret_cast<std::uintptr_t>(first.bytes.data()),
        reinterpret_cast<std::uintptr_t>(second.bytes.data())
    };
    alignas(8) std::array<std::byte, 24> header{};
    const std::uint32_t areaCount = 2;
    const std::uintptr_t areaArray = reinterpret_cast<std::uintptr_t>(areaPointers.data());
    Put(header, 8, areaCount);
    Put(header, 16, areaArray);
    ExtractOptions options{};
    options.expectedAreaCount = 2;
    options.layout = SyntheticLayout();
    NavPreview directPreview;
    std::string error;
    if (!ExtractPreview(reinterpret_cast<std::uintptr_t>(header.data()), options,
                        directPreview, error)) {
        std::cerr << "Direct ExtractPreview failed: " << error << '\n';
        return 1;
    }
    std::string scanDiagnostic;
    const std::uintptr_t scannedHeader = FindPreviewHeader(options, scanDiagnostic);
    if (scannedHeader == 0) {
        std::cerr << "FindPreviewHeader failed: " << scanDiagnostic << '\n';
        return 2;
    }
    NavPreview preview;
    if (!ExtractPreview(scannedHeader, options, preview, error)) {
        std::cerr << "ExtractPreview failed: " << error << '\n';
        return 3;
    }
    if (preview.areas.size() != 2 || preview.areas[0].vertices.size() != 4 ||
        preview.areas[0].connections.size() != 1 || preview.areas[0].connections[0].toArea != 1) {
        std::cerr << "Unexpected extracted topology\n";
        return 4;
    }

    const auto output = std::filesystem::temp_directory_path() / "hammer_nav_export_synthetic.json";
    if (!WritePreviewJson(output, preview, error)) {
        std::cerr << "WritePreviewJson failed: " << error << '\n';
        return 5;
    }
    std::ifstream stream(output, std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    std::error_code removeError;
    std::filesystem::remove(output, removeError);
    if (json.find("\"area_count\": 2") == std::string::npos ||
        json.find("\"to\":1") == std::string::npos) {
        std::cerr << "Output JSON did not contain expected fields\n";
        return 6;
    }
    std::cout << "Synthetic nav export test passed\n";
    return 0;
}
