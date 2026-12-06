<div align="center">

# Switcher

**Lightweight native C++17 keyboard layout auto-switcher (RU ↔ EN) for Windows & macOS**

[🇷🇺 Русский](README.md) · **🇬🇧 English**

[![Build Windows & macOS](https://github.com/fanon47/switcher/actions/workflows/build.yml/badge.svg)](https://github.com/fanon47/switcher/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/fanon47/switcher?label=release&color=22a559)](https://github.com/fanon47/switcher/releases)
[![Platforms](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20macOS%20Universal-0078D6)](https://github.com/fanon47/switcher/releases)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus)](0.8/switcher_0_8.cpp)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

*Smart Game Mode (Games + IDEs) • Built-in Double `Shift` • Compact Tray Menu • Windows Autostart • Synthesized Audio*

</div>

---

## What's New in v0.8

- **Compact Tray Menu:** streamlined menu with `Звук ▸` (Sound) and `Списки ▸` (Lists) submenus and right-aligned hotkeys.
- **Windows Autostart:** automatically registers in `HKCU\...\Run` on first launch and can be toggled in one click from the tray menu (no admin rights required).
- **Double `Shift` (`2xShift`) Always On:** built-in default across both Auto and Game modes.
- **IDE & `games.txt` Priority:** user rules in `games.txt` now override the built-in whitelist; `code.exe` (VS Code) and `pycharm64.exe` (PyCharm) are included by default.
- **Seamless Version Upgrade:** launching `switcher_0_8.exe` gracefully closes any running older instance (`0.7` / `0.6`) and takes over the tray icon.

---

## Key Features

- **Live Auto-Switching (`S`)** — detects words typed in the wrong layout, fixes them immediately, and keeps the target window's keyboard layout synchronized even during fast typing.
- **Smart Mode (`Ctrl+F8`, default)** — event-driven `SetWinEventHook` (0% idle CPU) automatically enables **Game Mode (`G`)** in games (Steam, Epic Games, Riot, GOG, Xbox, exclusive Direct3D) and IDEs listed in `games.txt`, then switches back to Auto Mode (`S`) on `Alt+Tab` to browsers, messengers, or desktop apps.
- **Double `Shift` (`2xShift`) Everywhere** — converts the current word, full in-game chat phrase, or selected text in both Auto (`S`) and Game (`G`) modes, with protection against `Shift + Click` and stray `Ctrl+C` presses while gaming.
- **Zero-Latency Audio** — synthesized stereo WAV effects played directly from RAM (`SND_MEMORY`, 44.1 kHz) plus custom `switch.wav` / `on.wav` / `off.wav` and Windows sound modes.
- **Gaming & Anti-Cheat Friendly** — uses asynchronous Raw Input instead of `WH_MOUSE_LL`, never injects DLLs, and never reads game process memory.

---

## Quick Start

1. Download the latest archive from **[Releases](https://github.com/fanon47/switcher/releases)** (or build from source below).
2. Extract and run `switcher_0_8.exe`.
3. Look for the tray icon:
   - 🟢 **`S`** — Auto-switch active
   - 🟠 **`G`** — Game Mode active
4. **Right-click** the tray icon to configure modes, audio, lists, and autostart.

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

Requires **MinGW-w64 (`g++` with C++17)**.

- **One-click:** run [`0.8/build.bat`](0.8/build.bat)
- **CLI:**
  ```powershell
  g++ -std=c++17 -O3 -s -static -mwindows -Wall -Wextra -finput-charset=UTF-8 0.8/switcher_0_8.cpp -o switcher_0_8.exe -lgdi32 -luser32 -lshell32 -ladvapi32
  ```

---

## Security & VirusTotal Verification

Because Switcher uses a standard Windows low-level keyboard hook (`WH_KEYBOARD_LL`) to detect layout typos, some heuristic antivirus scanners may flag unsigned open-source `.exe` binaries.

- **100% Open Source & Reproducible:** every release binary is compiled directly on GitHub's clean Windows runner via [`.github/workflows/build.yml`](.github/workflows/build.yml).
- **SHA-256 & VirusTotal:** every GitHub Release includes `SHA256SUMS.txt` and a direct **[VirusTotal](https://www.virustotal.com/)** verification link for the published `.exe`. You can also verify the hash locally:
  ```powershell
  Get-FileHash .\switcher_0_8.exe -Algorithm SHA256
  ```
- **UAC / Elevated Windows:** Windows blocks keyboard hooks from non-elevated processes inside admin windows; run `switcher_0_8.exe` as Administrator if needed.

---

## Changelog & License

- Full release history: **[CHANGELOG.md](CHANGELOG.md)**
- Licensed under the **[MIT License](LICENSE)**
