#pragma once

#include "runtime_layout.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hammer_nav {

struct Vec3 {
    float x{};
    float y{};
    float z{};
};

struct Connection {
    std::uint32_t fromEdge{};
    std::uint32_t toArea{};
    std::uint32_t toEdge{};
};

struct Area {
    std::uint32_t id{};
    std::int32_t polygonIndex{};
    std::uint64_t flags{};
    Vec3 center{};
    std::vector<Vec3> vertices;
    std::vector<Connection> connections;
};

struct NavPreview {
    std::uintptr_t headerAddress{};
    std::vector<Area> areas;
    std::vector<std::string> warnings;
};

struct ExtractOptions {
    std::uint32_t expectedAreaCount{};
    std::uint32_t maximumAreaCount{2'000'000};
    std::uint32_t maximumConnectionsPerEdge{4096};
    PreviewLayout layout{};
};

std::uintptr_t FindPreviewHeader(const ExtractOptions& options, std::string& diagnostic);
bool ExtractPreview(std::uintptr_t headerAddress, const ExtractOptions& options,
                    NavPreview& preview, std::string& error);
bool WritePreviewJson(const std::filesystem::path& path, const NavPreview& preview,
                      std::string& error);

} // namespace hammer_nav
