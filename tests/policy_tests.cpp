#include <iostream>
#include "policy.h"

int main() {
  int checked = 0;
  int failed = 0;
  auto check = [&](bool passed, const char* name) {
    ++checked;
    if (!passed) { ++failed; std::cerr << "FAIL: " << name << '\n'; }
  };
  using namespace gamemate;
  check(IsTrustedDocument(kUiUrl), "trusted document");
  check(IsTrustedDocument(std::string(kUiUrl) + "#main"), "document fragment");
  for (const char* url : {"https://app.xin-gamemate.invalid.evil/index.html",
       "https://app.xin-gamemate.invalid@evil.test/index.html", "http://app.xin-gamemate.invalid/index.html",
       "https://app.xin-gamemate.invalid/other.html", "https://app.xin-gamemate.invalid/index.html?x=1",
       "file:///index.html", "about:blank", "data:text/html,hello", "https://example.com/"}) {
    check(!IsTrustedDocument(url), url);
  }
  check(AssetPath(kUiUrl) == "index.html", "index resource");
  check(AssetPath(std::string(kUiOrigin) + "/assets/main-Ab_123.js") == "assets/main-Ab_123.js", "JS asset");
  check(AssetPath(std::string(kUiOrigin) + "/assets/main.css").has_value(), "CSS asset");
  check(AssetPath(std::string(kUiOrigin) + "/assets/xingamemate-icon.png").has_value(), "PNG brand asset");
  check(AssetPath(std::string(kUiOrigin) + "/assets/covers/12345678-1234-1234-1234-123456789abc.jpg").has_value(), "local cover asset");
  check(IsEntryId("12345678-1234-1234-1234-123456789abc"), "stable game ID");
  check(AssetPath(std::string(kUiOrigin) + "/assets/covers/12345678-1234-1234-1234-123456789abc.png?v=123").has_value(), "cover revision reloads through the same protected handler");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/covers/12345678-1234-1234-1234-123456789abc.jpg?v=../secret"), "cover query cannot address other files");
  check(SteamAssetPath("42", "steam/apps/42/${FILENAME}?t=123", "resource/library_schinese.jpg") == "/store_item_assets/steam/apps/42/resource/library_schinese.jpg?t=123", "Steam asset preserves the returned per-resource path");
  for (const char* file : {"../other.jpg", "https://evil.test/a.jpg", "%2e%2e/private.jpg", "a\\b.jpg", "//evil.test/a.jpg", "x.jpg\r\nHeader:value"}) check(!SteamAssetPath("42", "steam/apps/42/${FILENAME}", file), "untrusted Steam asset path rejected");
  check(!SteamAssetPath("42", "steam/apps/43/${FILENAME}", "cover.jpg"), "Steam image must match the requested AppID");
  check(!SteamAssetPath("42", "steam/apps/42/no-placeholder.jpg", "cover.jpg"), "unknown Steam asset format is not guessed");
  for (const char* method : {"library.pin", "library.rename", "library.directory", "library.pickSteam", "library.steamStatus", "library.refreshSteam"}) check(IsAllowedMethod(method), method);
  check(!IsEntryId("../../private-file"), "game IDs cannot address paths");
  check(!IsEntryId("12345678_1234-1234-1234-123456789abc"), "malformed ID rejected");
  check(IsDataKey("records.memo-1"), "bounded data key");
  for (const auto& key : {std::string(), std::string("../private"), std::string("name with spaces"), std::string(65, 'x'), std::string("nul\0key", 7)}) check(!IsDataKey(key), "invalid data key rejected");
  for (const char* method : {"data.read", "data.write", "credentials.status", "credentials.save", "credentials.remove"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"records.list", "records.save", "records.remove"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"records.execute", "records.clearAll"}) check(!IsAllowedMethod(method), method);
  for (const char* method : {"credentials.read", "credentials.use", "data.execute"}) check(!IsAllowedMethod(method), method);
  for (const char* method : {"session.status", "session.current", "session.page", "session.correct", "session.candidate", "session.bind", "session.cancel"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"session.attachPid", "session.exec", "session.bindPath", "session.addCurrent"}) check(!IsAllowedMethod(method), method);
  for (const char* path : {"../logs/host.log", "assets/../secret.js", "assets/%2e%2e/secret.js",
       "assets/%252e%252e/secret.js", "assets/a.js?path=secret", "assets/a.js/secret", "assets//a.js",
       "assets/a\\b.js", "assets/c:/a.js", "assets/.hidden", "assets/config.json", "index.html/evil",
       "assets/../private.png", "assets/%2e%2e/private.png"}) {
    check(!AssetPath(std::string(kUiOrigin) + "/" + path), path);
  }
  check(!AssetPath("https://example.com/assets/main.js"), "external resource");
  check(!AssetPath("https://app.xin-gamemate.invalid.evil/assets/a.js"), "spoofed asset origin");
  for (const char* method : {"app.info", "window.hide", "window.show", "window.minimize", "window.toggleMaximize", "window.close", "window.resolveClose", "app.quit", "library.list", "library.scanSteam", "library.pickManual", "library.import", "library.open", "library.remove", "library.get", "settings.get", "settings.set"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"", "shell.exec", "file.read", "window.hide ", "window.close ", "Window.Minimize", "window.setBounds", "App.Info", "__proto__"}) check(!IsAllowedMethod(method), method);
  for (const char* action : {"cancel", "hide", "quit"}) check(IsCloseResponseAction(action), action);
  for (const char* action : {"", "ask", "exit", "QUIT", "quit "}) check(!IsCloseResponseAction(action), action);
  std::cout << checked << " policy checks, " << failed << " failures\n";
  return failed ? 1 : 0;
}
