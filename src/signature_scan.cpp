#include "signature_scan.h"

#include <cstring>
#include <sstream>

namespace hammer_nav {
namespace {

bool IsValidSignature(const ModuleSignature& signature, std::string& error) {
    if (signature.length == 0 || signature.length > kMaxSignatureBytes) {
        error = "signature length is outside the supported range";
        return false;
    }
    if (signature.addressMode == SignatureAddressMode::RipRelative32) {
        if (signature.displacementOffset > signature.length ||
            sizeof(std::int32_t) > signature.length - signature.displacementOffset ||
            signature.instructionEndOffset > signature.length) {
            error = "RIP-relative signature metadata exceeds the pattern length";
            return false;
        }
    } else if (signature.addressMode != SignatureAddressMode::Match) {
        error = "signature address mode is unsupported";
        return false;
    }
    return true;
}

bool Matches(const std::byte* candidate, const ModuleSignature& signature) {
    for (std::size_t index = 0; index < signature.length; ++index) {
        if (signature.masks[index] != 0 &&
            static_cast<std::uint8_t>(candidate[index]) != signature.bytes[index]) {
            return false;
        }
    }
    return true;
}

bool ResolveMatch(std::uintptr_t match, const std::byte* candidate,
                  const ModuleSignature& signature, std::uintptr_t& result,
                  std::string& error) {
    std::intptr_t resolved = static_cast<std::intptr_t>(match);
    if (signature.addressMode == SignatureAddressMode::RipRelative32) {
        std::int32_t displacement = 0;
        std::memcpy(&displacement, candidate + signature.displacementOffset,
                    sizeof(displacement));
        resolved += static_cast<std::intptr_t>(signature.instructionEndOffset);
        resolved += displacement;
    }
    resolved += signature.resultOffset;
    if (resolved <= 0) {
        error = "signature resolved to a non-positive address";
        return false;
    }
    result = static_cast<std::uintptr_t>(resolved);
    return true;
}

} // namespace

bool FindUniqueSignatureInRange(const std::byte* data, std::size_t size,
                                std::uintptr_t runtimeBase,
                                const ModuleSignature& signature,
                                std::uintptr_t& address, std::string& diagnostic) {
    address = 0;
    if (data == nullptr) {
        diagnostic = "signature scan range is null";
        return false;
    }
    if (!IsValidSignature(signature, diagnostic)) return false;
    if (size < signature.length) {
        diagnostic = "signature is longer than the scan range";
        return false;
    }

    std::size_t matches = 0;
    std::uintptr_t resolved = 0;
    for (std::size_t offset = 0; offset <= size - signature.length; ++offset) {
        const std::byte* candidate = data + offset;
        if (!Matches(candidate, signature)) continue;
        std::string resolutionError;
        std::uintptr_t candidateAddress = 0;
        if (!ResolveMatch(runtimeBase + offset, candidate, signature,
                          candidateAddress, resolutionError)) {
            diagnostic = resolutionError;
            return false;
        }
        ++matches;
        resolved = candidateAddress;
        if (matches > 1) break;
    }
    if (matches != 1) {
        std::ostringstream stream;
        stream << "signature expected one match but found " << matches;
        diagnostic = stream.str();
        return false;
    }
    address = resolved;
    std::ostringstream stream;
    stream << "signature resolved unique address 0x" << std::hex << address;
    diagnostic = stream.str();
    return true;
}

bool FindUniqueModuleSignature(HMODULE module, const ModuleSignature& signature,
                               std::uintptr_t& address, std::string& diagnostic) {
    address = 0;
    if (module == nullptr) {
        diagnostic = "signature scan module is null";
        return false;
    }
    if (!IsValidSignature(signature, diagnostic)) return false;

    const auto base = reinterpret_cast<std::uintptr_t>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) {
        diagnostic = "module has an invalid DOS header";
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        diagnostic = "module has an invalid PE64 header";
        return false;
    }

    const auto imageEnd = base + nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
    std::size_t totalMatches = 0;
    std::uintptr_t resolved = 0;
    for (std::uint16_t index = 0; index < nt->FileHeader.NumberOfSections; ++index) {
        const auto& section = sections[index];
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 ||
            (section.Characteristics & IMAGE_SCN_MEM_READ) == 0) {
            continue;
        }
        const std::size_t sectionSize = section.Misc.VirtualSize;
        if (sectionSize < signature.length || section.VirtualAddress >= nt->OptionalHeader.SizeOfImage ||
            sectionSize > nt->OptionalHeader.SizeOfImage - section.VirtualAddress) {
            continue;
        }
        const auto* bytes = reinterpret_cast<const std::byte*>(base + section.VirtualAddress);
        for (std::size_t offset = 0; offset <= sectionSize - signature.length; ++offset) {
            const std::byte* candidate = bytes + offset;
            if (!Matches(candidate, signature)) continue;
            std::string resolutionError;
            std::uintptr_t candidateAddress = 0;
            if (!ResolveMatch(base + section.VirtualAddress + offset, candidate, signature,
                              candidateAddress, resolutionError)) {
                diagnostic = resolutionError;
                return false;
            }
            ++totalMatches;
            resolved = candidateAddress;
            if (totalMatches > 1) break;
        }
        if (totalMatches > 1) break;
    }
    if (totalMatches != 1) {
        std::ostringstream stream;
        stream << "module signature expected one executable match but found " << totalMatches;
        diagnostic = stream.str();
        return false;
    }
    if (resolved < base || resolved >= imageEnd) {
        diagnostic = "module signature resolved outside the loaded image";
        return false;
    }
    address = resolved;
    std::ostringstream stream;
    stream << "module signature resolved unique RVA 0x" << std::hex << (address - base);
    diagnostic = stream.str();
    return true;
}

} // namespace hammer_nav
