#pragma once

#include <filesystem>
#include <string_view>

namespace gamemate {
void SetLogFile(const std::filesystem::path& path);
void Log(std::string_view event, int error = 0);
}
