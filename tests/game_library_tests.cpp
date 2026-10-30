#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <shobjidl.h>
#include <wrl/client.h>
#include "game_library.h"
#include "local_data.h"

namespace {
void Write(const std::filesystem::path& path, const std::string& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream stream(path, std::ios::binary);
  stream << text;
}
}

int main() {
  const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const auto temporary = std::filesystem::temp_directory_path();
  const auto root = temporary / (L"gamemate-library-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  if (!std::filesystem::equivalent(root.parent_path(), temporary) || !root.filename().wstring().starts_with(L"gamemate-library-tests-")) { std::cerr << "Unsafe temporary test directory\n"; return 1; }
  int checks = 0;
  auto check = [&](bool condition, const char* name) { ++checks; if (!condition) throw std::runtime_error(name); };
  auto rejects = [&](auto action, const char* name) { bool failed = false; try { action(); } catch (const std::exception&) { failed = true; } check(failed, name); };
  std::string steam_id, manual_id;
  try {
    std::filesystem::create_directories(root);
    const auto steam = root / L"Steam";
    const auto second = root / L"SecondLibrary";
    auto escaped = second.string();
    for (size_t at = 0; (at = escaped.find('\\', at)) != escaped.npos; at += 2) escaped.insert(at, "\\");
    Write(steam / L"steamapps/libraryfolders.vdf", "\"libraryfolders\"{\"0\"{\"path\"\"" + escaped + "\"}}");
    Write(second / L"steamapps/appmanifest_4242.acf", "// sample\n\"AppState\"{\"appid\"\"4242\"\"name\"\"Test Game\"\"installdir\"\"Installed Game\"\"StateFlags\"\"4\"}");
    Write(second / L"steamapps/appmanifest_4243.acf", "\"AppState\"{\"appid\"\"4243\"\"name\"\"Not Installed\"\"installdir\"\"Missing\"}");
    Write(second / L"steamapps/appmanifest_4244.acf", "\"AppState\"{\"appid\"\"4244\"\"name\"\"Traversal\"\"installdir\"\"..\\..\"}");
    std::filesystem::create_directories(second / L"steamapps/common/Installed Game");
    // Use an installed, signed no-argument program; do not copy executable probes.
    wchar_t system[32768]{};
    if (!GetSystemDirectoryW(system, 32768)) throw std::runtime_error("System directory unavailable");
    const auto target = std::filesystem::path(system) / L"rundll32.exe";
    const auto program = root / L"本机游戏.lnk";
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) throw std::runtime_error("Cannot create shortcut fixture");
    if (FAILED(link->SetPath(target.c_str()))) throw std::runtime_error("Cannot set shortcut target");
    Microsoft::WRL::ComPtr<IPersistFile> shortcut;
    if (FAILED(link.As(&shortcut)) || FAILED(shortcut->Save(program.c_str(), TRUE))) throw std::runtime_error("Cannot save shortcut fixture");
    {
      gamemate::GameLibrary library(root / L"data");
      check(library.List().empty(), "new library is empty");
      check(library.ScanSteamAt({}).empty(), "missing Steam is a normal empty result");
      const auto discovered = library.ScanSteamAt(steam);
      check(discovered.size() == 1, "only installed safe manifests are discovered");
      check(discovered[0].launch == "steam://run/4242", "Steam uses normal platform launch URI");
      check(!discovered[0].imported && library.List().empty(), "scan does not import without selection");
      steam_id = discovered[0].id;
      library.Import({steam_id});
      check(library.List().size() == 1, "explicit Steam selection imports");
      library.data().WriteEntry(steam_id, "records", "keep existing entry records");
      check(library.ScanSteamAt(steam)[0].id == steam_id, "rescan preserves stable entry identity");
      library.Import({steam_id});
      check(library.List().size() == 1, "reimport does not duplicate game");
      check(library.data().ReadEntry(steam_id, "records") == "keep existing entry records", "Steam reimport preserves associated data");
      Write(steam / L"appcache/librarycache/4242/library_600x900_schinese.png", "local Chinese portrait fixture");
      check(!library.ScanSteamAt(steam)[0].cover.empty(), "Chinese-suffixed PNG cache is discovered");
      check(library.Find(steam_id).cover == steam_id + ".png", "rescan fills the already imported row without reimport");
      check(library.ApplySteamMetadata(steam_id, "测试游戏", ""), "Steam metadata updates an existing entry");
      check(library.Find(steam_id).name == "测试游戏", "official Chinese name replaces the source title");
      library.Rename(steam_id, "Test Game");
      const auto original_launch = library.Find(steam_id).launch;
      library.ApplySteamMetadata(steam_id, "不得覆盖玩家名称", "");
      check(library.ApplySteamMetadata(steam_id, std::string(121, 'x'), ""), "official metadata does not inherit the manual rename length restriction");
      check(library.Find(steam_id).name == "Test Game" && library.Find(steam_id).launch == original_launch, "metadata preserves a manual alias and launch entry");
      rejects([&]() { library.Rename(steam_id, "   "); }, "blank rename rejected");
      rejects([&]() { library.Rename(steam_id, std::string(121, 'x')); }, "overlong rename rejected");
      check(library.data().ReadEntry(steam_id, "records") == "keep existing entry records", "metadata and rename preserve entry records");
      Write(second / L"steamapps/appmanifest_broken.acf", "\"AppState\"{\"name\"\"broken\"");
      check(library.ScanSteamAt(steam).size() == 1 && !library.SteamScanIssues().empty(), "one malformed manifest does not discard healthy installed games");
      check(library.ScanSteamAt(root / L"unavailable-library").empty() && !library.SteamScanIssues().empty(), "unavailable library is reported rather than presented as a complete empty scan");
      library.ScanSteamAt(steam);
      check(library.GameDirectory(steam_id) == std::filesystem::path(library.Find(steam_id).identity.substr(6)), "Steam directory comes from the actual discovered installation");
      const auto manual = library.PrepareManual(program);
      manual_id = manual.id;
      library.Import({manual_id}, "Test Game");
      check(library.List().size() == 2, "same title from different sources stays independent");
      check(library.PrepareManual(program).id == manual_id, "manual path dedup preserves ID");
      check(library.PrepareManual(target).id == manual_id, "program and plain shortcut resolve to the same imported installation");
      check(library.PrepareManual(target).name == "Test Game", "duplicate preview uses the existing entry display name");
      library.data().WriteEntry(manual_id, "records", "manual entry records");
      library.Import({manual_id}, "Must not rename an existing entry");
      check(library.Find(manual_id).name == "Test Game", "duplicate manual import preserves the saved display name");
      check(library.Find(manual_id).launch == manual.launch, "duplicate manual import preserves the saved shortcut entry");
      check(library.data().ReadEntry(manual_id, "records") == "manual entry records", "duplicate manual import preserves its associated data");
      check(library.Find(manual_id).launch == manual.launch, "deduplication keeps the originally selected shortcut launch flow");
      check(std::filesystem::equivalent(library.GameDirectory(manual_id), target.parent_path()), "directory resolves a plain shortcut target instead of the desktop folder");
      library.Pin(steam_id, true); library.Pin(manual_id, true);
      check(library.List()[0].id == manual_id && library.List()[1].id == steam_id, "newly pinned game comes before previously pinned games");
      library.Pin(manual_id, false);
      check(library.List()[0].id == steam_id && library.List()[1].id == manual_id, "unpin restores ordinary import order behind pinned entries");
      const auto variant = root / L"different-entry.lnk";
      if (FAILED(link->SetArguments(L"--another-game")) || FAILED(shortcut->Save(variant.c_str(), TRUE))) throw std::runtime_error("Cannot save argument shortcut fixture");
      check(library.PrepareManual(variant).id != manual_id, "shortcut arguments prevent speculative installation merging");
      if (FAILED(link->SetArguments(L"")) || FAILED(link->SetWorkingDirectory(root.c_str())) || FAILED(shortcut->Save(variant.c_str(), TRUE))) throw std::runtime_error("Cannot save working-directory shortcut fixture");
      check(library.PrepareManual(variant).id != manual_id, "different shortcut working directories remain independent");
      rejects([&]() { library.PrepareManual(root / L"not-a-game.txt"); }, "invalid manual target rejected");
      rejects([&]() { library.Import({manual_id}, "   "); }, "blank display name rejected");
      rejects([&]() { library.Import({manual_id, "unknown"}); }, "unknown candidate prevents partial import");
      library.SetPreference("view", "list");
      library.SetPreference("closeAction", "hide");
      rejects([&]() { library.SetPreference("view", "unknown"); }, "invalid preference rejected");
      const auto process_id = library.Launch(nullptr, manual_id);
      check(process_id != 0, "ShellExecute really creates a process from the saved shortcut");
      const auto process = OpenProcess(SYNCHRONIZE, FALSE, process_id);
      if (!process && GetLastError() != ERROR_INVALID_PARAMETER) throw std::runtime_error("Cannot observe the test process exit");
      const bool finished = !process || WaitForSingleObject(process, 5000) == WAIT_OBJECT_0;
      if (process) CloseHandle(process);
      check(finished, "signed no-argument process exits before fixture cleanup");
    }
    {
      gamemate::GameLibrary restored(root / L"data");
      check(restored.List().size() == 2, "library restores after database reopen");
      check(restored.Preference("view", "grid") == "list", "view preference restores");
      check(restored.Preference("closeAction", "ask") == "hide", "close preference restores");
      check(restored.Find(steam_id).name == "Test Game", "entry keeps its name and identity");
      check(restored.Find(steam_id).pin_order > 0 && restored.List()[0].id == steam_id, "pin state and order survive a database reopen");
      check(restored.data().ReadEntry(steam_id, "records") == "keep existing entry records", "reimported Steam records survive reopen");
      restored.Remove(steam_id);
      check(!restored.ApplySteamMetadata(steam_id, "迟到的资料", "late image"), "late metadata cannot resurrect a removed entry or its cover");
      check(restored.List().size() == 1 && restored.List()[0].id == manual_id, "removing one source leaves the other");
      const auto manual_candidate = restored.PrepareManual(program);
      check(manual_candidate.id == manual_id, "candidate refers to the existing entry before deletion");
      restored.Remove(manual_id);
      rejects([&]() { restored.Import({manual_id}); }, "deleted candidate cannot revive its original entry ID");
      const auto new_candidate = restored.PrepareManual(program);
      check(new_candidate.id != manual_id, "reselecting a deleted installation assigns a fresh entry ID");
      restored.Import({new_candidate.id});
      check(restored.List().size() == 1 && restored.List()[0].id == new_candidate.id, "reimport creates a new independent entry");
      std::filesystem::remove(program);
      rejects([&]() { restored.Launch(nullptr, new_candidate.id); }, "missing program reports failure");
      rejects([&]() { restored.GameDirectory(new_candidate.id); }, "missing shortcut cannot open an unrelated parent directory");
    }
    std::cout << checks << " game library checks passed" << std::endl;
  } catch (const std::exception& reason) {
    std::cerr << "FAIL: " << reason.what() << '\n';
    std::error_code cleanup_error;
    std::filesystem::remove_all(root, cleanup_error);
    if (SUCCEEDED(com)) CoUninitialize();
    return 1;
  }
  if (SUCCEEDED(com)) CoUninitialize();
  std::error_code cleanup_error;
  std::filesystem::remove_all(root, cleanup_error);
  if (cleanup_error) { std::cerr << "Temporary test cleanup failed: " << cleanup_error.message() << '\n'; return 1; }
  return 0;
}
