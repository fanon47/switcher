# Switcher 0.8 для macOS

Нативная версия **Switcher 0.8** под macOS (Apple Silicon `arm64` + Intel `x86_64`), построенная на едином C++17-ядре с Windows-версией `0.8` и нативном системном слое Objective-C++ (`Cocoa`, `CoreGraphics`, `Carbon`, `AVFoundation`).

---

## Что реализовано (1-в-1 с Windows 0.8 + фишки macOS)

- **Единое ядро C++17 (`core/`):** тот же алгоритм распознавания раскладки, очищенные таблицы биграмм/триграмм и коротких слов, буферы слова и фразы, синтез WAV (44.1 кГц, 16 бит). Покрыто 47 автотестами (`tests/core_tests.cpp`).
- **Обе русские раскладки Mac:** динамически считывает установленные в системе раскладки через `UCKeyTranslate` — работает как с **«Русская — ПК»**, так и со стандартной **«Русская (Apple)»** (включая `ё` на ANSI/ISO клавиатурах).
- **Двойной `Shift` (`2xShift`) по умолчанию:** работает и в Авто-режиме (`S`), и в Игровом режиме (`G`), не реагирует на `Shift + клик`, кросс-нажатие `LShift + RShift` и не отправляет холостой `Cmd + C` в играх при пустом буфере чата.
- **Компактное меню в строке меню (`NSStatusBar`):**
  - `Умный режим` (`⌃F8`), `Авто (S)` (`⇧F8`), `Игровой (G)` (`⇧F8`)
  - Подменю **`Звук ▸`** (`Выкл ⌥F8`, `Встроенный`, `Только режимы`, `Свои (.wav)`, `macOS`)
  - Подменю **`Списки ▸`** (`Исключения`, `Игры и IDE`, `Открыть папку настроек`)
  - Галочка **`Автозапуск с macOS`** (через `~/Library/LaunchAgents/com.fanon47.switcher.plist`, включается автоматически при первом старте)
  - `Выход` (`⌃⇧F8`)
- **Умный режим (Игры + IDE):** через `NSWorkspace` (0% нагрузки в простое) автоматически включает `G` в VS Code (`com.microsoft.VSCode`), PyCharm (`com.jetbrains.pycharm`), играх из App Store (`LSApplicationCategoryType = *games*`), Steam, Epic Games, Wine/CrossOver/Whisky и любых приложениях из `games.txt`.
- **Защита паролей из коробки:** использует системный `IsSecureEventInputEnabled()` — в полях паролей, Keychain и `sudo` в Терминале перехват автоматически отключается.
- **Удобная выдача прав Accessibility:** при первом запуске подсказывает, как включить доступ в *Системных настройках*, и подхватывает разрешение на лету без перезапуска.

---

## Структура папки `macos_ver`

```text
macos_ver/
├── core/
│   ├── switcher_core.h       # Кроссплатформенное ядро C++17 (интерфейс)
│   └── switcher_core.cpp     # Реализация анализатора, буферов, словарей и WAV
├── macos/
│   ├── main_macos.mm         # Нативный слой macOS (CGEventTap, TIS, Menu Bar, LaunchAgent)
│   └── Info.plist            # Манифест Switcher.app (LSUIElement = true, без иконки в Dock)
├── resources/
│   ├── exceptions.txt        # Стартовый словарь исключений
│   ├── games.txt             # Стартовый список игр и IDE (VS Code, PyCharm и др.)
│   ├── switch.wav / on.wav / off.wav
├── tests/
│   └── core_tests.cpp        # 47 модульных тестов ядра (собираются на Windows и macOS)
├── build_macos.sh            # Скрипт сборки Universal Binary Switcher.app + архива .zip
└── README.md
```

---

## Сборка и запуск на macOS

На Mac должны быть установлены стандартные инструменты командной строки (`xcode-select --install`).

1. Откройте **Терминал** в папке `macos_ver` и запустите сборку:
   ```bash
   chmod +x build_macos.sh
   ./build_macos.sh
   ```
   *(Для прогона модульных тестов ядра: `./build_macos.sh test`)*

2. Скрипт соберёт готовое приложение **`dist/Switcher.app`** (Universal Binary `arm64 + x86_64`), подпишет его локальной ad-hoc подписью `codesign` (чтобы macOS сохраняла выданное разрешение Accessibility) и упакует архив `Switcher-macos-universal.zip`.

3. Перенесите **`dist/Switcher.app`** в папку **`/Applications` («Программы»)** и запустите.

4. При первом запуске выдайте разрешение в открывшемся окне:
   *Системные настройки → Конфиденциальность и безопасность → Универсальный доступ (Accessibility)* → включите переключатель напротив **Switcher**.

---

## Где хранятся настройки на Mac

Все пользовательские файлы создаются в стандартной папке:
`~/Library/Application Support/Switcher/`
- `exceptions.txt` — словарь исключений
- `games.txt` — список bundle ID / имён игр и IDE (узнать bundle ID любого приложения: `osascript -e 'id of app "Visual Studio Code"'`)
- `settings.ini` — сохранённые настройки режима и звука
- `switch.wav`, `on.wav`, `off.wav` — звуки для режима *«Свои (.wav)»*

Открыть эту папку можно прямо из иконки в строке меню: **Списки → Открыть папку настроек**.
