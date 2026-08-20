#include "signature_scan.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

namespace {

hammer_nav::ModuleSignature MakePattern(std::initializer_list<int> values) {
    hammer_nav::ModuleSignature signature{};
    for (const int value : values) {
        const std::size_t index = signature.length++;
        if (value < 0) {
            signature.masks[index] = 0;
        } else {
            signature.bytes[index] = static_cast<std::uint8_t>(value);
            signature.masks[index] = 0xFF;
        }
    }
    return signature;
}

bool TestWildcardUniqueMatch() {
    std::array<std::byte, 16> data{};
    data[5] = std::byte{0xAA};
    data[6] = std::byte{0xBB};
    data[7] = std::byte{0x19};
    data[8] = std::byte{0xDD};
    auto signature = MakePattern({0xAA, 0xBB, -1, 0xDD});
    std::uintptr_t address = 0;
    std::string diagnostic;
    return hammer_nav::FindUniqueSignatureInRange(
               data.data(), data.size(), 0x1000, signature, address, diagnostic) &&
           address == 0x1005;
}

bool TestMultipleMatchesFailClosed() {
    std::array<std::byte, 12> data{};
    data[1] = std::byte{0xAA};
    data[2] = std::byte{0xBB};
    data[7] = std::byte{0xAA};
    data[8] = std::byte{0xBB};
    const auto signature = MakePattern({0xAA, 0xBB});
    std::uintptr_t address = 0;
    std::string diagnostic;
    return !hammer_nav::FindUniqueSignatureInRange(
        data.data(), data.size(), 0x2000, signature, address, diagnostic);
}

bool TestRipRelativeResolution() {
    std::array<std::byte, 24> data{};
    constexpr std::size_t matchOffset = 4;
    data[matchOffset] = std::byte{0x48};
    data[matchOffset + 1] = std::byte{0x8B};
    data[matchOffset + 2] = std::byte{0x05};
    const std::int32_t displacement = 8;
    std::memcpy(data.data() + matchOffset + 3, &displacement, sizeof(displacement));
    auto signature = MakePattern({0x48, 0x8B, 0x05, -1, -1, -1, -1});
    signature.addressMode = hammer_nav::SignatureAddressMode::RipRelative32;
    signature.displacementOffset = 3;
    signature.instructionEndOffset = 7;
    std::uintptr_t address = 0;
    std::string diagnostic;
    return hammer_nav::FindUniqueSignatureInRange(
               data.data(), data.size(), 0x3000, signature, address, diagnostic) &&
           address == 0x3013;
}

} // namespace

int main() {
    if (!TestWildcardUniqueMatch()) {
        std::cerr << "Wildcard signature test failed\n";
        return 1;
    }
    if (!TestMultipleMatchesFailClosed()) {
        std::cerr << "Ambiguous signature did not fail closed\n";
        return 1;
    }
    if (!TestRipRelativeResolution()) {
        std::cerr << "RIP-relative signature test failed\n";
        return 1;
    }
    std::cout << "Signature scan tests passed\n";
    return 0;
}
