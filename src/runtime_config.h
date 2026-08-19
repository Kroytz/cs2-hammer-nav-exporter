#pragma once

#include "runtime_layout.h"

#include <filesystem>
#include <string>

namespace hammer_nav {

bool LoadRuntimeLayout(const std::filesystem::path& path, RuntimeLayout& layout,
                       std::string& error);

} // namespace hammer_nav
