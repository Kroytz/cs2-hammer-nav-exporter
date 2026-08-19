#include "nav_extract.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>

namespace hammer_nav {
namespace {

constexpr std::size_t kScanChunkSize = 4 * 1024 * 1024;

bool IsWritableProtection(DWORD protection) {
    if ((protection & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        return false;
    }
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

bool ReadMemory(std::uintptr_t address, void* destination, std::size_t size) {
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                             destination, size, &bytesRead) != FALSE && bytesRead == size;
}

template <typename T>
bool ReadValue(std::uintptr_t address, T& value) {
    return ReadMemory(address, &value, sizeof(value));
}

bool IsFiniteCoordinate(const Vec3& point) {
    constexpr float kCoordinateLimit = 20'000'000.0F;
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) &&
           std::abs(point.x) <= kCoordinateLimit && std::abs(point.y) <= kCoordinateLimit &&
           std::abs(point.z) <= kCoordinateLimit;
}

bool ReadAreaPointer(std::uintptr_t areaArray, std::uint32_t index, std::uintptr_t& area) {
    return ReadValue(areaArray + static_cast<std::uintptr_t>(index) * sizeof(std::uintptr_t), area) &&
           area != 0;
}

bool ReadPolygonVertices(std::uintptr_t areaAddress, std::int32_t polygonIndex,
                         const PreviewLayout& layout, std::vector<Vec3>& vertices,
                         std::string& error) {
    vertices.clear();
    if (polygonIndex < 0) {
        error = "oriented/synthetic area has no indexed polygon in the preview mesh";
        return true;
    }

    std::uintptr_t mesh = 0;
    std::uintptr_t vertexArray = 0;
    std::uintptr_t polygonRecords = 0;
    if (!ReadValue(areaAddress + layout.areaMeshOffset, mesh) || mesh == 0 ||
        !ReadValue(mesh + layout.meshVertexArrayOffset, vertexArray) || vertexArray == 0 ||
        !ReadValue(mesh + layout.meshPolygonRecordsOffset, polygonRecords) || polygonRecords == 0) {
        error = "invalid polygon mesh pointers";
        return false;
    }

    const std::uintptr_t record = polygonRecords +
        static_cast<std::uintptr_t>(polygonIndex) * layout.polygonRecordStride;
    std::uint8_t vertexCount = 0;
    if (!ReadValue(record + layout.polygonVertexCountOffset, vertexCount) ||
        vertexCount < 3 || vertexCount > 4) {
        error = "unexpected polygon vertex count";
        return false;
    }

    vertices.reserve(vertexCount);
    for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
        std::int32_t vertexIndex = -1;
        if (!ReadValue(record + static_cast<std::uintptr_t>(vertex) *
                       layout.polygonVertexIndexStride, vertexIndex) ||
            vertexIndex < 0 || vertexIndex > 20'000'000) {
            error = "invalid polygon vertex index";
            return false;
        }
        Vec3 point{};
        if (!ReadValue(vertexArray + static_cast<std::uintptr_t>(vertexIndex) * sizeof(Vec3), point) ||
            !IsFiniteCoordinate(point)) {
            error = "invalid polygon vertex coordinate";
            return false;
        }
        vertices.push_back(point);
    }
    return true;
}

bool ValidateHeader(std::uintptr_t header, const ExtractOptions& options,
                    std::uint32_t& areaCount, int& score) {
    score = 0;
    std::uintptr_t areaArray = 0;
    const auto& layout = options.layout;
    if (header == 0 || !ReadValue(header + layout.headerAreaCountOffset, areaCount) || areaCount == 0 ||
        areaCount > options.maximumAreaCount ||
        (options.expectedAreaCount != 0 && areaCount != options.expectedAreaCount) ||
        !ReadValue(header + layout.headerAreaArrayOffset, areaArray) || areaArray == 0) {
        return false;
    }

    const std::uint32_t sampleCount = std::min<std::uint32_t>(areaCount, 16);
    for (std::uint32_t sample = 0; sample < sampleCount; ++sample) {
        const std::uint32_t index = sampleCount == 1
            ? 0
            : static_cast<std::uint32_t>((static_cast<std::uint64_t>(sample) * (areaCount - 1)) /
                                         (sampleCount - 1));
        std::uintptr_t area = 0;
        std::uint32_t storedIndex = std::numeric_limits<std::uint32_t>::max();
        std::int32_t polygonIndex = -2;
        Vec3 center{};
        if (!ReadAreaPointer(areaArray, index, area) ||
            !ReadValue(area + layout.areaStoredIndexOffset, storedIndex) || storedIndex != index ||
            !ReadValue(area + layout.areaPolygonIndexOffset, polygonIndex) || polygonIndex < -1 ||
            polygonIndex > 20'000'000 ||
            !ReadValue(area + layout.areaCenterOffset, center) || !IsFiniteCoordinate(center)) {
            return false;
        }
        score += 4;

        std::vector<Vec3> vertices;
        std::string vertexError;
        if (ReadPolygonVertices(area, polygonIndex, layout, vertices, vertexError)) {
            score += polygonIndex < 0 ? 1 : 4;
        } else {
            return false;
        }
    }
    return true;
}

void AppendJsonEscaped(std::ostream& stream, const std::string& value) {
    stream << '"';
    for (const unsigned char character : value) {
        switch (character) {
        case '\\': stream << "\\\\"; break;
        case '"': stream << "\\\""; break;
        case '\n': stream << "\\n"; break;
        case '\r': stream << "\\r"; break;
        case '\t': stream << "\\t"; break;
        default:
            if (character < 0x20) {
                stream << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                       << static_cast<unsigned int>(character) << std::dec << std::setfill(' ');
            } else {
                stream << static_cast<char>(character);
            }
        }
    }
    stream << '"';
}

} // namespace

std::uintptr_t FindPreviewHeader(const ExtractOptions& options, std::string& diagnostic) {
    if (options.expectedAreaCount == 0) {
        diagnostic = "expectedAreaCount is required for bounded header scanning";
        return 0;
    }
    SYSTEM_INFO systemInfo{};
    GetSystemInfo(&systemInfo);
    auto cursor = reinterpret_cast<std::uintptr_t>(systemInfo.lpMinimumApplicationAddress);
    const auto maximum = reinterpret_cast<std::uintptr_t>(systemInfo.lpMaximumApplicationAddress);
    std::vector<std::byte> buffer(kScanChunkSize);

    std::uint64_t scannedBytes = 0;
    const std::array<std::byte, sizeof(std::uint32_t)> needle = {
        static_cast<std::byte>(options.expectedAreaCount & 0xFF),
        static_cast<std::byte>((options.expectedAreaCount >> 8) & 0xFF),
        static_cast<std::byte>((options.expectedAreaCount >> 16) & 0xFF),
        static_cast<std::byte>((options.expectedAreaCount >> 24) & 0xFF),
    };

    while (cursor < maximum) {
        MEMORY_BASIC_INFORMATION region{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &region, sizeof(region)) == 0) {
            break;
        }
        const auto regionBase = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto regionSize = static_cast<std::size_t>(region.RegionSize);
        if (region.State == MEM_COMMIT && IsWritableProtection(region.Protect)) {
            std::size_t offset = 0;
            while (offset < regionSize) {
                const std::size_t request = std::min(kScanChunkSize, regionSize - offset);
                SIZE_T bytesRead = 0;
                if (ReadProcessMemory(GetCurrentProcess(),
                                      reinterpret_cast<const void*>(regionBase + offset),
                                      buffer.data(), request, &bytesRead) != FALSE) {
                    scannedBytes += bytesRead;
                    const std::byte* search = buffer.data();
                    const std::byte* end = buffer.data() + bytesRead;
                    while (search + needle.size() <= end) {
                        const void* foundByte = std::memchr(
                            search, static_cast<unsigned char>(needle[0]),
                            static_cast<std::size_t>(end - search));
                        if (foundByte == nullptr) break;
                        const auto* found = static_cast<const std::byte*>(foundByte);
                        const std::size_t position = static_cast<std::size_t>(found - buffer.data());
                        const std::uintptr_t countAddress = regionBase + offset + position;
                        if ((countAddress & 3U) == 0 &&
                            offset + position >= options.layout.headerAreaCountOffset &&
                            found + needle.size() <= end &&
                            std::memcmp(found, needle.data(), needle.size()) == 0) {
                            const std::uintptr_t header = countAddress -
                                options.layout.headerAreaCountOffset;
                            std::uint32_t areaCount = 0;
                            int score = 0;
                            if (ValidateHeader(header, options, areaCount, score)) {
                                std::ostringstream message;
                                message << "scanned " << scannedBytes
                                        << " writable bytes; selected validated header with "
                                        << areaCount << " areas and score " << score;
                                diagnostic = message.str();
                                return header;
                            }
                        }
                        search = found + 1;
                    }
                }
                offset += request;
            }
        }
        const std::uintptr_t next = regionBase + regionSize;
        if (next <= cursor) {
            break;
        }
        cursor = next;
    }

    std::ostringstream message;
    message << "scanned " << scannedBytes << " writable bytes; no validated nav preview header found";
    diagnostic = message.str();
    return 0;
}

bool ExtractPreview(std::uintptr_t headerAddress, const ExtractOptions& options,
                    NavPreview& preview, std::string& error) {
    preview = {};
    preview.headerAddress = headerAddress;

    std::uint32_t areaCount = 0;
    int score = 0;
    if (!ValidateHeader(headerAddress, options, areaCount, score)) {
        error = "candidate failed nav preview header validation";
        return false;
    }

    std::uintptr_t areaArray = 0;
    const auto& layout = options.layout;
    if (!ReadValue(headerAddress + layout.headerAreaArrayOffset, areaArray)) {
        error = "failed to read nav preview header";
        return false;
    }

    preview.areas.reserve(areaCount);
    std::unordered_map<std::uintptr_t, std::uint32_t> areaIds;
    areaIds.reserve(areaCount);
    std::vector<std::uintptr_t> areaAddresses(areaCount);

    for (std::uint32_t index = 0; index < areaCount; ++index) {
        std::uintptr_t areaAddress = 0;
        if (!ReadAreaPointer(areaArray, index, areaAddress)) {
            error = "failed to read area pointer at index " + std::to_string(index);
            return false;
        }
        areaAddresses[index] = areaAddress;
        areaIds.emplace(areaAddress, index);

        Area area{};
        area.id = index;
        if (!ReadValue(areaAddress + layout.areaPolygonIndexOffset, area.polygonIndex) ||
            !ReadValue(areaAddress + layout.areaCenterOffset, area.center) ||
            !ReadValue(areaAddress + layout.areaFlagsOffset, area.flags) ||
            !IsFiniteCoordinate(area.center)) {
            error = "failed to read area fields at index " + std::to_string(index);
            return false;
        }
        std::string vertexError;
        if (!ReadPolygonVertices(areaAddress, area.polygonIndex, layout,
                                 area.vertices, vertexError)) {
            error = "failed to read polygon at area " + std::to_string(index) + ": " + vertexError;
            return false;
        }
        if (area.polygonIndex < 0) {
            preview.warnings.push_back("area " + std::to_string(index) + ": " + vertexError);
        }
        preview.areas.push_back(std::move(area));
    }

    for (std::uint32_t index = 0; index < areaCount; ++index) {
        Area& area = preview.areas[index];
        const std::uint32_t edgeCount = area.vertices.empty() ? 4U
                                                              : static_cast<std::uint32_t>(area.vertices.size());
        for (std::uint32_t edge = 0; edge < edgeCount; ++edge) {
            std::uintptr_t connections = 0;
            if (!ReadValue(areaAddresses[index] + layout.areaConnectionsOffset +
                           static_cast<std::uintptr_t>(edge) * layout.areaConnectionSlotStride,
                           connections) || connections == 0) {
                continue;
            }
            std::uint32_t connectionCount = 0;
            if (!ReadValue(connections + layout.connectionCountOffset, connectionCount) ||
                connectionCount > options.maximumConnectionsPerEdge) {
                preview.warnings.push_back("area " + std::to_string(index) +
                                           " edge " + std::to_string(edge) +
                                           ": rejected implausible connection count");
                continue;
            }
            for (std::uint32_t connection = 0; connection < connectionCount; ++connection) {
                const std::uintptr_t record = connections + layout.connectionRecordsOffset +
                    static_cast<std::uintptr_t>(connection) * layout.connectionRecordStride;
                std::uintptr_t targetArea = 0;
                std::uint8_t targetEdge = 0;
                if (!ReadValue(record + layout.connectionTargetAreaOffset, targetArea) ||
                    !ReadValue(record + layout.connectionTargetEdgeOffset, targetEdge)) {
                    continue;
                }
                const auto found = areaIds.find(targetArea);
                if (found == areaIds.end()) {
                    continue;
                }
                area.connections.push_back(Connection{edge, found->second, targetEdge});
            }
        }
        std::sort(area.connections.begin(), area.connections.end(), [](const Connection& left,
                                                                       const Connection& right) {
            return std::tie(left.fromEdge, left.toArea, left.toEdge) <
                   std::tie(right.fromEdge, right.toArea, right.toEdge);
        });
        area.connections.erase(std::unique(area.connections.begin(), area.connections.end(),
            [](const Connection& left, const Connection& right) {
                return left.fromEdge == right.fromEdge && left.toArea == right.toArea &&
                       left.toEdge == right.toEdge;
            }), area.connections.end());
    }
    return true;
}

bool WritePreviewJson(const std::filesystem::path& path, const NavPreview& preview,
                      std::string& error) {
    std::error_code filesystemError;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), filesystemError);
        if (filesystemError) {
            error = "failed to create output directory: " + filesystemError.message();
            return false;
        }
    }

    const std::filesystem::path temporary = path.wstring() + L".tmp";
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) {
        error = "failed to open temporary output file";
        return false;
    }
    stream.imbue(std::locale::classic());
    stream << std::setprecision(9);
    stream << "{\n  \"format\": \"hammer-nav-preview-v1\",\n";
    stream << "  \"coordinate_system\": \"Source 2 world units, Z up\",\n";
    stream << "  \"area_count\": " << preview.areas.size() << ",\n";
    stream << "  \"areas\": [\n";
    for (std::size_t index = 0; index < preview.areas.size(); ++index) {
        const Area& area = preview.areas[index];
        stream << "    {\"id\":" << area.id << ",\"polygon_index\":" << area.polygonIndex
               << ",\"flags\":" << area.flags << ",\"center\":[" << area.center.x << ','
               << area.center.y << ',' << area.center.z << "],\"vertices\":[";
        for (std::size_t vertex = 0; vertex < area.vertices.size(); ++vertex) {
            if (vertex != 0) stream << ',';
            const Vec3& point = area.vertices[vertex];
            stream << '[' << point.x << ',' << point.y << ',' << point.z << ']';
        }
        stream << "],\"connections\":[";
        for (std::size_t connection = 0; connection < area.connections.size(); ++connection) {
            if (connection != 0) stream << ',';
            const Connection& link = area.connections[connection];
            stream << "{\"from_edge\":" << link.fromEdge << ",\"to\":" << link.toArea
                   << ",\"to_edge\":" << link.toEdge << '}';
        }
        stream << "]}" << (index + 1 == preview.areas.size() ? "\n" : ",\n");
    }
    stream << "  ],\n  \"warnings\": [";
    for (std::size_t index = 0; index < preview.warnings.size(); ++index) {
        if (index != 0) stream << ',';
        AppendJsonEscaped(stream, preview.warnings[index]);
    }
    stream << "]\n}\n";
    stream.close();
    if (!stream) {
        error = "failed while writing output JSON";
        return false;
    }

    std::filesystem::remove(path, filesystemError);
    filesystemError.clear();
    std::filesystem::rename(temporary, path, filesystemError);
    if (filesystemError) {
        error = "failed to finalize output JSON: " + filesystemError.message();
        return false;
    }
    return true;
}

} // namespace hammer_nav
