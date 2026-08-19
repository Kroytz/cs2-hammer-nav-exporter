#pragma once

#include "runtime_layout.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace hammer_nav {

bool WriteOfficialNav(std::uintptr_t navMeshAddress, const OfficialNavLayout& layout,
                      const std::filesystem::path& path, std::string& error);

} // namespace hammer_nav
