#include "nav_extract.h"
#include "runtime_config.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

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
                    const std::array<hammer_nav::Vec3, 4>& vertices,
                    const hammer_nav::Vec3& center, std::uint64_t flags) {
    area.vertices = vertices;
    const std::int32_t polygonIndex = 0;
    const hammer_nav::Vec3 normal{0, 0, 1};
    const std::uintptr_t meshPointer = reinterpret_cast<std::uintptr_t>(area.mesh.data());
    // This fixture encodes the independently recovered native layout, not the INI.
    // Keeping the adjacent normal distinct catches a plausible but wrong center offset.
    Put(area.bytes, 8, polygonIndex);
    Put(area.bytes, 12, center);
    Put(area.bytes, 24, normal);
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

int main(int argc, char** argv) {
    using namespace hammer_nav;
    if (argc != 2) {
        std::cerr << "Usage: HammerNavExportTests <config.ini>\n";
        return 1;
    }
    RuntimeLayout runtimeLayout{};
    std::string error;
    if (!LoadRuntimeLayout(std::filesystem::path(argv[1]), runtimeLayout, error)) {
        std::cerr << "Runtime configuration failed: " << error << '\n';
        return 1;
    }

    SyntheticArea first{};
    SyntheticArea second{};
    constexpr std::uint64_t firstFlags = 0x100000002ULL;
    constexpr std::uint64_t secondFlags = 0x400000003ULL;
    InitializeArea(first, 0, {{{0, 0, 0}, {64, 0, 0}, {64, 64, 0}, {0, 64, 0}}},
                   {32, 32, 0}, firstFlags);
    InitializeArea(second, 1, {{{64, 0, 0}, {128, 0, 0}, {128, 64, 0}, {64, 64, 0}}},
                   {96, 32, 0}, secondFlags);

    const std::uint32_t connectionCount = 1;
    const std::uintptr_t firstPointer = reinterpret_cast<std::uintptr_t>(first.bytes.data());
    const std::uintptr_t secondPointer = reinterpret_cast<std::uintptr_t>(second.bytes.data());
    const std::uint8_t sourceEdge = 1;
    const std::uint8_t targetEdge = 3;
    Put(first.connection, 0, connectionCount);
    Put(first.connection, 8, secondPointer);
    Put(first.connection, 16, targetEdge);
    const std::uintptr_t firstConnection = reinterpret_cast<std::uintptr_t>(first.connection.data());
    Put(first.bytes, 112 + 8, firstConnection);

    // A one-way link has an incoming backreference, not a reverse outgoing edge.
    Put(second.connection, 0, connectionCount);
    Put(second.connection, 8, firstPointer);
    Put(second.connection, 16, sourceEdge);
    const std::uintptr_t incomingConnection = reinterpret_cast<std::uintptr_t>(second.connection.data());
    Put(second.bytes, 144 + 3 * 8, incomingConnection);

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
    options.layout = runtimeLayout.preview;
    NavPreview directPreview;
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
    for (const NavPreview* observed : {&directPreview, &preview}) {
        if (observed->areas.size() != 2 || observed->areas[0].vertices.size() != 4 ||
            observed->areas[1].vertices.size() != 4) {
            std::cerr << "Unexpected extracted polygon count\n";
            return 4;
        }
        const auto& firstArea = observed->areas[0];
        const auto& secondArea = observed->areas[1];
        if (firstArea.center.x != 32 || firstArea.center.y != 32 || firstArea.center.z != 0 ||
            secondArea.center.x != 96 || secondArea.center.y != 32 || secondArea.center.z != 0) {
            std::cerr << "Area centers do not match the native centroid fields\n";
            return 4;
        }
        if (firstArea.flags != firstFlags || secondArea.flags != secondFlags) {
            std::cerr << "Area flags did not preserve all 64 bits\n";
            return 4;
        }
        if (firstArea.connections.size() != 1 || !secondArea.connections.empty() ||
            firstArea.connections[0].fromEdge != sourceEdge ||
            firstArea.connections[0].toArea != 1 || firstArea.connections[0].toEdge != targetEdge) {
            std::cerr << "Outgoing connection direction or edge indices are incorrect\n";
            return 4;
        }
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
        json.find("\"from_edge\":1,\"to\":1,\"to_edge\":3") == std::string::npos ||
        json.find("\"center\":[32,32,0]") == std::string::npos ||
        json.find("\"center\":[96,32,0]") == std::string::npos ||
        json.find("\"flags\":" + std::to_string(firstFlags)) == std::string::npos ||
        json.find("\"flags\":" + std::to_string(secondFlags)) == std::string::npos ||
        json.find("\"to\":0") != std::string::npos) {
        std::cerr << "Output JSON did not contain expected fields\n";
        return 6;
    }
    std::cout << "Synthetic nav export test passed\n";
    return 0;
}
