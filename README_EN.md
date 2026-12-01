<p align="center">
  <img src="docs/assets/xingamemate-logo-with-text.png" alt="Xin GameMate" width="240" />
</p>

<h1 align="center">Xin GameMate</h1>

<p align="center">
  <a href="README.md">简体中文</a> · <strong>English</strong>
</p>

<p align="center">
  A lightweight in-game companion for Windows 11 gamers<br />
  Look up guides, watch videos, track notes, and ask AI with screenshots — without ever Alt-Tabbing out of your game
</p>

<p align="center">
  <a href="https://github.com/XinLinYu/xin-gamemate/releases/latest">
    <img src="https://img.shields.io/github/v/release/XinLinYu/xin-gamemate?label=Release&color=2288ff&style=flat-square" alt="Latest Release" />
  </a>
  <img src="https://img.shields.io/badge/Platform-Windows%2011%20x64-00a6ee?style=flat-square" alt="Windows 11 x64" />
  <img src="https://img.shields.io/badge/UI%20Language-Simplified%20Chinese-2dd496?style=flat-square" alt="UI Language: Simplified Chinese" />
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/License-MIT-5865f2?style=flat-square" alt="MIT License" />
  </a>
  <a href="https://github.com/XinLinYu/xin-gamemate/stargazers">
    <img src="https://img.shields.io/github/stars/XinLinYu/xin-gamemate?label=Stars&color=f59e0b&style=flat-square" alt="GitHub Stars" />
  </a>
</p>

<p align="center">
  <a href="#download--quick-start">Download</a> ·
  <a href="#features">Features</a> ·
  <a href="#more-details">Shortcuts & FAQ</a> ·
  <a href="#feedback--contributing">Contributing</a>
</p>

<p align="center">
  <img src="docs/assets/screenshots/library.jpg" alt="Xin GameMate Game Library Poster Wall" width="960" />
</p>

> [!NOTE]
> The application interface is currently in **Simplified Chinese (`简体中文`)**, while all core features — including Google, Bing, and YouTube guide search, local game imports, and customizable AI models — work seamlessly with games in any language.

---

## Why Xin GameMate?

Every gamer knows the feeling: you just want to check a side-quest guide, jot down a puzzle code, put a walkthrough video on the side, or ask AI about a tough boss — yet pressing `Alt + Tab` breaks immersion and often causes black screens, stutters, or window glitches.

**Xin GameMate** brings these everyday essentials into one clean, distraction-free **in-game companion overlay**:
- **Stays out of your way**: Tucks into a tiny corner entry icon while you play, expands on demand with one shortcut, and disappears automatically when you exit the game.
- **Play and watch side by side**: Switch to **Companion Mode** to hide the toolbar and make the window click-through so you can watch walkthrough videos while keeping full mouse control in your game.
- **Context-aware AI with screenshots**: Ask questions without repeating your progress — AI reads your per-game to-dos and notes, lets you snap clean game-only screenshots, and attaches clickable web sources.
- **100% local, free & open source**: No accounts, no telemetry, no ads, and never touches your game files or saves.

---

## Features

### 🎮 Portrait In-Game Companion: Notes, Guides & AI in One Place

Designed with a phone-style **portrait layout** docked cleanly to the right edge so the center of your screen stays unobstructed. Window sizing automatically adapts across 4K, 2K, 1080p, and ultrawide monitors. Drag any edge or corner to resize freely, **double-click the top bar to snap back to default**, and enjoy per-game memory for position, opacity, and open tabs.

In-game typing works smoothly with both built-in Windows IMEs and popular third-party CJK input methods, cleanly returning input focus to your game the moment you collapse the companion.

<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/assets/screenshots/companion-records.png" alt="In-Game Companion: Game To-Dos and Memos" />
      <br />
      <strong>📝 Per-Game To-Dos & Memos</strong>
      <br />
      <sub>Track playthrough goals, collectible checklists, and build notes. Completed tasks auto-collapse and stay synced live with the main window.</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/assets/screenshots/companion-search.png" alt="In-Game Companion: Built-in Guide Search" />
      <br />
      <strong>🌐 Built-In Guide Browser</strong>
      <br />
      <sub>Search Baidu, Bing, Google, Bilibili, YouTube, and Xiaoheihe with your game's name pre-filled. Opens desktop pages by default with a sticky one-click mobile toggle and custom page zoom.</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/assets/screenshots/companion-ai.png" alt="In-Game Companion: AI Assistant with Screenshot Q&A" />
      <br />
      <strong>✨ AI Screenshot Q&A</strong>
      <br />
      <sub>Answers with your game's notes in mind. Capture a clean game screenshot (auto-hiding the overlay) or paste with <code>Ctrl+V</code>, crop on the fly, and verify tips via clickable sources.</sub>
    </td>
  </tr>
</table>

---

### 📺 Widescreen Video & Click-Through Companion Mode

Want to keep a boss guide or farming video running while you play? Simply drag the companion wider (or toggle Mobile view anytime when reading vertically — your preference sticks across tabs and restarts). Clicking fullscreen inside video sites fills only the companion window instead of taking over your entire display.

Press `Ctrl + Alt + M` to toggle **Companion Mode** — the navigation bar and controls fade away, leaving only an ultra-thin centered top pill (keeping corner web controls unobstructed) while all mouse clicks pass straight through to your game. Sign in once inside the built-in browser and your session is shared cleanly across every game.

<p align="center">
  <img src="docs/assets/screenshots/companion-passive.jpg" alt="In-Game Companion in Widescreen Click-Through Companion Mode" width="880" />
</p>

---

### 🗂️ Clean Game Library & Per-Game Hub

- **All your games in one place**: Auto-discover installed Steam games with covers and titles in one click, or manually add any desktop game or shortcut from other platforms.
- **Fast browsing & quick actions**: Switch between a borderless poster wall and compact list view, pin your current favorites, filter by source, or press `Ctrl + K` to jump anywhere from the Command Palette.
- **Automatic compatibility tracking & offline hub**: Automatically records verified status and detected graphics APIs as you play, while letting you open any game entry offline to update to-dos, memos, and past AI conversations.

<p align="center">
  <img src="docs/assets/screenshots/game-detail.png" alt="Game Details and Per-Game Notes Workspace" width="900" />
</p>

---

### ✨ Bring Your Own AI Models, Protected Locally

Configure your own API keys for **DeepSeek, Zhipu GLM, Qwen, or Doubao**, complete with built-in model presets and one-click connectivity & web-search testing. Save multiple configurations and switch models anytime right inside the companion.

Your API keys are encrypted locally using Windows built-in data protection and are sent only to the provider you configured when you ask a question or run a test.

<p align="center">
  <img src="docs/assets/screenshots/model-configs.png" alt="AI Model Configurations" width="900" />
</p>

---

### 🎨 Light & Dark Themes, Custom Shortcuts & Seamless Updates

- **Independent native-synced themes**: Dark mode by default, plus Light and Follow System — configurable separately for the main window and the in-game companion, with native window borders and in-game IME candidate panels synced in real time.
- **Record your own hotkeys**: Customize every global shortcut with real-time conflict detection.
- **Quiet auto-updates**: Checks for new official releases on launch, verifies integrity in the background, and lets you upgrade in place while keeping every game entry, note, and setting intact.

<p align="center">
  <img src="docs/assets/screenshots/settings.png" alt="Settings: Themes and Global Shortcuts" width="900" />
</p>

---

## Download & Quick Start

Download the latest release (**`v1.3.0`**) from the [**GitHub Releases page**](https://github.com/XinLinYu/xin-gamemate/releases/latest):

| Package | Filename | Best For |
| :--- | :--- | :--- |
| **Standard Installer (Recommended)** | `XinGameMate-Setup-1.3.0-x64.exe` | Most players: installs to your user folder **without admin privileges**, creates shortcuts, and supports automatic in-place upgrades |
| **Portable Archive** | `XinGameMate-1.3.0-portable-x64.zip` | Players who prefer a standalone zip: extract anywhere and run, sharing the same local profile |

> [!TIP]
> **Windows SmartScreen Notice**  
> Because Xin GameMate is an independent open-source project without a paid code-signing certificate, Windows may show a *"Windows protected your PC"* prompt on first launch. You can verify the download against `SHA256SUMS.txt` on the Releases page, then click **More info → Run anyway** to continue.

### System Requirements

- **OS**: Windows 11 (64-bit, version 21H2 or newer)
- **Runtime**: Self-contained — no extra runtimes or external browsers required
- **Supported Games**: Most 64-bit and 32-bit DirectX 9, DirectX 11, DirectX 12, OpenGL, and 64-bit Vulkan games *(self-contained with no separate helper install; games with strict kernel anti-cheat or 32-bit Vulkan may not display the overlay)*

### Quick Start in 4 Steps

1. **Install & Launch**: Run the installer (or extract the portable zip) and follow the brief 4-step interactive onboarding.
2. **Add Your Games**: Click **Add Game** in the bottom dock to scan your Steam library in one click or add any local game.
3. **Set Up AI (Optional)**: Open **Model Config** in the bottom dock, add your API key, and mark it as default to enable in-game AI & screenshot Q&A.
4. **Launch & Summon**: Start any imported game as usual, then click the corner entry icon or press `Ctrl + Alt + 0` to open your companion.

---

## More Details

<details>
<summary><strong>⌨️ Default Shortcuts (All customizable in Settings)</strong></summary>

<br />

| Shortcut / Gesture | Action |
| :--- | :--- |
| `Ctrl + Alt + 0` | Show or collapse the in-game companion window |
| `Ctrl + Alt + M` | Toggle between Interaction Mode and Companion Mode (click-through) |
| `Ctrl + K` | Open the Command Palette in the main window |
| `Ctrl + V` | Paste a clipboard screenshot into the AI input box |
| `Ctrl + Scroll` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | Adjust or reset guide page zoom |
| **Double-click top drag bar** | Reset companion back to its default portrait size and right-edge position |

</details>

<details>
<summary><strong>🔒 Privacy & Local Data</strong></summary>

<br />

- **Local-first storage**: Your game library, to-dos, memos, guide tabs, AI history, screenshots, and preferences stay strictly on your PC. There are no cloud accounts and zero telemetry.
- **OS-encrypted API keys**: Model credentials are protected with Windows native encryption and are only sent to your chosen AI provider when you ask a question or test a connection.
- **Zero game tampering**: Xin GameMate never modifies, replaces, or reads your game installation files or save data.
- **Safe uninstalls**: Uninstalling keeps your personal data intact by default so reinstalling restores everything; you can opt in to wipe local data during uninstall if desired.

</details>

<details>
<summary><strong>❓ Frequently Asked Questions</strong></summary>

<br />

**Q: Why doesn't the overlay show up when my game or Steam was launched by a game booster or as Administrator?**  
A: For safety, Xin GameMate runs with standard user privileges by default, so Windows prevents it from attaching to elevated processes. When an elevated game or Steam client is detected, Xin GameMate alerts you automatically:
- **Recommended**: Restart Steam or the game with normal privileges (supports all DirectX 9, DirectX 11, DirectX 12, OpenGL, and Vulkan games).
- **On-demand Elevation**: If your game or booster requires administrator rights, click **Restart as Administrator** in the top banner or under *Settings → Privileges* for a temporary elevated session (works with elevated DX9/DX11/DX12/OpenGL games; elevated Vulkan games still require normal privileges due to OS security boundaries). Once you fully quit the app, normal privileges are automatically restored on next launch.

**Q: Why didn't the overlay appear on my very first launch of a Vulkan game?**  
A: To avoid interfering with unrelated apps, Xin GameMate only activates Vulkan support for imported games after confirming them. On first launch, Xin GameMate shows a subtle system tray notice once registration finishes — simply close and reopen that Vulkan game once to enable the overlay.

**Q: How do I reopen the main window after closing it to the tray?**  
A: Double-click the Xin GameMate icon in your Windows system tray (bottom-right corner), or right-click it to quit completely. You can customize the close button behavior anytime in Settings.

**Q: Will upgrading or changing install folders erase my notes or AI chats?**  
A: No. Your personal data is stored separately from the program folder, so in-place upgrades and reinstalls always keep your library, notes, AI history, and model configs intact.

**Q: How do I find logs when reporting a bug?**  
A: Open **Settings → About** and click **Open Log Folder**, then share the relevant details on [GitHub Issues](https://github.com/XinLinYu/xin-gamemate/issues).

</details>

---

## Feedback & Contributing

Xin GameMate is an actively maintained open-source project, and contributions of all kinds are welcome:

- 💡 **Issues & Ideas**: Found a bug, game compatibility quirk, or have a feature suggestion? Open an issue on [GitHub Issues](https://github.com/XinLinYu/xin-gamemate/issues).
- 🤝 **Pull Requests**: PRs are always welcome! Check out [GLOSSARY.md](GLOSSARY.md) and the [docs/](docs/) folder to align with product terminology and architecture.
- ⭐ **Show Support**: If Xin GameMate makes your gaming sessions smoother, consider giving the repo a **Star**!

<details>
<summary><strong>🛠️ Build from Source (For Developers)</strong></summary>

<br />

- **Prerequisites**: Windows 11 x64, Visual Studio 2022 (with C++ Desktop Development & CMake tools), PowerShell 7+, and Node.js 24+.
- **Fetch dependencies, build, and run tests**:

```powershell
git clone https://github.com/XinLinYu/xin-gamemate.git
cd xin-gamemate
pwsh -File scripts/build.ps1
```

The built application will be staged at `out/build/windows-x64/app/Release/XinGameMate.exe`. For engineering architecture, CEF media build steps, and ADRs, see [docs/ENGINEERING-FOUNDATION.md](docs/ENGINEERING-FOUNDATION.md), [docs/UI-DESIGN.md](docs/UI-DESIGN.md), and [docs/adr/](docs/adr/).

</details>

---

## License

Xin GameMate is released under the [**MIT License**](LICENSE).

Third-party open-source notices are bundled with every release and can be viewed anytime inside the app under **Settings → About → Open Source Licenses**.
