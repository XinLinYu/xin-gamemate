#pragma once
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
namespace gamemate {
class GameLibrary;
class GameSessions;
class VulkanIntegration {
 public:
  VulkanIntegration(std::shared_ptr<GameLibrary> library, std::shared_ptr<GameSessions> sessions, std::filesystem::path data, bool test_mode);
  void Refresh();
  std::string error();
 private:
  std::shared_ptr<GameLibrary> library_;
  std::shared_ptr<GameSessions> sessions_;
  std::filesystem::path root_;
  bool test_mode_;
  std::mutex refresh_, status_;
  std::string error_, last_programs_;
  std::filesystem::path last_file_;
  std::filesystem::file_time_type last_write_{};
};
}
