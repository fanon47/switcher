<div align="center">

# Switcher

**Lightweight native C++17 keyboard layout auto-switcher (RU ↔ EN) for Windows & macOS**

[🇷🇺 Русский](README.md) · **🇬🇧 English**

[![Build Windows & macOS](https://github.com/fanon47/switcher/actions/workflows/build.yml/badge.svg)](https://github.com/fanon47/switcher/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/fanon47/switcher?label=release&color=22a559)](https://github.com/fanon47/switcher/releases)
[![Platforms](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20macOS%20Universal-0078D6)](https://github.com/fanon47/switcher/releases)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus)](0.9/switcher_0_9.cpp)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

*Smart Game Mode (Games + IDEs) • Built-in Double `Shift` • Compact Tray Menu • Windows Autostart • Synthesized Audio*

<br>

<details open>
<summary><b>🎬 Promo Demo (13s, plays once)</b></summary>
<br>
<img src="assets/switcher_promo.webp" alt="Switcher layout auto-switching promo demo" width="340" />
</details>

</div>

---

## What's New in v0.9

- **Auto-Switch Accuracy & Windows/macOS Parity:** reliable handling of Russian «ю» (`люблю`, `люди`, `ключ`, `июль`, `играю`, `знаю`, `умею`, `-ую` verbs), file extensions (`.tsx`, `.jsx`, `.svg`, `.xlsx`, `.tgz`, etc.), URLs (`https://...`), code punctuation (`Note:`, `key:val`, `std::cout`, `dict{a}`, `C:\...`), common EN words (`object`, `webcam`, `clipboard`, `abc`, `blitz`, `enzyme`, etc.), and third keyboard layouts.
- **Safer Clipboard, Selection & Dictionaries:** fixed Windows selection layout-lag race, safe HGLOBAL clipboard format allowlist, longer paste restore delay for Electron apps, digit-containing words no longer corrupt `exceptions.txt`, and UTF-16 BOM support added.
- **Reliable Smart Mode:** full-screen D3D checks bound to the active window (no stuck `G` on multi-monitor / Alt+Tab to Obsidian/Spotify/Far), maximized frameless apps protected from Borderless Fullscreen false positives, game launchers whitelisted, and redundant background polling removed.
- **Autostart & macOS Polish:** respects Windows Task Manager disabling and macOS plist removal, caches custom `.wav` players, and tracks active layout among multiple RU/EN input sources.
- **99 Core Unit Tests:** cover all regressions and run automatically in CI.

---

## Key Features

- **Live Auto-Switching (`S`)** — detects words typed in the wrong layout, fixes them immediately, and keeps the target window's keyboard layout synchronized even during fast typing.
- **Smart Mode (`Ctrl+F8`, default)** — event-driven `SetWinEventHook` (0% idle CPU) automatically enables **Game Mode (`G`)** in games (Steam, Epic Games, Riot, GOG, Xbox, exclusive Direct3D) and IDEs listed in `games.txt`, then switches back to Auto Mode (`S`) on `Alt+Tab` to browsers, messengers, or desktop apps.
- **Double `Shift` (`2xShift`) Everywhere** — converts the current word, full in-game chat phrase, or selected text in both Auto (`S`) and Game (`G`) modes, with protection against `Shift + Click` and stray `Ctrl+C` presses while gaming.
- **Zero-Latency Audio** — synthesized stereo WAV effects played directly from RAM (`SND_MEMORY`, 44.1 kHz) plus custom `switch.wav` / `on.wav` / `off.wav` and Windows sound modes.
- **Gaming & Anti-Cheat Friendly** — uses asynchronous Raw Input instead of `WH_MOUSE_LL`, never injects DLLs, and never reads game process memory.

---

## Quick Start

### Windows
1. Download `Switcher-v0.9-win64.zip` (or `switcher_0_9.exe`) from **[Releases](https://github.com/fanon47/switcher/releases)**.
2. Extract and run `switcher_0_9.exe`.
3. Look for the tray icon: 🟢 **`S`** (Auto-switch) or 🟠 **`G`** (Game Mode). **Right-click** to configure modes, audio, lists, and autostart.

### macOS (Apple Silicon M1–M4 & Intel)
1. Download **`Switcher-v0.9-macos-universal.zip`** from **[Releases](https://github.com/fanon47/switcher/releases)** and unzip it.
2. Move **`Switcher.app`** into **`/Applications`**.
3. **If macOS shows a Gatekeeper warning** *(unsigned open-source app downloaded from the web)*, remove the quarantine attribute once in Terminal:
   ```bash
   xattr -cr /Applications/Switcher.app
   ```
4. Launch **`Switcher.app`**. The 🟢 **`S`** / 🟠 **`G`** badge will appear in the top Menu Bar.
5. On first launch, grant permission in **System Settings → Privacy & Security → Accessibility** → enable **Switcher** *(activates automatically without restarting)*.
6. Config files on macOS are stored in `~/Library/Application Support/Switcher/` (accessible via **Списки → Открыть папку настроек**).

---

## Hotkeys

| Shortcut | Action |
| :--- | :--- |
| **`2xShift`** *(double-tap the same Shift key)* | Convert current word, full phrase (in Game Mode), or selected text |
| **`F8`** | Force-convert word, phrase, or selection |
| **`Shift + F8`** *(or double-click tray icon)* | Toggle manually: `Auto (S)` ↔ `Game (G)` |
| **`Ctrl + F8`** | Enable **Smart Mode** (`S` on desktop, `G` in games & IDEs) |
| **`Alt + F8`** | Mute / unmute sound |
| **`Ctrl + Shift + F8`** | Exit Switcher |

---

## Building from Source

### Windows (MinGW-w64 `g++` with C++17)
- **One-click:** run [`0.9/build.bat`](0.9/build.bat)
- **CLI:**
  ```powershell
  g++ -std=c++17 -O3 -s -static -mwindows -Wall -Wextra -finput-charset=UTF-8 0.9/switcher_0_9.cpp -o switcher_0_9.exe -lgdi32 -luser32 -lshell32 -ladvapi32
  ```

### macOS (Xcode Command Line Tools: `xcode-select --install`)
```bash
cd macos_ver
chmod +x build_macos.sh
./build_macos.sh        # builds Universal Binary dist/Switcher.app
./build_macos.sh test   # runs 99 core unit tests
```

---

## Security & VirusTotal Verification

Because Switcher uses a standard Windows low-level keyboard hook (`WH_KEYBOARD_LL`) to detect layout typos, some heuristic antivirus scanners may flag unsigned open-source `.exe` binaries.

- **100% Open Source & Reproducible:** every release binary is compiled directly on GitHub's clean Windows runner via [`.github/workflows/build.yml`](.github/workflows/build.yml).
- **SHA-256 & VirusTotal:** every GitHub Release includes `SHA256SUMS.txt` and a direct **[VirusTotal](https://www.virustotal.com/)** verification link for the published `.exe`. You can also verify the hash locally:
  ```powershell
  Get-FileHash .\switcher_0_9.exe -Algorithm SHA256
  ```
- **UAC / Elevated Windows:** Windows blocks keyboard hooks from non-elevated processes inside admin windows; run `switcher_0_9.exe` as Administrator if needed.

---

## Changelog & License

- Full release history: **[CHANGELOG.md](CHANGELOG.md)**
- Licensed under the **[MIT License](LICENSE)**
