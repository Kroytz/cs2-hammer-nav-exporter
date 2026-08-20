#pragma once

#include "runtime_layout.h"

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace hammer_nav {

bool FindUniqueSignatureInRange(const std::byte* data, std::size_t size,
                                std::uintptr_t runtimeBase,
                                const ModuleSignature& signature,
                                std::uintptr_t& address, std::string& diagnostic);

bool FindUniqueModuleSignature(HMODULE module, const ModuleSignature& signature,
                               std::uintptr_t& address, std::string& diagnostic);

} // namespace hammer_nav
