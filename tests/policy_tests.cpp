#include <iostream>
#include "compatibility.h"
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
  check(AssetPath(std::string(kUiOrigin) + "/assets/ai-drafts/12345678-1234-1234-1234-123456789abc.jpg").has_value(), "in-memory AI draft JPEG asset allowed");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/ai-drafts/not-a-uuid.jpg"), "malformed AI draft asset rejected");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/ai-drafts/12345678-1234-1234-1234-123456789abc.png"), "non-JPEG AI draft rejected");
  check(AssetPath(std::string(kUiOrigin) + "/assets/ai-attachments/11111111-1111-4111-8111-111111111111/22222222-2222-4222-8222-222222222222.jpg").has_value(), "persisted AI attachment JPEG asset allowed");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/ai-attachments/11111111-1111-4111-8111-111111111111/../22222222-2222-4222-8222-222222222222.jpg"), "AI attachment path traversal rejected");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/ai-attachments/11111111-1111-4111-8111-111111111111/secret.jpg"), "AI attachment non-UUID filename rejected");
  check(!AssetPath(std::string(kUiOrigin) + "/assets/ai-attachments/11111111-1111-4111-8111-111111111111/22222222-2222-4222-8222-222222222222.jpg?v=1"), "AI attachment query rejected");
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
  for (const char* method : {"models.providers", "models.list", "models.save", "models.remove", "models.setDefault", "models.test"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"models.secret", "models.readKey", "models.rawHttp", "models.exec"}) check(!IsAllowedMethod(method), method);
  for (const char* method : {"ai.conversations", "ai.turns", "ai.create", "ai.rename", "ai.selectModel", "ai.send", "ai.retry", "ai.stop", "ai.deleteConversation", "ai.openSource", "ai.captureScreen", "ai.stageImage", "ai.cropDraft", "ai.discardDraft", "ai.restoreTurnAttachments"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"ai.rawRequest", "ai.openExternal", "ai.clearAll", "ai.readKey", "ai.pickFile", "ai.readDiskImage"}) check(!IsAllowedMethod(method), method);
  for (const char* provider : {"deepseek", "glm", "qwen", "doubao"}) check(IsModelProvider(provider), provider);
  for (const char* provider : {"", "openai", "DEEPSEEK", "custom"}) check(!IsModelProvider(provider), "unsupported provider rejected");
  for (const char* source : {"baidu", "bing", "google", "bilibili", "youtube", "xiaoheihe"}) check(IsSearchSource(source), source);
  for (const char* source : {"", "file", "XIAOHEIHE", "https://www.xiaoheihe.cn/app/search/list?q=a", "nga"}) check(!IsSearchSource(source), "unsupported search source rejected");
  for (const char* status : {"unverified", "verified", "no_web_search", "failed"}) check(IsModelVerifyStatus(status), status);
  for (const char* status : {"", "ok", "pending"}) check(!IsModelVerifyStatus(status), "invalid verify status rejected");
  for (const char* url : {"https://api.deepseek.com", "https://open.bigmodel.cn/api/paas/v4", "https://dashscope.aliyuncs.com/", "https://ark.cn-beijing.volces.com/api/v3", "https://proxy.example.com:8443/v1"}) {
    check(IsValidModelBaseUrl(url), url);
  }
  for (const char* url : {"", "http://api.deepseek.com", "http://127.0.0.1:8080", "https://user:pass@api.deepseek.com", "https://api.deepseek.com?key=1", "https://api.deepseek.com#frag", "https://api.deepseek.com/../v1", "https://api.deepseek.com//v1", "https://api.deepseek.com:0", "https://api.deepseek.com:70000", "https://api.deepseek.com/a b", "file:///etc/passwd"}) {
    check(!IsValidModelBaseUrl(url, false), "invalid model base URL rejected in production mode");
  }
  check(IsValidModelBaseUrl("http://127.0.0.1:19450/deepseek", true), "loopback HTTP allowed only in explicit test mode");
  check(!IsValidModelBaseUrl("http://example.com/v1", true), "non-loopback HTTP stays rejected even in test mode");
  check(!IsValidModelBaseUrl("http://localhost:8080/v1", true), "localhost HTTP stays rejected even in test mode");
  check(NormalizeModelBaseUrl("https://api.deepseek.com///") == "https://api.deepseek.com", "trailing slashes normalized");
  for (const char* method : {"session.status", "session.current", "session.page", "session.correct", "session.candidate", "session.bind", "session.cancel"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"session.attachPid", "session.exec", "session.bindPath", "session.addCurrent"}) check(!IsAllowedMethod(method), method);
  for (const char* method : {"update.status", "update.check", "update.install"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"update.exec", "update.setUrl", "update.download", "update.run"}) check(!IsAllowedMethod(method), method);
  for (const char* path : {"../logs/host.log", "assets/../secret.js", "assets/%2e%2e/secret.js",
       "assets/%252e%252e/secret.js", "assets/a.js?path=secret", "assets/a.js/secret", "assets//a.js",
       "assets/a\\b.js", "assets/c:/a.js", "assets/.hidden", "assets/config.json", "index.html/evil",
       "assets/../private.png", "assets/%2e%2e/private.png"}) {
    check(!AssetPath(std::string(kUiOrigin) + "/" + path), path);
  }
  check(!AssetPath("https://example.com/assets/main.js"), "external resource");
  check(!AssetPath("https://app.xin-gamemate.invalid.evil/assets/a.js"), "spoofed asset origin");
  for (const char* method : {"app.info", "app.openLicenses", "app.openLogs", "app.relaunchElevated", "window.hide", "window.show", "window.minimize", "window.toggleMaximize", "window.close", "window.resolveClose", "app.quit", "library.list", "library.scanSteam", "library.pickManual", "library.import", "library.open", "library.remove", "library.get", "settings.get", "settings.set"}) check(IsAllowedMethod(method), method);
  for (const char* method : {"", "shell.exec", "file.read", "app.openPath", "app.relaunch", "app.runAs", "window.hide ", "window.close ", "Window.Minimize", "window.setBounds", "App.Info", "__proto__"}) check(!IsAllowedMethod(method), method);
  for (const char* action : {"cancel", "hide", "quit"}) check(IsCloseResponseAction(action), action);
  for (const char* action : {"", "ask", "exit", "QUIT", "quit "}) check(!IsCloseResponseAction(action), action);

  // Automatic Companion Compatibility judgment & upgrade re-evaluation rules
  {
    const auto initial = ResolveCompatibility(std::nullopt, "1.3.0");
    check(initial.status == "unverified", "missing compatibility record resolves to unverified");

    const auto verified_raw = MergeCompatibilityObservation(
        std::nullopt, {CompatibilityObservationKind::Presented, 12, "x64", false, "", "2026-12-01"}, "1.3.0");
    check(verified_raw.has_value(), "successful presentation persists verified compatibility");
    const auto resolved_v = ResolveCompatibility(verified_raw, "1.3.0");
    check(resolved_v.status == "verified" &&
          resolved_v.conditions.find("DirectX 12") != std::string::npos &&
          resolved_v.conditions.find("x64") != std::string::npos &&
          resolved_v.conditions.find("2026-12-01") != std::string::npos,
          "verified compatibility exposes real API, arch and date");

    // Idempotent duplicate observation produces no redundant write
    check(!MergeCompatibilityObservation(
        verified_raw, {CompatibilityObservationKind::Presented, 12, "x64", false, "", "2026-12-01"}, "1.3.0").has_value(),
        "identical verified observation is idempotent");

    // Verified stays verified across app upgrades
    check(ResolveCompatibility(verified_raw, "1.4.0").status == "verified",
          "verified compatibility remains verified after companion upgrade");

    // Non-deterministic transient errors never mark unsupported
    for (const char* transient : {"privilege_mismatch", "vulkan_restart", "install_hooks", "render", ""}) {
      check(!MergeCompatibilityObservation(
          verified_raw, {CompatibilityObservationKind::DeterministicUnsupported, 0, "x64", false, transient, "2026-12-01"}, "1.3.0").has_value(),
          "transient/recoverable failure cannot overwrite compatibility as unsupported");
    }

    // Deterministic unsupported persists and resolves accurately on same version
    const auto unsup_raw = MergeCompatibilityObservation(
        std::nullopt, {CompatibilityObservationKind::DeterministicUnsupported, 0, "x86", false, "unsupported_vulkan_x86", "2026-12-01"}, "1.3.0");
    check(unsup_raw.has_value(), "deterministic 32-bit Vulkan incompatibility persists");
    const auto resolved_u = ResolveCompatibility(unsup_raw, "1.3.0");
    check(resolved_u.status == "unsupported" && resolved_u.reason.find("32 位 Vulkan") != std::string::npos,
          "deterministic unsupported shows specific reason on same version");

    // App upgrade automatically resets old unsupported back to unverified
    const auto upgraded_u = ResolveCompatibility(unsup_raw, "1.4.0");
    check(upgraded_u.status == "unverified" && upgraded_u.reason.find("新版本") != std::string::npos,
          "old unsupported verdict automatically resets to unverified on newer app version");

    // Subsequent successful presentation overrides unsupported back to verified (never locks out)
    const auto recovered = MergeCompatibilityObservation(
        unsup_raw, {CompatibilityObservationKind::Presented, 9, "x86", true, "", "2026-12-02"}, "1.3.0");
    check(recovered.has_value(), "successful presentation overrides prior unsupported");
    const auto resolved_rec = ResolveCompatibility(recovered, "1.3.0");
    check(resolved_rec.status == "verified" &&
          resolved_rec.conditions.find("DirectX 9") != std::string::npos &&
          resolved_rec.conditions.find("管理员模式") != std::string::npos,
          "recovered compatibility records D3D9 x86 and elevated mode accurately");
  }

  std::cout << checked << " policy checks, " << failed << " failures\n";
  return failed ? 1 : 0;
}
