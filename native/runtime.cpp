#include "runtime.h"

#include <windows.h>
#include <fstream>
#include <mutex>

namespace gamemate {
namespace {
std::filesystem::path log_file;
std::mutex log_mutex;
}

void SetLogFile(const std::filesystem::path& path) { log_file = path; }

void Log(std::string_view event, int error) {
  std::lock_guard lock(log_mutex);
  std::ofstream stream(log_file, std::ios::app);
  if (!stream) {
    OutputDebugStringA("Xin GameMate: could not write host log.\n");
    return;
  }
  SYSTEMTIME now{};
  GetSystemTime(&now);
  stream << now.wYear << '-' << now.wMonth << '-' << now.wDay << ' '
         << now.wHour << ':' << now.wMinute << ':' << now.wSecond
         << " UTC " << event << " code=" << error << '\n';
}
}
