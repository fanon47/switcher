<div align="center">

# Switcher

**Лёгкий нативный автопереключатель раскладки клавиатуры (RU ↔ EN) для Windows и macOS на C++17**

**🇷🇺 Русский** · [🇬🇧 English](README_EN.md)

[![Build Windows & macOS](https://github.com/fanon47/switcher/actions/workflows/build.yml/badge.svg)](https://github.com/fanon47/switcher/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/fanon47/switcher?label=release&color=22a559)](https://github.com/fanon47/switcher/releases)
[![Platforms](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20macOS%20Universal-0078D6)](https://github.com/fanon47/switcher/releases)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus)](0.9/switcher_0_9.cpp)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

*Умный Игровой режим (Игры + IDE) • Двойной `Shift` по умолчанию • Компактное меню в трее • Автозапуск с Windows • Встроенные звуки*

<br>

<details open>
<summary><b>🎬 Промо-демо (13 сек, проигрывается 1 раз)</b></summary>
<br>
<img src="assets/switcher_promo.webp" alt="Switcher — промо-демо автопереключения раскладки" width="340" />
</details>

</div>

---

## Что нового в v0.9

- **Точность автопереключения и паритет Windows ↔ macOS:** стабильная работа с русской буквой «ю» (`люблю`, `люди`, `ключ`, `июль`, `играю`, `знаю`, `умею`, глаголы на `-ую`), защита расширений файлов (`.tsx`, `.jsx`, `.svg`, `.xlsx`, `.tgz` и др.), URL (`https://...`), кода (`Note:`, `key:val`, `std::cout`, `dict{a}`, `C:\...`), частых EN-слов (`object`, `webcam`, `clipboard`, `abc`, `blitz`, `enzyme` и др.) и третьей раскладки.
- **Надёжный буфер обмена и выделение:** устранена гонка раскладки после перевода выделения на Windows, безопасный белый список HGLOBAL-форматов, увеличенная пауза восстановления для Electron-приложений и защита `exceptions.txt` от слов с цифрами (+ поддержка UTF-16 BOM).
- **Умный режим без ложных срабатываний:** проверка полноэкранности привязана к активному окну (без залипания `G` на втором мониторе), защита развёрнутых frameless-приложений, лаунчеры в белом списке и отсутствие лишнего опроса процессов в фоне.
- **Умный автозапуск и macOS-полировка:** уважение отключения через Диспетчер задач / удаления plist, кэш кастомных звуков и отслеживание выбранной раскладки при нескольких RU/EN источниках на macOS.
- **99 автотестов ядра:** покрывают все регрессии и запускаются в CI.

---

## Основные возможности

- **Автопереключение на лету (`S`)** — распознаёт слова, набранные в неверной раскладке, мгновенно исправляет их и синхронизирует системную раскладку окна без гонок при быстрой печати.
- **Умный режим (`Ctrl+F8`, по умолчанию)** — через событийный `SetWinEventHook` (0% нагрузки в простое) сам включает **Игровой режим (`G`)** в играх (Steam, Epic Games, Riot, GOG, Xbox, полноэкранный Direct3D) и редакторах кода из `games.txt`, а при `Alt+Tab` в браузер, Telegram или Discord возвращает автопереключение (`S`).
- **Двойной `Shift` (`2xShift`) везде** — работает и в Авто-режиме (`S`), и в Игровом режиме (`G`): переводит слово, фразу в игровом чате или выделенный текст. Защищён от `Shift + клик` и случайного `Ctrl+C` в играх при пустом буфере чата.
- **Встроенные и пользовательские звуки** — синтезированные стерео WAV-эффекты в памяти (`SND_MEMORY`, 44.1 кГц, без задержек диска) + поддержка своих файлов `switch.wav`, `on.wav`, `off.wav` и системных звуков Windows.
- **Дружелюбен к игровым мышам и античитам** — асинхронный Raw Input вместо `WH_MOUSE_LL`, без чтения памяти процессов и внедрения DLL.

---

## Быстрый старт

### Windows
1. Скачайте `Switcher-v0.9-win64.zip` (или `switcher_0_9.exe`) из раздела **[Releases](https://github.com/fanon47/switcher/releases)**.
2. Распакуйте и запустите `switcher_0_9.exe` *(если у вас работала старая версия, `0.9` заменит её автоматически)*.
3. В системном трее появится значок: 🟢 **`S`** (автопереключение) или 🟠 **`G`** (игровой режим). **Правый клик** открывает компактное меню настроек.

### macOS (Apple Silicon M1–M4 и Intel)
1. Скачайте **`Switcher-v0.9-macos-universal.zip`** из раздела **[Releases](https://github.com/fanon47/switcher/releases)** и распакуйте.
2. Перетащите **`Switcher.app`** в папку **`/Applications` («Программы»)**.
3. **Если macOS пишет «Не удаётся открыть» или «Приложение повреждено»** *(стандартный карантин Gatekeeper для неподписанных open-source сборок)* — выполните в Терминале одну команду:
   ```bash
   xattr -cr /Applications/Switcher.app
   ```
4. Запустите **`Switcher.app`**. В верхней строке меню (Menu Bar) появится значок 🟢 **`S`** / 🟠 **`G`**.
5. При первом запуске выдайте разрешение в открывшемся окне:
   **Системные настройки → Конфиденциальность и безопасность → Универсальный доступ (Accessibility)** → включите переключатель напротив **Switcher**.
   *(Перезапускать программу не нужно — она активируется сама через пару секунд.)*
6. Файлы настроек и словарей на Mac хранятся в `~/Library/Application Support/Switcher/` — открыть их можно прямо из меню: **Списки → Открыть папку настроек**.

*(На MacBook, где клавиша `F8` по умолчанию работает как медиа-кнопка, для хоткеев с `F8` зажимайте `Fn + F8`, либо пользуйтесь `2xShift` и меню в строке меню.)*

---

## Горячие клавиши

| Сочетание | Действие |
| :--- | :--- |
| **`2xShift`** *(два коротких нажатия одного и того же Shift)* | Перевести текущее слово, фразу (в Игровом режиме) или выделенный текст |
| **`F8`** | Принудительно перевести слово, фразу или выделенный текст |
| **`Shift + F8`** *(или двойной клик по иконке)* | Переключить вручную: `Авто (S)` ↔ `Игровой (G)` |
| **`Ctrl + F8`** | Включить **Умный режим** (`S` на рабочем столе, `G` в играх и IDE) |
| **`Alt + F8`** | Быстро выключить / включить звук |
| **`Ctrl + Shift + F8`** | Выйти из программы |

---

## Структура репозитория

```text
switcher/
├── .github/workflows/build.yml   # CI: автосборка Windows x64 + macOS Universal и публикация Releases
├── assets/
│   └── switcher_promo.webp       # Промо-анимация для README (1 проигрывание)
├── 0.9/                          # Актуальная Windows-версия (v0.9)
│   ├── switcher_0_9.cpp          # Исходный код (C++17, Win32 API)
│   ├── build.bat                 # Скрипт локальной сборки (MinGW-w64)
│   ├── exceptions.txt            # Словарь исключений (RU / EN)
│   ├── games.txt                 # Список игр и IDE для Умного режима
│   ├── switch.wav / on.wav / off.wav
│   └── README.md
├── macos_ver/                    # Нативная macOS-версия (Apple Silicon + Intel)
│   ├── core/                     # Кроссплатформенное ядро C++17
│   ├── macos/                    # Objective-C++ слой (CGEventTap, TIS, NSStatusBar, LaunchAgent)
│   ├── resources/                # Словари и звуки для macOS
│   ├── tests/                    # 99 модульных тестов ядра
│   ├── build_macos.sh            # Скрипт сборки Universal Binary Switcher.app
│   └── README.md                 # Инструкция по установке и правам Accessibility
├── 0.8/                          # Архив Windows-версии v0.8
├── 0.7/                          # Архив Windows-версии v0.7
├── 0.6/                          # Архив Windows-версии v0.6
├── CHANGELOG.md                  # Полная история изменений
├── LICENSE                       # Лицензия MIT
├── README.md
└── README_EN.md
```

---

## Сборка из исходников

### Windows (MinGW-w64 `g++` с C++17)
- **В один клик:** запустите [`0.9/build.bat`](0.9/build.bat) — скрипт сам найдёт `g++.exe` и соберёт статический `switcher_0_9.exe`.
- **Вручную из терминала:**
  ```powershell
  g++ -std=c++17 -O3 -s -static -mwindows -Wall -Wextra -finput-charset=UTF-8 0.9/switcher_0_9.cpp -o switcher_0_9.exe -lgdi32 -luser32 -lshell32 -ladvapi32
  ```

### macOS (Xcode Command Line Tools: `xcode-select --install`)
```bash
cd macos_ver
chmod +x build_macos.sh
./build_macos.sh        # соберёт Universal Binary dist/Switcher.app
./build_macos.sh test   # прогонит 99 модульных тестов ядра
```

---

## Конфигурация

Все файлы лежат рядом с `.exe` и подхватываются автоматически без перезапуска программы:

- **`exceptions.txt`** — слова и сокращения, которые никогда не переключаются автоматически.
- **`games.txt`** — процессы (`.exe`) и пути (игры, VS Code, PyCharm и т.д.), в которых Умный режим автоматически включает `G`. Имеет высший приоритет.
- **`settings.ini`** — создаётся автоматически и хранит выбранный режим, звук и состояние автозапуска.
- **`switch.wav`, `on.wav`, `off.wav`** — можно заменить любыми своими `.wav` для пункта *Звук → Свои (.wav)*.

---

## Примечания, безопасность и VirusTotal

- **Открытый код и чистая облачная сборка:** все релизные `.exe` компилируются напрямую на чистых серверах GitHub через [`.github/workflows/build.yml`](.github/workflows/build.yml) без сторонних модификаций.
- **Проверка через VirusTotal и SHA-256:** каждый релиз во вкладке **[Releases](https://github.com/fanon47/switcher/releases)** содержит файл `SHA256SUMS.txt` и прямую ссылку на проверку `.exe` в **[VirusTotal](https://www.virustotal.com/)**. Проверить хеш локального файла можно командой:
  ```powershell
  Get-FileHash .\switcher_0_9.exe -Algorithm SHA256
  ```
- **Окна с правами администратора (UAC):** Windows ограничивает перехват ввода обычными процессами в elevated-окнах. При необходимости запустите `switcher_0_9.exe` от имени администратора.
- **Античиты:** используются только штатные Win32 API (`WH_KEYBOARD_LL`, `Raw Input`, `SetWinEventHook`, `PROCESS_QUERY_LIMITED_INFORMATION`).

---

## История изменений и лицензия

- Полный список изменений — в **[CHANGELOG.md](CHANGELOG.md)**.
- Лицензия — **[MIT](LICENSE)**.
