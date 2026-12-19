#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <string>
#include <unordered_set>
#include <vector>

// === КОНСТАНТЫ И СООБЩЕНИЯ ===
#ifndef INPUTLANGCHANGE_FORWARD
#define INPUTLANGCHANGE_FORWARD 0x0002
#endif

#ifndef QUNS_RUNNING_D3D_FULL_SCREEN
#define QUNS_RUNNING_D3D_FULL_SCREEN 3
#endif

#define WM_TRAYICON          (WM_USER + 1)
#define WM_UPDATE_TRAY       (WM_USER + 2)
#define WM_PLAY_SOUND        (WM_USER + 3)
#define WM_CHECK_FILES       (WM_USER + 4)
#define WM_DO_REPLACE        (WM_USER + 5)
#define WM_FOREGROUND_CHECK  (WM_USER + 6)
#define WM_RESET_BUFFERS     (WM_USER + 7)
#define WM_SELECTION_DONE    (WM_USER + 8)

#define ID_TRAY_MODE_SMART   1001
#define ID_TRAY_MODE_AUTO    1002
#define ID_TRAY_MODE_GAME    1003
#define ID_TRAY_AUTOSTART    1004
#define ID_TRAY_SND_OFF      1010
#define ID_TRAY_SND_BUILTIN  1011
#define ID_TRAY_SND_MODEONLY 1012
#define ID_TRAY_SND_CUSTOM   1013
#define ID_TRAY_SND_WIN      1014
#define ID_TRAY_OPEN_EXC     1020
#define ID_TRAY_OPEN_GAMES   1021
#define ID_TRAY_EXIT         1030

#define TIMER_WATCHDOG_ID    1

constexpr DWORD SND_FLAG_FILE_ASYNC   = 0x00020003; // SND_FILENAME | SND_ASYNC | SND_NODEFAULT
constexpr DWORD SND_FLAG_MEM_ASYNC    = 0x00000007; // SND_MEMORY   | SND_ASYNC | SND_NODEFAULT
constexpr WORD  PRIMARY_LANG_RU       = 0x19;       // LANG_RUSSIAN
constexpr WORD  PRIMARY_LANG_EN       = 0x09;       // LANG_ENGLISH
constexpr DWORD SCAN_CODE_SPACE       = 57;
constexpr size_t MAX_SENTENCE_LEN     = 256;

enum WorkMode {
    WORK_MODE_SMART = 0, // Автоматически: S на рабочем столе, G в играх
    WORK_MODE_AUTO  = 1, // Всегда Автопереключение (S)
    WORK_MODE_GAME  = 2  // Всегда Игровой режим (G)
};

enum class ActiveLayout : int {
    En    = 0,
    Ru    = 1,
    Other = 2
};

// === ПУТИ, НАСТРОЙКИ И ЗВУК ===
std::wstring g_exe_path;
std::wstring g_exe_dir;
std::wstring g_win_media_dir;
std::wstring g_exc_path;
std::wstring g_games_path;
std::wstring g_ini_path;

std::wstring g_win_snd_switch;
std::wstring g_win_snd_on;
std::wstring g_win_snd_off;
std::wstring g_cust_snd_switch;
std::wstring g_cust_snd_on;
std::wstring g_cust_snd_off;

std::vector<uint8_t> g_mem_snd_switch;
std::vector<uint8_t> g_mem_snd_on;
std::vector<uint8_t> g_mem_snd_off;

std::atomic<int>  g_sound_mode(1);             // 0=Off, 1=Built-in, 2=ModeOnly, 3=Custom WAV, 4=Windows Media
std::atomic<int>  g_last_active_sound_mode(1);
std::atomic<int>  g_work_mode(WORK_MODE_SMART);
std::atomic<bool> g_is_game_window_active(false);

typedef BOOL(WINAPI* PlaySoundW_t)(LPCWSTR, HMODULE, DWORD);
typedef HRESULT(WINAPI* SHQueryUserNotificationState_t)(int*);

PlaySoundW_t fnPlaySoundW = nullptr;
SHQueryUserNotificationState_t fnSHQueryUserNotificationState = nullptr;

// === СИНТЕЗ ЧИСТЫХ СТЕРЕО WAV-ЗВУКОВ В ПАМЯТИ ===
struct ToneSeg {
    double freq_start;
    double freq_end;
    int duration_ms;
    double volume; // 0.0 .. 1.0
};

std::vector<uint8_t> synthesize_wav(const std::vector<ToneSeg>& segs) {
    constexpr uint32_t SAMPLE_RATE = 44100;
    constexpr uint16_t CHANNELS = 2;
    constexpr uint16_t BITS = 16;
    constexpr double TWO_PI = 6.28318530717958647692;

    std::vector<int16_t> pcm;
    double phase = 0.0;

    for (const auto& seg : segs) {
        int total_frames = (static_cast<int>(SAMPLE_RATE) * seg.duration_ms) / 1000;
        if (total_frames <= 0) continue;
        int attack_frames = (std::min)(total_frames / 5, static_cast<int>(SAMPLE_RATE * 0.006));
        if (attack_frames < 1) attack_frames = 1;

        for (int i = 0; i < total_frames; ++i) {
            double t = static_cast<double>(i) / static_cast<double>(total_frames);
            double freq = seg.freq_start + (seg.freq_end - seg.freq_start) * t;

            double env = 1.0;
            if (i < attack_frames) {
                env = static_cast<double>(i) / static_cast<double>(attack_frames);
            } else {
                double decay_t = static_cast<double>(i - attack_frames) / static_cast<double>(total_frames - attack_frames);
                env = std::exp(-3.4 * decay_t) * (1.0 - decay_t * 0.85);
            }

            double sample = (std::sin(phase) * 0.82 + std::sin(phase * 2.0) * 0.18) * env * seg.volume;
            phase += TWO_PI * freq / static_cast<double>(SAMPLE_RATE);
            if (phase > TWO_PI * 1024.0) phase -= TWO_PI * 1024.0;

            int val = static_cast<int>(sample * 32000.0);
            if (val > 32767) val = 32767;
            if (val < -32768) val = -32768;
            int16_t s16 = static_cast<int16_t>(val);
            pcm.push_back(s16);
            pcm.push_back(s16);
        }
    }

    uint32_t data_bytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    uint32_t riff_size  = 36 + data_bytes;
    uint32_t byte_rate  = SAMPLE_RATE * CHANNELS * (BITS / 8);
    uint16_t block_align = CHANNELS * (BITS / 8);
    uint32_t fmt_size   = 16;
    uint16_t audio_fmt  = 1;

    std::vector<uint8_t> wav(static_cast<size_t>(44) + static_cast<size_t>(data_bytes));
    uint8_t* p = wav.data();
    std::memcpy(p + 0,  "RIFF", 4);
    std::memcpy(p + 4,  &riff_size, 4);
    std::memcpy(p + 8,  "WAVE", 4);
    std::memcpy(p + 12, "fmt ", 4);
    std::memcpy(p + 16, &fmt_size, 4);
    std::memcpy(p + 20, &audio_fmt, 2);
    std::memcpy(p + 22, &CHANNELS, 2);
    std::memcpy(p + 24, &SAMPLE_RATE, 4);
    std::memcpy(p + 28, &byte_rate, 4);
    std::memcpy(p + 32, &block_align, 2);
    std::memcpy(p + 34, &BITS, 2);
    std::memcpy(p + 36, "data", 4);
    std::memcpy(p + 40, &data_bytes, 4);
    if (data_bytes > 0) {
        std::memcpy(p + 44, pcm.data(), data_bytes);
    }
    return wav;
}

void write_wav_if_missing(const std::wstring& path, const std::vector<uint8_t>& data) {
    if (data.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > 44) return;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, NULL);
        CloseHandle(h);
    }
}

void init_paths() {
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD len = GetModuleFileNameW(NULL, buf, MAX_PATH * 2);
    if (len > 0 && len < MAX_PATH * 2) {
        g_exe_path.assign(buf, len);
        size_t pos = g_exe_path.find_last_of(L"\\/");
        g_exe_dir = (pos != std::wstring::npos) ? g_exe_path.substr(0, pos + 1) : L"";
    }
    g_exc_path        = g_exe_dir + L"exceptions.txt";
    g_games_path      = g_exe_dir + L"games.txt";
    g_ini_path        = g_exe_dir + L"settings.ini";
    g_cust_snd_switch = g_exe_dir + L"switch.wav";
    g_cust_snd_on     = g_exe_dir + L"on.wav";
    g_cust_snd_off    = g_exe_dir + L"off.wav";

    wchar_t winDir[MAX_PATH] = {0};
    UINT wlen = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (wlen > 0 && wlen < MAX_PATH) {
        g_win_media_dir = std::wstring(winDir, wlen) + L"\\Media\\";
    } else {
        g_win_media_dir = L"C:\\Windows\\Media\\";
    }
    g_win_snd_switch = g_win_media_dir + L"Windows Balloon.wav";
    g_win_snd_on     = g_win_media_dir + L"Speech On.wav";
    g_win_snd_off    = g_win_media_dir + L"Speech Off.wav";
}

// === АВТОЗАПУСК WINDOWS (HKCU\Software\Microsoft\Windows\CurrentVersion\Run) ===
static const wchar_t* AUTOSTART_REG_KEY      = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* AUTOSTART_APPROVED_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
static const wchar_t* AUTOSTART_VAL_NAME     = L"Switcher";

bool is_autostart_disabled_in_task_manager() {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_APPROVED_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    BYTE data[32] = {0};
    DWORD sz = sizeof(data);
    DWORD type = 0;
    LONG res = RegQueryValueExW(hKey, AUTOSTART_VAL_NAME, NULL, &type, data, &sz);
    RegCloseKey(hKey);
    // В Windows StartupApproved: первый байт 0x02 / 0x06 — включено; 0x03 / 0x01 / нечётный — отключено в Диспетчере задач
    if (res == ERROR_SUCCESS && type == REG_BINARY && sz >= 1) {
        return (data[0] != 0x02 && data[0] != 0x06 && data[0] != 0x00);
    }
    return false;
}

void clear_task_manager_disabled_flag() {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_APPROVED_KEY, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, AUTOSTART_VAL_NAME);
        RegCloseKey(hKey);
    }
}

bool is_autostart_enabled() {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_REG_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t val[MAX_PATH * 2] = {0};
    DWORD sz = sizeof(val);
    DWORD type = 0;
    LONG res = RegQueryValueExW(hKey, AUTOSTART_VAL_NAME, NULL, &type, reinterpret_cast<LPBYTE>(val), &sz);
    RegCloseKey(hKey);
    if (!(res == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && val[0] != L'\0')) {
        return false;
    }
    return !is_autostart_disabled_in_task_manager();
}

bool set_autostart_enabled(bool enable) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_REG_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + g_exe_path + L"\"";
        DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        res = RegSetValueExW(hKey, AUTOSTART_VAL_NAME, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), bytes);
        if (res == ERROR_SUCCESS) {
            clear_task_manager_disabled_flag();
        }
    } else {
        res = RegDeleteValueW(hKey, AUTOSTART_VAL_NAME);
        if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return (res == ERROR_SUCCESS);
}

void init_autostart_on_startup() {
    int configured = GetPrivateProfileIntW(L"Switcher", L"AutostartConfigured", 0, g_ini_path.c_str());
    int want_auto  = GetPrivateProfileIntW(L"Switcher", L"AutostartEnabled", 1, g_ini_path.c_str());
    if (configured == 0) {
        // При первом запуске автоматически прописываем автозапуск; сохраняем флаг только при успехе
        if (set_autostart_enabled(true)) {
            WritePrivateProfileStringW(L"Switcher", L"AutostartConfigured", L"1", g_ini_path.c_str());
            WritePrivateProfileStringW(L"Switcher", L"AutostartEnabled", L"1", g_ini_path.c_str());
        }
    } else if (want_auto != 0) {
        // Если пользователь отключил автозапуск через Диспетчер задач или удалил ключ реестра —
        // уважаем его выбор и не включаем обратно молча.
        if (!is_autostart_enabled()) {
            WritePrivateProfileStringW(L"Switcher", L"AutostartEnabled", L"0", g_ini_path.c_str());
        } else {
            // Актуализируем путь к текущему .exe (если папку перенесли или обновили версию)
            set_autostart_enabled(true);
        }
    }
}

void load_settings() {
    int wm = GetPrivateProfileIntW(L"Switcher", L"WorkMode", WORK_MODE_SMART, g_ini_path.c_str());
    if (wm < 0 || wm > 2) wm = WORK_MODE_SMART;
    g_work_mode.store(wm, std::memory_order_relaxed);

    int sm = GetPrivateProfileIntW(L"Switcher", L"SoundMode", 1, g_ini_path.c_str());
    if (sm < 0 || sm > 4) sm = 1;
    g_sound_mode.store(sm, std::memory_order_relaxed);

    int lasm = GetPrivateProfileIntW(L"Switcher", L"LastActiveSoundMode", 1, g_ini_path.c_str());
    if (lasm < 1 || lasm > 4) lasm = 1;
    g_last_active_sound_mode.store(lasm, std::memory_order_relaxed);
}

void save_settings() {
    wchar_t num[16];
    wsprintfW(num, L"%d", g_work_mode.load(std::memory_order_relaxed));
    WritePrivateProfileStringW(L"Switcher", L"WorkMode", num, g_ini_path.c_str());

    wsprintfW(num, L"%d", g_sound_mode.load(std::memory_order_relaxed));
    WritePrivateProfileStringW(L"Switcher", L"SoundMode", num, g_ini_path.c_str());

    wsprintfW(num, L"%d", g_last_active_sound_mode.load(std::memory_order_relaxed));
    WritePrivateProfileStringW(L"Switcher", L"LastActiveSoundMode", num, g_ini_path.c_str());
}

void init_audio_and_shell() {
    if (HMODULE h = LoadLibraryW(L"winmm.dll")) {
        fnPlaySoundW = reinterpret_cast<PlaySoundW_t>(reinterpret_cast<void*>(GetProcAddress(h, "PlaySoundW")));
    }
    if (HMODULE hShell = GetModuleHandleW(L"shell32.dll")) {
        fnSHQueryUserNotificationState = reinterpret_cast<SHQueryUserNotificationState_t>(
            reinterpret_cast<void*>(GetProcAddress(hShell, "SHQueryUserNotificationState")));
    }

    // Приятный тактильный щелчок/перелив при переводе слова
    g_mem_snd_switch = synthesize_wav({
        {540.0, 760.0, 42, 0.42},
        {780.0, 920.0, 32, 0.28}
    });
    // Восходящий аккорд: Автопереключение ВКЛ (S)
    g_mem_snd_on = synthesize_wav({
        {523.25, 523.25, 65, 0.42},
        {783.99, 783.99, 95, 0.46}
    });
    // Нисходящий мягкий тон: Игровой режим ВКЛ (G)
    g_mem_snd_off = synthesize_wav({
        {659.25, 659.25, 65, 0.42},
        {440.00, 440.00, 95, 0.44}
    });

    // Создаём дефолтные switch.wav / on.wav / off.wav, если их ещё нет (не перезаписывая пользовательские)
    write_wav_if_missing(g_cust_snd_switch, g_mem_snd_switch);
    write_wav_if_missing(g_cust_snd_on,     g_mem_snd_on);
    write_wav_if_missing(g_cust_snd_off,    g_mem_snd_off);
}

void play_builtin_mem_sound(int event_type) {
    if (!fnPlaySoundW) return;
    const std::vector<uint8_t>* buf = (event_type == 1) ? &g_mem_snd_switch
                                    : (event_type == 2  ? &g_mem_snd_on : &g_mem_snd_off);
    if (!buf->empty()) {
        fnPlaySoundW(reinterpret_cast<LPCWSTR>(buf->data()), NULL, SND_FLAG_MEM_ASYNC);
    }
}

void play_effect_now(int event_type) {
    int mode = g_sound_mode.load(std::memory_order_relaxed);
    if (mode == 0 || !fnPlaySoundW) return;
    if (mode == 2 && event_type == 1) return;

    if (mode == 1 || mode == 2) {
        play_builtin_mem_sound(event_type);
        return;
    }

    const wchar_t* path = nullptr;
    if (mode == 3) {
        path = (event_type == 1) ? g_cust_snd_switch.c_str()
             : (event_type == 2  ? g_cust_snd_on.c_str() : g_cust_snd_off.c_str());
    } else if (mode == 4) {
        path = (event_type == 1) ? g_win_snd_switch.c_str()
             : (event_type == 2  ? g_win_snd_on.c_str() : g_win_snd_off.c_str());
    }

    if (path) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
            if (fnPlaySoundW(path, NULL, SND_FLAG_FILE_ASYNC)) return;
        }
    }
    // Надёжный резерв, если внешний .wav отсутствует или повреждён
    play_builtin_mem_sound(event_type);
}

// === ТАБЛИЦА КЛАВИШ (ВСЕ РЯДЫ: ЦИФРЫ, БУКВЫ, ЗНАКИ) ===
struct KeyDef {
    DWORD scan;
    char id;
    wchar_t en_low, en_up, ru_low, ru_up;
    bool en_is_letter;
    bool ru_is_letter;
    bool is_word_key; // Участвует ли клавиша в анализе слова для автопереключения
};

static const KeyDef KEY_MAP[] = {
    // Цифровой ряд (не ломает буфер фразы: Shift+7='?', Shift+1='!', Shift+2='"', Shift+4=';', Shift+6=':')
    {41, '`',  L'`',  L'~',  0x0451, 0x0401, false, true,  true},
    {2,  '1',  L'1',  L'!',  L'1',   L'!',   false, false, false},
    {3,  '2',  L'2',  L'@',  L'2',   L'"',   false, false, false},
    {4,  '3',  L'3',  L'#',  L'3',   0x2116, false, false, false},
    {5,  '4',  L'4',  L'$',  L'4',   L';',   false, false, false},
    {6,  '5',  L'5',  L'%',  L'5',   L'%',   false, false, false},
    {7,  '6',  L'6',  L'^',  L'6',   L':',   false, false, false},
    {8,  '7',  L'7',  L'&',  L'7',   L'?',   false, false, false},
    {9,  '8',  L'8',  L'*',  L'8',   L'*',   false, false, false},
    {10, '9',  L'9',  L'(',  L'9',   L'(',   false, false, false},
    {11, '0',  L'0',  L')',  L'0',   L')',   false, false, false},
    {12, '-',  L'-',  L'_',  L'-',   L'_',   false, false, false},
    {13, '=',  L'=',  L'+',  L'=',   L'+',   false, false, false},
    {43, '\\', L'\\', L'|',  L'\\',  L'/',   false, false, false},

    // Верхний буквенный ряд
    {16, 'q',  L'q',  L'Q',  0x0439, 0x0419, true,  true,  true},
    {17, 'w',  L'w',  L'W',  0x0446, 0x0426, true,  true,  true},
    {18, 'e',  L'e',  L'E',  0x0443, 0x0423, true,  true,  true},
    {19, 'r',  L'r',  L'R',  0x043A, 0x041A, true,  true,  true},
    {20, 't',  L't',  L'T',  0x0435, 0x0415, true,  true,  true},
    {21, 'y',  L'y',  L'Y',  0x043D, 0x041D, true,  true,  true},
    {22, 'u',  L'u',  L'U',  0x0433, 0x0413, true,  true,  true},
    {23, 'i',  L'i',  L'I',  0x0448, 0x0428, true,  true,  true},
    {24, 'o',  L'o',  L'O',  0x0449, 0x0429, true,  true,  true},
    {25, 'p',  L'p',  L'P',  0x0437, 0x0417, true,  true,  true},
    {26, '[',  L'[',  L'{',  0x0445, 0x0425, false, true,  true},
    {27, ']',  L']',  L'}',  0x044A, 0x042A, false, true,  true},

    // Средний буквенный ряд
    {30, 'a',  L'a',  L'A',  0x0444, 0x0424, true,  true,  true},
    {31, 's',  L's',  L'S',  0x044B, 0x042B, true,  true,  true},
    {32, 'd',  L'd',  L'D',  0x0432, 0x0412, true,  true,  true},
    {33, 'f',  L'f',  L'F',  0x0430, 0x0410, true,  true,  true},
    {34, 'g',  L'g',  L'G',  0x043F, 0x041F, true,  true,  true},
    {35, 'h',  L'h',  L'H',  0x0440, 0x0420, true,  true,  true},
    {36, 'j',  L'j',  L'J',  0x043E, 0x041E, true,  true,  true},
    {37, 'k',  L'k',  L'K',  0x043B, 0x041B, true,  true,  true},
    {38, 'l',  L'l',  L'L',  0x0434, 0x0414, true,  true,  true},
    {39, ';',  L';',  L':',  0x0436, 0x0416, false, true,  true},
    {40, '\'', L'\'', L'"',  0x044D, 0x042D, false, true,  true},

    // Нижний буквенный ряд
    {44, 'z',  L'z',  L'Z',  0x044F, 0x042F, true,  true,  true},
    {45, 'x',  L'x',  L'X',  0x0447, 0x0427, true,  true,  true},
    {46, 'c',  L'c',  L'C',  0x0441, 0x0421, true,  true,  true},
    {47, 'v',  L'v',  L'V',  0x043C, 0x041C, true,  true,  true},
    {48, 'b',  L'b',  L'B',  0x0438, 0x0418, true,  true,  true},
    {49, 'n',  L'n',  L'N',  0x0442, 0x0422, true,  true,  true},
    {50, 'm',  L'm',  L'M',  0x044C, 0x042C, true,  true,  true},
    {51, ',',  L',',  L'<',  0x0431, 0x0411, false, true,  true},
    {52, '.',  L'.',  L'>',  0x044E, 0x042E, false, true,  true},
    {53, '/',  L'/',  L'?',  L'.',   L',',   false, false, true},

    {57, ' ',  L' ',  L' ',  L' ',   L' ',   false, false, false}
};

const KeyDef* g_scan_lut[128] = {nullptr};
wchar_t g_en_to_ru_ascii[128] = {0};
wchar_t g_ru_to_en_cyr[96]    = {0}; // 0x0400..0x045F
char    g_ascii_to_id[128]    = {0};
char    g_cyr_to_id[96]       = {0};

bool g_bad_en_bigram[128][128] = {{false}};
bool g_bad_ru_bigram[128][128] = {{false}};

std::vector<uint32_t> g_bad_en_trigrams;
std::vector<uint32_t> g_bad_ru_trigrams;

inline uint32_t pack_trigram(char a, char b, char c) {
    return static_cast<uint32_t>(static_cast<unsigned char>(a))
        | (static_cast<uint32_t>(static_cast<unsigned char>(b)) << 8)
        | (static_cast<uint32_t>(static_cast<unsigned char>(c)) << 16);
}

inline bool is_bad_en_bigram(char a, char b) {
    unsigned char ua = static_cast<unsigned char>(a);
    unsigned char ub = static_cast<unsigned char>(b);
    return (ua < 128 && ub < 128) ? g_bad_en_bigram[ua][ub] : false;
}

inline bool is_bad_ru_bigram(char a, char b) {
    unsigned char ua = static_cast<unsigned char>(a);
    unsigned char ub = static_cast<unsigned char>(b);
    return (ua < 128 && ub < 128) ? g_bad_ru_bigram[ua][ub] : false;
}

inline bool is_bad_en_trigram(char a, char b, char c) {
    return std::binary_search(g_bad_en_trigrams.begin(), g_bad_en_trigrams.end(), pack_trigram(a, b, c));
}

inline bool is_bad_ru_trigram(char a, char b, char c) {
    return std::binary_search(g_bad_ru_trigrams.begin(), g_bad_ru_trigrams.end(), pack_trigram(a, b, c));
}

// Очищенные таблицы коротких слов (без ложных срабатываний на otp, fx, dj, kb, ща, шт, ру)
const std::unordered_set<std::string> RU_SHORT_WORDS_BY_KEY = {
    "d","r","j","e","b","z",
    "yf","gj","pf","bp","jn","lj","cj","rj","yt","yb","yj","jy","nj","ns","ds",
    ";t","lf","tt","b[","bv","tq","nt","ne","nf","xt","e;","f[","j[","jx",
    "lkz","gjl","yfl","ghb","ghj",",tp","bpj","jnj","rnj","xnj","ult","rfr","djn","nfr","tot","bkb","vjq","e;t","dfv","yfv","yfc","dfc","yb[","ybv","bvb"
};

const std::unordered_set<std::string> EN_SHORT_WORDS_BY_KEY = {
    "i","to","at","is","it","if","as","by","or","an","my","we","me","up","go",
    "the","and","for","you","are","not","but","all","can","had","was","one","our","out","has","him","his","how","see","who","its","why","yes"
};

void init_lookup_tables() {
    for (const auto& k : KEY_MAP) {
        if (k.scan < 128) g_scan_lut[k.scan] = &k;
        if (k.id == ' ') continue;

        if (k.is_word_key) {
            if (k.en_low < 128) {
                g_en_to_ru_ascii[k.en_low] = k.ru_low;
                g_ascii_to_id[k.en_low] = k.id;
            }
            if (k.en_up < 128) {
                g_en_to_ru_ascii[k.en_up] = k.ru_up;
                g_ascii_to_id[k.en_up] = k.id;
            }
            if (k.ru_low >= 0x0400 && k.ru_low < 0x0460) {
                g_ru_to_en_cyr[k.ru_low - 0x0400] = k.en_low;
                g_cyr_to_id[k.ru_low - 0x0400] = k.id;
            }
            if (k.ru_up >= 0x0400 && k.ru_up < 0x0460) {
                g_ru_to_en_cyr[k.ru_up - 0x0400] = k.en_up;
                g_cyr_to_id[k.ru_up - 0x0400] = k.id;
            }
        }
    }
    // Дополнительные символы цифрового ряда для умного перевода выделенного текста (EN -> RU)
    g_en_to_ru_ascii[static_cast<unsigned char>('@')] = L'"';
    g_en_to_ru_ascii[static_cast<unsigned char>('#')] = 0x2116; // №
    g_en_to_ru_ascii[static_cast<unsigned char>('$')] = L';';
    g_en_to_ru_ascii[static_cast<unsigned char>('^')] = L':';
    g_en_to_ru_ascii[static_cast<unsigned char>('&')] = L'?';

    // Очищенные невозможные биграммы EN (без стыков составных слов вроде desktop, background, feedback, platform, transfer)
    static const char* BAD_EN_BIGRAMS_RAW[] = {
        "bc","bf","bg","bh","bk","bn","bp","bq","bv","bw","bx","bz",
        "cb","cf","cj","cv","cx","cz",
        "dq","dx","dz",
        "fb","fj","fm","fq","fv","fx","fz",
        "gj","gk","gq","gv","gx","gz",
        "hj","hk","hq","hv","hx","hz",
        "jb","jc","jd","jf","jg","jh","jj","jk","jl","jm","jn","jp","jq","jr","jt","jv","jw","jx","jy","jz",
        "kc","kj","kq","kv","kx","kz",
        "lj","lq","lx","lz",
        "mh","mj","mk","mq","mv","mx","mz",
        "nx",
        "pb","pf","pq","pv","px","pz",
        "qa","qb","qc","qd","qe","qf","qg","qh","qi","qj","qk","ql","qm","qn","qo","qp","qq","qr","qs","qt","qv","qw","qx","qy","qz",
        "rj","rq","rx","rz",
        "sj","sx","sz",
        "tj","tq",
        "uq",
        "vb","vc","vd","vf","vg","vh","vj","vk","vm","vp","vq","vw","vx","vz",
        "wj","wq","wv","wx","wz",
        "xg","xh","xj","xk","xn","xq","xr","xv","xw","xz",
        "yj","yq",
        "zb","zc","zd","zf","zg","zj","zk","zm","zn","zp","zq","zr","zs","zt","zv","zw","zx"
    };
    for (const char* bg : BAD_EN_BIGRAMS_RAW) {
        g_bad_en_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;
    }

    // Очищенные невозможные биграммы RU (без 'wr'='цк' для немецкий/грецкий/турецкий и без 'ai'='фш' для офшор)
    static const char* BAD_RU_BIGRAMS_RAW[] = {
        "ao","aq","aw","ay","go","ia","ii","io","iq","is","iu","iw","ix","iz","lo","oa","od",
        "og","oi","ok","ol","oo","op","oq","or","os","ou","ov","ow","ox","oz","po","qa","qe","qi",
        "qo","qu","qw","ro","uo","wa","wh","wi","wo","wu","wy","xi","xo"
    };
    for (const char* bg : BAD_RU_BIGRAMS_RAW) {
        g_bad_ru_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;
    }

    static const char* BAD_EN_TRIGRAMS_RAW[] = {
        "ghb","ghj","ghf","plh","xnj","rfr","tcn","tot","lkz","bkb","ytn","cnh",
        "djn","nfr","vjq","ndj","cdj","gjl","yfl","rnj","ult","rju","njr","plt","cnf",
        "njk","lfk","ckj","ljk","vju","gkj","crj"
    };
    for (const char* tg : BAD_EN_TRIGRAMS_RAW) {
        g_bad_en_trigrams.push_back(pack_trigram(tg[0], tg[1], tg[2]));
    }
    std::sort(g_bad_en_trigrams.begin(), g_bad_en_trigrams.end());

    // Без 'new'='туц' (штуцер) и 'ell'='удд' (пуддинг)
    static const char* BAD_RU_TRIGRAMS_RAW[] = {
        "and","ing","for","are","you","all","any","can","had","was",
        "its","use","con","pro","imp","fro"
    };
    for (const char* tg : BAD_RU_TRIGRAMS_RAW) {
        g_bad_ru_trigrams.push_back(pack_trigram(tg[0], tg[1], tg[2]));
    }
    std::sort(g_bad_ru_trigrams.begin(), g_bad_ru_trigrams.end());
}

// === СТРУКТУРЫ ВВОДА И ГЛОБАЛЬНОЕ СОСТОЯНИЕ ===
struct TypedKey {
    const KeyDef* def;
    bool shift;
    bool caps;
};

struct ReplaceJob {
    std::vector<TypedKey> seq;
    bool to_ru = false;
    int extra_bs = 0;
    bool add_space = false;
    bool active = false;
    HWND target_hwnd = NULL;
};

HHOOK g_kbd_hook = NULL;
HWINEVENTHOOK g_win_event_hook = NULL;
HWINEVENTHOOK g_win_min_event_hook = NULL;
HWND g_msg_hwnd = NULL;
HWND g_last_real_hwnd = NULL;
UINT g_wm_taskbar_created = 0;
NOTIFYICONDATAW g_nid = {};
HICON g_icon_active = NULL;
HICON g_icon_game = NULL;

volatile LONG g_sel_thread_running = 0;

std::vector<TypedKey> g_word;
std::vector<TypedKey> g_last_word;
std::vector<TypedKey> g_sentence;
bool g_word_is_ru = false;
bool g_last_word_is_ru = false;
bool g_sentence_is_ru = false;
bool g_has_sentence_lang_history = false;
bool g_prev_word_was_en = false;
bool g_ignore_current = false;
bool g_dot_after_en = false;
bool g_last_was_en_shift_punct = false;
bool g_auto_enabled = true; // Управляется режимом (Smart / Auto / Game)

// Защита от гонки раскладки при сверхбыстрой печати (пока приложение применяет WM_INPUTLANGCHANGEREQUEST)
bool g_expect_layout_active = false;
bool g_expect_layout_ru = false;
ULONGLONG g_layout_switch_tick = 0;

// Реальное физическое состояние клавиш Shift (атомарное — читается из SelectionSwitchThread, не сбивается от SendInput)
std::atomic<bool> g_phys_lshift(false);
std::atomic<bool> g_phys_rshift(false);

ReplaceJob g_pending_replace;

// === ДЕТЕКТОР 2xSHIFT ===
ULONGLONG g_last_shift_up_time = 0;
ULONGLONG g_shift_down_time = 0;
DWORD g_last_shift_vk = 0;
DWORD g_cur_shift_vk = 0;
bool g_shift_pressed_alone = false;
bool g_shift_is_down = false;

HWND g_last_hwnd = NULL;
HWND g_last_watchdog_hwnd = NULL;
bool g_last_watchdog_borderless = false;
ULONGLONG g_last_tick = 0;
ULONGLONG g_last_file_check_tick = 0;
bool g_file_check_posted = false;

// === СЛОВАРИ ИСКЛЮЧЕНИЙ И ИГР ===
std::unordered_set<std::string> g_ru_exc_prefixes;
std::unordered_set<std::string> g_en_exc_prefixes;
std::unordered_set<std::string> g_ru_exc_exact;
std::unordered_set<std::string> g_en_exc_exact;
FILETIME g_exc_last_write = {0, 0};
DWORD    g_exc_last_size  = 0;

std::vector<std::wstring> g_custom_games;
FILETIME g_games_last_write = {0, 0};
DWORD    g_games_last_size  = 0;

void post_play_effect(int event_type) {
    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_PLAY_SOUND, static_cast<WPARAM>(event_type), 0);
}

void reset_shift_detector() {
    g_shift_pressed_alone = false;
    g_last_shift_up_time = 0;
    g_last_shift_vk = 0;
}

void reset_buffers() {
    g_pending_replace.active = false;
    g_pending_replace.seq.clear();
    g_pending_replace.target_hwnd = NULL;
    g_word.clear();
    g_last_word.clear();
    g_sentence.clear();
    g_ignore_current = false;
    g_dot_after_en = false;
    g_last_was_en_shift_punct = false;
    g_expect_layout_active = false;
    g_has_sentence_lang_history = false;
    g_prev_word_was_en = false;
}

void push_sentence_key(const TypedKey& tk) {
    if (g_sentence.size() >= MAX_SENTENCE_LEN) {
        g_sentence.erase(g_sentence.begin());
    }
    g_sentence.push_back(tk);
}

std::wstring to_lower_w(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch >= L'A' && ch <= L'Z') ch = ch - L'A' + L'a';
        else if (ch >= 0x0410 && ch <= 0x042F) ch = ch - 0x0410 + 0x0430;
        else if (ch == 0x0401) ch = 0x0451;
    }
    return s;
}

bool decode_text_bytes_w(const std::string& raw, std::wstring& out) {
    // UTF-16 LE BOM (классический «Юникод» Блокнота Windows)
    if (raw.size() >= 2 &&
        static_cast<unsigned char>(raw[0]) == 0xFF &&
        static_cast<unsigned char>(raw[1]) == 0xFE) {
        out.clear();
        out.reserve((raw.size() - 2) / 2);
        for (size_t i = 2; i + 1 < raw.size(); i += 2) {
            uint16_t lo = static_cast<unsigned char>(raw[i]);
            uint16_t hi = static_cast<unsigned char>(raw[i + 1]);
            out.push_back(static_cast<wchar_t>(lo | (hi << 8)));
        }
        return true;
    }
    // UTF-16 BE BOM
    if (raw.size() >= 2 &&
        static_cast<unsigned char>(raw[0]) == 0xFE &&
        static_cast<unsigned char>(raw[1]) == 0xFF) {
        out.clear();
        out.reserve((raw.size() - 2) / 2);
        for (size_t i = 2; i + 1 < raw.size(); i += 2) {
            uint16_t hi = static_cast<unsigned char>(raw[i]);
            uint16_t lo = static_cast<unsigned char>(raw[i + 1]);
            out.push_back(static_cast<wchar_t>((hi << 8) | lo));
        }
        return true;
    }
    int off = (raw.size() >= 3 &&
               static_cast<unsigned char>(raw[0]) == 0xEF &&
               static_cast<unsigned char>(raw[1]) == 0xBB &&
               static_cast<unsigned char>(raw[2]) == 0xBF) ? 3 : 0;
    int len = static_cast<int>(raw.size()) - off;
    if (len <= 0) {
        out.clear();
        return true;
    }
    UINT cp = CP_UTF8;
    int wlen = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, raw.c_str() + off, len, NULL, 0);
    if (wlen <= 0) {
        cp = 1251;
        wlen = MultiByteToWideChar(cp, 0, raw.c_str() + off, len, NULL, 0);
    }
    if (wlen <= 0) return false;
    out.assign(wlen, L'\0');
    MultiByteToWideChar(cp, 0, raw.c_str() + off, len, &out[0], wlen);
    return true;
}

bool read_utf8_or_ansi_file(const std::wstring& path, std::wstring& out) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    bool ok = false;
    DWORD size = GetFileSize(hFile, NULL), read = 0;
    if (size > 0 && size < 1024 * 1024) {
        std::string raw(size, '\0');
        if (ReadFile(hFile, &raw[0], size, &read, NULL) && read > 0) {
            raw.resize(read);
            ok = decode_text_bytes_w(raw, out);
        }
    } else if (size == 0) {
        out.clear();
        ok = true;
    }
    CloseHandle(hFile);
    return ok;
}

void add_word_to_exceptions(const std::wstring& w) {
    bool has_ru = false, has_en = false;
    std::string seq;
    seq.reserve(w.size());
    for (wchar_t c : w) {
        if (c >= 0x0400 && c < 0x0460 && g_cyr_to_id[c - 0x0400]) {
            has_ru = true;
            seq.push_back(g_cyr_to_id[c - 0x0400]);
        } else if (c < 128 && g_ascii_to_id[c]) {
            has_en = true;
            seq.push_back(g_ascii_to_id[c]);
        } else {
            // Слово содержит цифры или знаки (например cs2, 3d, 2r) — отклоняем целиком,
            // чтобы не добавлять в словарь обрывки (d, r, cs), ломающие русские предлоги
            return;
        }
    }
    if (seq.empty() || (has_ru && has_en)) return;
    auto& prefixes = has_ru ? g_ru_exc_prefixes : g_en_exc_prefixes;
    auto& exact    = has_ru ? g_ru_exc_exact    : g_en_exc_exact;
    exact.insert(seq);
    for (size_t len = 2; len <= seq.size(); ++len) {
        prefixes.insert(seq.substr(0, len));
    }
}

bool load_exceptions_if_needed(bool force = false) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(g_exc_path.c_str(), GetFileExInfoStandard, &fad)) {
        HANDLE hCreate = CreateFileW(g_exc_path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hCreate != INVALID_HANDLE_VALUE) {
            const char* def =
                "# Словарь исключений Switcher (по одному слову в строке или через пробел)\r\n"
                "# Слова с цифрами (вроде cs2, 3d) игнорируются автоматически при наборе.\r\n"
                "# Русские слова здесь НИКОГДА не будут переключаться на английский:\r\n"
                "файл\r\nпрайс\r\nскрин\r\nстрейф\r\nфрейм\r\nтрейд\r\nскин\r\nерунда\r\nлучше\r\n\r\n"
                "# Английские слова и сокращения здесь НИКОГДА не будут переключаться на русский:\r\n"
                "cfg\r\nfps\r\ngpu\r\ncpu\r\nrgb\r\nbind\r\ngg\r\nwp\r\nafk\r\nstd\r\nstr\r\nvs\r\nos\r\nhttps\r\n";
            DWORD written = 0;
            WriteFile(hCreate, def, lstrlenA(def), &written, NULL);
            CloseHandle(hCreate);
        }
        if (!GetFileAttributesExW(g_exc_path.c_str(), GetFileExInfoStandard, &fad)) return false;
    }

    if (!force && CompareFileTime(&fad.ftLastWriteTime, &g_exc_last_write) == 0 && fad.nFileSizeLow == g_exc_last_size) {
        return false;
    }
    g_exc_last_write = fad.ftLastWriteTime;
    g_exc_last_size  = fad.nFileSizeLow;

    std::wstring wstr;
    if (!read_utf8_or_ansi_file(g_exc_path, wstr)) return false;

    g_ru_exc_prefixes.clear();
    g_en_exc_prefixes.clear();
    g_ru_exc_exact.clear();
    g_en_exc_exact.clear();

    std::wstring cur;
    bool in_comment = false;
    for (wchar_t ch : wstr) {
        if (ch == L'#') in_comment = true;
        if (ch == L'\r' || ch == L'\n') {
            if (!cur.empty()) { add_word_to_exceptions(cur); cur.clear(); }
            in_comment = false;
        } else if (!in_comment) {
            if (ch == L' ' || ch == L'\t' || ch == L',' || ch == L';') {
                if (!cur.empty()) { add_word_to_exceptions(cur); cur.clear(); }
            } else {
                cur.push_back(ch);
            }
        }
    }
    if (!cur.empty()) add_word_to_exceptions(cur);
    return true;
}

bool load_games_if_needed(bool force = false) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(g_games_path.c_str(), GetFileExInfoStandard, &fad)) {
        HANDLE hCreate = CreateFileW(g_games_path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hCreate != INVALID_HANDLE_VALUE) {
            const char* def =
                "# Список игр для автоматического включения Игрового режима (G) в Умном режиме\r\n"
                "# Можно указывать имя процесса (.exe или без) или часть пути (по одному в строке)\r\n"
                "cs2.exe\r\ndota2.exe\r\nvalorant-win64-shipping.exe\r\ngta5.exe\r\nr5apex.exe\r\n"
                "tslgame.exe\r\nfortniteclient-win64-shipping.exe\r\noverwatch.exe\r\nrustclient.exe\r\n"
                "escapefromtarkov.exe\r\neldenring.exe\r\ncyberpunk2077.exe\r\nwitcher3.exe\r\nbg3.exe\r\n"
                "bg3_dx11.exe\r\nworldoftanks.exe\r\naces.exe\r\ndeadlock.exe\r\nrobloxplayerbeta.exe\r\n"
                "acblackflag.exe\r\nacs.exe\r\nacc.exe\r\nbodycam.exe\r\nridersrepublic.exe\r\nridersrepublic_be.exe\r\n\r\n"
                "# Редакторы кода и IDE\r\n"
                "code.exe\r\ncode - insiders.exe\r\ncursor.exe\r\npycharm64.exe\r\npycharm.exe\r\n"
                "jetbrains_client64.exe\r\nidea64.exe\r\nwebstorm64.exe\r\nclion64.exe\r\nrider64.exe\r\n"
                "devenv.exe\r\nsublime_text.exe\r\nzed.exe\r\n";
            DWORD written = 0;
            WriteFile(hCreate, def, lstrlenA(def), &written, NULL);
            CloseHandle(hCreate);
        }
        if (!GetFileAttributesExW(g_games_path.c_str(), GetFileExInfoStandard, &fad)) return false;
    }

    if (!force && CompareFileTime(&fad.ftLastWriteTime, &g_games_last_write) == 0 && fad.nFileSizeLow == g_games_last_size) {
        return false;
    }
    g_games_last_write = fad.ftLastWriteTime;
    g_games_last_size  = fad.nFileSizeLow;

    std::wstring wstr;
    if (!read_utf8_or_ansi_file(g_games_path, wstr)) return false;

    g_custom_games.clear();
    std::wstring line;
    for (size_t i = 0; i <= wstr.size(); ++i) {
        wchar_t ch = (i < wstr.size()) ? wstr[i] : L'\n';
        if (ch == L'\r' || ch == L'\n') {
            size_t hash = line.find(L'#');
            if (hash != std::wstring::npos) line.resize(hash);
            while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();
            size_t start = 0;
            while (start < line.size() && (line[start] == L' ' || line[start] == L'\t')) ++start;
            if (start < line.size()) {
                g_custom_games.push_back(to_lower_w(line.substr(start)));
            }
            line.clear();
        } else {
            line.push_back(ch);
        }
    }
    return true;
}

// === АВТОМАТИЧЕСКОЕ ОПРЕДЕЛЕНИЕ ИГР И IDE (SMART GAME MODE) ===
std::wstring normalize_win_slashes(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch == L'/') ch = L'\\';
    }
    return s;
}

std::wstring strip_exe_ext(const std::wstring& exe_name) {
    if (exe_name.size() > 4 && exe_name.compare(exe_name.size() - 4, 4, L".exe") == 0) {
        return exe_name.substr(0, exe_name.size() - 4);
    }
    return exe_name;
}

bool match_game_pattern(const std::wstring& raw_pat, const std::wstring& exe_name, const std::wstring& full_path) {
    if (raw_pat.empty()) return false;
    std::wstring pat = normalize_win_slashes(to_lower_w(raw_pat));
    if (pat.find(L'\\') != std::wstring::npos) {
        return !full_path.empty() && full_path.find(pat) != std::wstring::npos;
    }
    if (!exe_name.empty()) {
        if (exe_name == pat) return true;
        std::wstring stem = strip_exe_ext(exe_name);
        if (!stem.empty() && stem == pat) return true;
    }
    return false;
}

bool is_transient_shell_class(const std::wstring& cls_lower) {
    static const wchar_t* TRANSIENT_CLASSES[] = {
        L"shell_traywnd",
        L"shell_secondarytraywnd",
        L"notifyiconoverflowwindow",
        L"toplevelwindowforoverflowxamlisland",
        L"tasklistthumbnailwnd",
        L"multitaskingviewframe",
        L"taskswitchingwnd",
        L"xamlexplorerhostislandwindow",
        L"nativeswitchertrayclass"
    };
    for (const wchar_t* tc : TRANSIENT_CLASSES) {
        if (cls_lower == tc) return true;
    }
    return false;
}

bool is_transient_foreground_window(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return true;

    wchar_t cls[128] = {0};
    if (GetClassNameW(hwnd, cls, 127) > 0) {
        if (is_transient_shell_class(to_lower_w(cls))) return true;
    }
    return false;
}

std::wstring lookup_exe_name_by_pid_toolhelp(DWORD target_pid) {
    std::wstring res;
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) return res;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(hSnap, &pe)) {
        do {
            if (pe.th32ProcessID == target_pid) {
                res = to_lower_w(pe.szExeFile);
                break;
            }
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
    return res;
}

struct ChildPidSearch {
    DWORD host_pid = 0;
    DWORD child_pid = 0;
};

BOOL CALLBACK find_uwp_child_pid_cb(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<ChildPidSearch*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0 && pid != ctx->host_pid) {
        ctx->child_pid = pid;
        return FALSE;
    }
    return TRUE;
}

bool query_process_identity(DWORD pid, std::wstring& full_path, std::wstring& exe_name) {
    full_path.clear();
    exe_name.clear();
    if (pid == 0) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc) {
        wchar_t buf[MAX_PATH * 2] = {0};
        DWORD sz = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(hProc, 0, buf, &sz) && sz > 0) {
            full_path = normalize_win_slashes(to_lower_w(std::wstring(buf, sz)));
            size_t slash = full_path.find_last_of(L'\\');
            exe_name = (slash != std::wstring::npos) ? full_path.substr(slash + 1) : full_path;
        }
        CloseHandle(hProc);
    }
    // Резервный способ без OpenProcess: срабатывает даже для игр с жёсткими античитами (EAC, BattlEye, FACEIT, Vanguard)
    if (exe_name.empty()) {
        exe_name = lookup_exe_name_by_pid_toolhelp(pid);
    }
    return !exe_name.empty() || !full_path.empty();
}

bool window_covers_monitor(HWND hwnd) {
    if (!hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc)) return false;
    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!hMon) return false;
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return false;

    const int tol = 4;
    return (rc.left <= mi.rcMonitor.left + tol &&
            rc.top <= mi.rcMonitor.top + tol &&
            rc.right >= mi.rcMonitor.right - tol &&
            rc.bottom >= mi.rcMonitor.bottom - tol);
}

bool is_borderless_fullscreen_window(HWND hwnd) {
    if (!window_covers_monitor(hwnd)) return false;
    // Развёрнутые окна (в т.ч. frameless Electron/Spotify/Obsidian/Notion/Figma при автоскрытии панели задач) — не игры
    if (IsZoomed(hwnd)) return false;

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CAPTION) == WS_CAPTION) return false;
    if (style & (WS_MAXIMIZE | WS_THICKFRAME)) return false;
    if ((style & WS_SYSMENU) && (style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX))) return false;
    return true;
}

bool classify_process_is_game(const std::wstring& full_path_in,
                              const std::wstring& exe_name_in,
                              const std::wstring& window_title_in,
                              bool is_borderless_fullscreen,
                              bool is_d3d_fullscreen,
                              const std::vector<std::wstring>& custom_games) {
    std::wstring full_path = normalize_win_slashes(to_lower_w(full_path_in));
    std::wstring exe_name  = to_lower_w(exe_name_in);
    if (exe_name.empty() && !full_path.empty()) {
        size_t slash = full_path.find_last_of(L'\\');
        exe_name = (slash != std::wstring::npos) ? full_path.substr(slash + 1) : full_path;
    }

    // 1. Проверка по пользовательскому списку games.txt (высший приоритет — перекрывает встроенный белый список,
    //    работает даже если full_path недоступен из-за античита и известно только exe_name)
    if (!exe_name.empty() || !full_path.empty()) {
        for (const auto& pat : custom_games) {
            if (match_game_pattern(pat, exe_name, full_path)) {
                return true;
            }
        }
    }

    // 2. Белый список обычных программ, браузеров и видеоплееров (даже при полноэкранном YouTube остаётся S)
    static const wchar_t* NON_GAME_EXES[] = {
        L"explorer.exe", L"searchhost.exe", L"shellexperiencehost.exe", L"startmenuexperiencehost.exe",
        L"applicationframehost.exe", L"lockapp.exe", L"dwm.exe",
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"opera.exe", L"opera_gx.exe",
        L"browser.exe", L"yandex.exe", L"brave.exe", L"vivaldi.exe",
        L"telegram.exe", L"discord.exe", L"slack.exe", L"teams.exe", L"ms-teams.exe", L"whatsapp.exe", L"zoom.exe",
        L"notepad.exe", L"notepad++.exe", L"code.exe", L"antigravity.exe", L"devenv.exe", L"idea64.exe",
        L"windowsterminal.exe", L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"conhost.exe",
        L"steamwebhelper.exe", L"steam.exe", L"epicgameslauncher.exe", L"battle.net.exe", L"galaxyclient.exe",
        L"upc.exe", L"ubisoftconnect.exe", L"eadesktop.exe", L"riotclientservices.exe", L"riotclientux.exe", L"gogclient.exe",
        L"spotify.exe", L"obsidian.exe", L"notion.exe", L"figma.exe", L"far.exe",
        L"vlc.exe", L"mpv.exe", L"mpc-hc64.exe", L"potplayermini64.exe",
        L"obs64.exe", L"mstsc.exe", L"powerpnt.exe", L"winword.exe", L"excel.exe"
    };
    for (const wchar_t* ng : NON_GAME_EXES) {
        if (exe_name == ng) return false;
    }

    // 3. Проверка по стандартным игровым директориям лаунчеров и общим игровым папкам
    static const wchar_t* GAME_DIRS[] = {
        L"\\steamapps\\common\\",
        L"\\epic games\\",
        L"\\riot games\\",
        L"\\gog galaxy\\games\\",
        L"\\gog games\\",
        L"\\xboxgames\\",
        L"\\ea games\\",
        L"\\origin games\\",
        L"\\ubisoft game launcher\\games\\",
        L"\\ubisoft\\",
        L"\\battlestate games\\",
        L"\\wargaming.net\\",
        L"\\rockstar games\\",
        L"\\battle.net\\",
        L"\\blizzard\\",
        L"\\hoyoverse\\",
        L"\\genshin impact\\",
        L"\\star rail\\",
        L"\\zenlesszonezero\\",
        L"\\games\\"
    };
    if (!full_path.empty()) {
        for (const wchar_t* dir : GAME_DIRS) {
            if (full_path.find(dir) != std::wstring::npos) return true;
        }
    }

    // 4. Minecraft (Java)
    if (exe_name == L"javaw.exe" || exe_name == L"java.exe") {
        std::wstring lw = to_lower_w(window_title_in);
        if (lw.find(L"minecraft") != std::wstring::npos) return true;
    }

    // 5. Полноэкранный Direct3D или Borderless Fullscreen для любого процесса вне белого списка
    if (is_d3d_fullscreen || is_borderless_fullscreen) {
        return true;
    }

    return false;
}

bool detect_is_game_window(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root) hwnd = root;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    std::wstring full_path;
    std::wstring exe_name;
    query_process_identity(pid, full_path, exe_name);

    // UWP / Microsoft Store / Xbox Game Pass: реальный процесс игры живёт в дочернем окне внутри ApplicationFrameHost.exe
    if (exe_name == L"applicationframehost.exe") {
        ChildPidSearch search = {pid, 0};
        EnumChildWindows(hwnd, find_uwp_child_pid_cb, reinterpret_cast<LPARAM>(&search));
        if (search.child_pid != 0) {
            std::wstring child_path, child_exe;
            if (query_process_identity(search.child_pid, child_path, child_exe)) {
                full_path = std::move(child_path);
                exe_name  = std::move(child_exe);
            }
        }
    }

    wchar_t title_buf[256] = {0};
    std::wstring title;
    if (GetWindowTextW(hwnd, title_buf, 255) > 0) {
        title = title_buf;
    }

    const bool covers_mon = window_covers_monitor(hwnd);
    bool d3d_fs = false;
    if (covers_mon && fnSHQueryUserNotificationState) {
        int state = 0;
        if (SUCCEEDED(fnSHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            d3d_fs = true;
        }
    }

    bool borderless_fs = is_borderless_fullscreen_window(hwnd);
    return classify_process_is_game(full_path, exe_name, title, borderless_fs, d3d_fs, g_custom_games);
}

// === ИКОНКИ И ТРЕЙ ===
HICON create_badge_icon(COLORREF bg_color, wchar_t letter) {
    int cx = GetSystemMetrics(SM_CXSMICON);
    int cy = GetSystemMetrics(SM_CYSMICON);
    if (cx <= 0) cx = 16;
    if (cy <= 0) cy = 16;

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = -cy; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pvBits = nullptr;
    HBITMAP hbmColor = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    std::vector<BYTE> maskBits(((cx + 15) / 16) * 2 * cy, 0); // Обнулённая маска без мусора видеопамяти
    HBITMAP hbmMask = CreateBitmap(cx, cy, 1, 1, maskBits.data());

    HGDIOBJ hOldBmp = SelectObject(hdcMem, hbmColor);

    RECT rc = {0, 0, cx, cy};
    HBRUSH hBrush = CreateSolidBrush(bg_color);
    FillRect(hdcMem, &rc, hBrush);
    DeleteObject(hBrush);

    // Делаем непрозрачным альфа-канал фона до отрисовки текста, затем восстанавливаем альфу текста
    uint32_t* px = static_cast<uint32_t*>(pvBits);
    if (px) {
        for (int i = 0; i < cx * cy; ++i) px[i] |= 0xFF000000u;
    }

    SetBkMode(hdcMem, TRANSPARENT);
    SetTextColor(hdcMem, RGB(255, 255, 255));
    int font_h = (cy * 13) / 16;
    HFONT hFont = CreateFontW(font_h, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ hOldFont = SelectObject(hdcMem, hFont);
    wchar_t buf[2] = {letter, 0};
    DrawTextW(hdcMem, buf, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // GDI DrawText обнуляет байт альфа-канала на изменённых пикселях — выставляем 0xFF и скругляем углы 1px
    if (px) {
        for (int y = 0; y < cy; ++y) {
            for (int x = 0; x < cx; ++x) {
                bool corner = (x == 0 || x == cx - 1) && (y == 0 || y == cy - 1);
                px[y * cx + x] = corner ? 0x00000000u : (px[y * cx + x] | 0xFF000000u);
            }
        }
    }

    SelectObject(hdcMem, hOldFont); DeleteObject(hFont);
    SelectObject(hdcMem, hOldBmp);  DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);

    ICONINFO ii = {TRUE, 0, 0, hbmMask, hbmColor};
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hbmColor);
    DeleteObject(hbmMask);
    return hIcon;
}

void fill_tray_tip() {
    g_nid.hIcon = g_auto_enabled ? g_icon_active : g_icon_game;
    int wm = g_work_mode.load(std::memory_order_relaxed);
    if (wm == WORK_MODE_SMART) {
        wcscpy_s(g_nid.szTip, g_auto_enabled
            ? L"Switcher 0.9 [Умный]: Авто (S)"
            : L"Switcher 0.9 [Умный]: Игровой (G)");
    } else {
        wcscpy_s(g_nid.szTip, g_auto_enabled
            ? L"Switcher 0.9: Авто (S)"
            : L"Switcher 0.9: Игровой (G)");
    }
}

void add_tray_icon() {
    if (!g_msg_hwnd) return;
    fill_tray_tip();
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void update_tray_state() {
    if (!g_msg_hwnd) return;
    fill_tray_tip();
    if (!Shell_NotifyIconW(NIM_MODIFY, &g_nid)) {
        Shell_NotifyIconW(NIM_ADD, &g_nid);
    }
}

void evaluate_foreground_mode(HWND fg, bool play_sound_on_change) {
    int wm = g_work_mode.load(std::memory_order_relaxed);
    bool target_auto = g_auto_enabled;

    if (wm == WORK_MODE_SMART) {
        if (is_transient_foreground_window(fg)) {
            // Служебные окна трея (скрытые значки ^, панель задач, Alt+Tab, меню Switcher) не сбрасывают режим G <-> S
            return;
        }
        g_last_real_hwnd = fg;
        bool is_game = detect_is_game_window(fg);
        g_is_game_window_active.store(is_game, std::memory_order_relaxed);
        target_auto = !is_game;
    } else if (wm == WORK_MODE_AUTO) {
        if (!is_transient_foreground_window(fg)) {
            g_last_real_hwnd = fg;
            g_is_game_window_active.store(detect_is_game_window(fg), std::memory_order_relaxed);
        }
        target_auto = true;
    } else {
        if (!is_transient_foreground_window(fg)) {
            g_last_real_hwnd = fg;
            g_is_game_window_active.store(detect_is_game_window(fg), std::memory_order_relaxed);
        }
        target_auto = false;
    }

    if (target_auto != g_auto_enabled) {
        g_auto_enabled = target_auto;
        reset_buffers();
        update_tray_state();
        if (play_sound_on_change) {
            play_effect_now(g_auto_enabled ? 2 : 3);
        }
    }
}

VOID CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG, LONG, DWORD, DWORD) {
    if ((event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_MINIMIZEEND) && g_msg_hwnd) {
        PostMessageW(g_msg_hwnd, WM_FOREGROUND_CHECK, reinterpret_cast<WPARAM>(hwnd), 0);
    }
}

void reinstall_win_event_hooks() {
    if (g_win_event_hook) { UnhookWinEvent(g_win_event_hook); g_win_event_hook = NULL; }
    if (g_win_min_event_hook) { UnhookWinEvent(g_win_min_event_hook); g_win_min_event_hook = NULL; }
    g_win_event_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL,
                                       WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_win_min_event_hook = SetWinEventHook(EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND, NULL,
                                           WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

// === РАСКЛАДКА И АНАЛИЗ СЛОВ ===
inline const KeyDef* find_key_by_scan(DWORD scan) {
    return (scan < 128) ? g_scan_lut[scan] : nullptr;
}

HWND get_focused_hwnd() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return NULL;
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(GUITHREADINFO);
    return (GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, NULL), &gti) && gti.hwndFocus) ? gti.hwndFocus : hwnd;
}

ActiveLayout get_active_layout() {
    HWND h = get_focused_hwnd();
    if (!h) return ActiveLayout::En;
    HKL hkl = GetKeyboardLayout(GetWindowThreadProcessId(h, NULL));
    WORD lang = LOWORD(reinterpret_cast<UINT_PTR>(hkl)) & 0x3FF;
    if (lang == PRIMARY_LANG_RU) return ActiveLayout::Ru;
    if (lang == PRIMARY_LANG_EN) return ActiveLayout::En;
    return ActiveLayout::Other;
}

bool is_ru_layout_active() {
    return get_active_layout() == ActiveLayout::Ru;
}

HKL find_hkl_for_lang(WORD primary_lang) {
    int count = GetKeyboardLayoutList(0, NULL);
    if (count <= 0) return NULL;
    std::vector<HKL> layouts(count);
    count = GetKeyboardLayoutList(count, layouts.data());
    for (int i = 0; i < count; ++i) {
        if ((LOWORD(reinterpret_cast<UINT_PTR>(layouts[i])) & 0x3FF) == primary_lang) {
            return layouts[i];
        }
    }
    return NULL;
}

void switch_system_layout(bool to_ru) {
    HWND focus = get_focused_hwnd();
    HWND top   = GetForegroundWindow();
    HKL target = find_hkl_for_lang(to_ru ? PRIMARY_LANG_RU : PRIMARY_LANG_EN);

    if (target) {
        if (focus) PostMessageW(focus, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(target));
        if (top && top != focus) PostMessageW(top, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(target));
    } else {
        HWND dst = focus ? focus : top;
        if (dst && is_ru_layout_active() != to_ru) {
            PostMessageW(dst, WM_INPUTLANGCHANGEREQUEST, INPUTLANGCHANGE_FORWARD, 0);
        }
    }
    g_expect_layout_active = true;
    g_expect_layout_ru = to_ru;
    g_layout_switch_tick = GetTickCount64();
}

inline bool is_en_vowel(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
}

inline bool is_ru_vowel_key(char c) {
    return c == 'f' || c == 't' || c == '`' || c == 'b' || c == 'j' || c == 'e' || c == 's' || c == '\'' || c == '.' || c == 'z';
}

std::string extract_ids(const std::vector<TypedKey>& word) {
    std::string s;
    s.reserve(word.size());
    for (const auto& k : word) s.push_back(k.def->id);
    return s;
}

bool is_plausible_ru(const std::string& s) {
    if (s.empty() || s[0] == ']' || s[0] == 'm' || s[0] == 's' || s[0] == '/') return false;
    if (s[0] == '.' && s.size() >= 2) {
        const char c1 = s[1];
        if (is_ru_vowel_key(c1) || c1 == 'x' || c1 == 'i' || c1 == 'o' || c1 == 'w' || c1 == 'q' || c1 == ']' || c1 == 'm') {
            return false;
        }
        if (s.size() >= 3) {
            if (c1 == 'd' && s[2] != 't') return false;
            if (c1 == 'c' && s[2] != 'n') return false;
            if (c1 == 'v' && s[2] != 'j') return false;
        }
    }
    bool has_v = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '/') return false;
        if (is_ru_vowel_key(c)) {
            has_v = true;
            if (i + 1 < s.size() && (s[i + 1] == 's' || s[i + 1] == 'm')) return false;
        }
    }
    if (!has_v) return false;
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        if (is_bad_ru_bigram(s[i], s[i + 1])) return false;
    }
    return true;
}

bool is_plausible_en(const std::string& s) {
    if (s.empty()) return false;
    bool has_v = false;
    for (char c : s) {
        if (c < 'a' || c > 'z') return false;
        if (is_en_vowel(c)) has_v = true;
    }
    if (!has_v) return false;
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        if (is_bad_en_bigram(s[i], s[i + 1])) return false;
    }
    return true;
}

bool is_builtin_en_word(const std::string& s) {
    if (s == "abc") return true;
    static const char* PREFIXES[] = {
        "web", "clip", "upb", "blitz", "waltz", "hertz", "quartz",
        "enzy", "benz", "bronze", "frenzy", "abnorm", "dropb", "cupb", "upfront"
    };
    for (const char* p : PREFIXES) {
        const size_t n = std::strlen(p);
        if (s.size() >= n && s.compare(0, n, p) == 0) return true;
    }
    return false;
}

bool is_common_path_segment(const std::string& s) {
    static const char* DIRS[] = {
        "db", "src", "pkg", "cmd", "tmp", "mnt", "cfg", "usr", "etc", "var", "opt", "dev", "lib", "bin",
        "doc", "img", "btn", "txt", "xml", "pdf", "csv", "sql", "log", "yml", "env", "css", "jsx", "tsx",
        "svg", "png", "jpg", "gif", "zip", "tar", "dll", "exe", "dmg"
    };
    for (const char* d : DIRS) {
        if (s == d) return true;
    }
    return false;
}

bool is_ru_word_ending_with_dot(const std::string& s, bool after_en_word) {
    if (s.size() < 3 || s.back() != '.') return false;
    const std::string prefix = s.substr(0, s.size() - 1);
    if (!is_plausible_ru(s)) return false;
    if (is_builtin_en_word(prefix)) return false;

    if (prefix.size() == 2) {
        static const char* UNCONDITIONAL_UYU[] = {"le", "re", "ce", "ve", "ye", "ge", "xe", "ie"};
        for (const char* w : UNCONDITIONAL_UYU) {
            if (prefix == w) return true;
        }
        if (!after_en_word && (prefix == "he" || prefix == "be")) return true;
        return !is_plausible_en(prefix);
    }

    if (!is_plausible_en(prefix)) return true;

    const char prev = prefix[prefix.size() - 2];
    const char last = prefix.back();
    const bool prev_pure_en_vowel = (prev == 'a' || prev == 'e' || prev == 'i' || prev == 'o' || prev == 'u');
    if (last == 'f' && !(prev_pure_en_vowel || prev == 'l' || prev == 'r' || prev == 'f')) {
        return true;
    }
    if (last == 't' && (prev == 'd' || prev == 'g' || prev == 'j' || prev == 'k' ||
                        prev == 'm' || prev == 'v' || prev == 'w' || prev == 'z')) {
        return true;
    }
    return false;
}

bool should_auto_switch(const std::vector<TypedKey>& word, bool is_ru) {
    if (word.size() < 2) return false;
    std::string s = extract_ids(word);

    if (!is_ru) {
        if (g_en_exc_prefixes.count(s) || is_builtin_en_word(s) || !is_plausible_ru(s)) return false;
        // Знак с Shift в конце слова («Note:», «https:», «{», «C:») — это пунктуация, а не русская буква
        const TypedKey& last = word.back();
        if (last.shift && !last.def->en_is_letter) return false;

        for (char c : s) if (c == '[' || c == ']' || c == ';' || c == '`') return true;
        if (s[0] == '\'' || s[0] == ',') return true;

        if (s.size() >= 3) {
            for (size_t i = 1; i + 1 < s.size(); ++i)
                if (s[i] == ',' || s[i] == '.') return true;
            if ((s.back() == ',' || s.back() == '\'') && !is_plausible_en(s.substr(0, s.size() - 1))) return true;
            for (size_t i = 0; i + 1 < s.size(); ++i)
                if (is_bad_en_bigram(s[i], s[i + 1])) return true;
            for (size_t i = 0; i + 2 < s.size(); ++i)
                if (is_bad_en_trigram(s[i], s[i + 1], s[i + 2])) return true;
        }
        // 5 согласных подряд (вместо 4), чтобы не ломать английские слова http, html, nights, lights, strength
        if (s.size() >= 5) {
            bool any_v = false;
            for (size_t i = s.size() - 5; i < s.size(); ++i) if (is_en_vowel(s[i])) any_v = true;
            if (!any_v) return true;
        }
    } else {
        if (g_ru_exc_prefixes.count(s) || !is_plausible_en(s)) return false;
        if (s[0] == 'm' || s[0] == ']' || s[0] == 's') return true;
        for (size_t i = 0; i + 1 < s.size(); ++i)
            if (is_bad_ru_bigram(s[i], s[i + 1])) return true;
        for (size_t i = 0; i + 2 < s.size(); ++i)
            if (is_bad_ru_trigram(s[i], s[i + 1], s[i + 2])) return true;
    }
    return false;
}

// === ОТПРАВКА ВВОДА ===
inline wchar_t resolve_typed_char(const TypedKey& k, bool to_ru) {
    if (to_ru) {
        bool upper = k.def->ru_is_letter ? (k.shift ^ k.caps) : k.shift;
        return upper ? k.def->ru_up : k.def->ru_low;
    } else {
        bool upper = k.def->en_is_letter ? (k.shift ^ k.caps) : k.shift;
        return upper ? k.def->en_up : k.def->en_low;
    }
}

void push_key_tap(std::vector<INPUT>& in, WORD vk, WORD scan, DWORD base_flags) {
    INPUT down = {}, up = {};
    down.type = INPUT_KEYBOARD;
    down.ki.wVk = vk;
    down.ki.wScan = scan;
    down.ki.dwFlags = base_flags;
    up = down;
    up.ki.dwFlags = base_flags | KEYEVENTF_KEYUP;
    in.push_back(down);
    in.push_back(up);
}

void push_release_shifts(std::vector<INPUT>& in, bool& rel_l, bool& rel_r) {
    rel_l = g_phys_lshift.load(std::memory_order_relaxed) || ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0);
    rel_r = g_phys_rshift.load(std::memory_order_relaxed) || ((GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0);
    if (rel_l) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_LSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        in.push_back(rel);
    }
    if (rel_r) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_RSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        in.push_back(rel);
    }
}

void push_restore_phys_shifts(std::vector<INPUT>& in) {
    if (g_phys_lshift.load(std::memory_order_relaxed)) {
        INPUT dn = {}; dn.type = INPUT_KEYBOARD; dn.ki.wVk = VK_LSHIFT;
        in.push_back(dn);
    }
    if (g_phys_rshift.load(std::memory_order_relaxed)) {
        INPUT dn = {}; dn.type = INPUT_KEYBOARD; dn.ki.wVk = VK_RSHIFT;
        in.push_back(dn);
    }
}

void replace_word_fast(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs = 0, bool add_space = false) {
    if (seq.empty()) return;
    std::vector<INPUT> in;
    int total_bs = static_cast<int>(seq.size()) + extra_bs;
    if (total_bs < 0) total_bs = 0;
    in.reserve((total_bs + seq.size() + 5) * 2);

    bool rel_l = false, rel_r = false;
    push_release_shifts(in, rel_l, rel_r);
    for (int i = 0; i < total_bs; ++i) push_key_tap(in, VK_BACK, 0, 0);
    for (const auto& k : seq) {
        push_key_tap(in, 0, resolve_typed_char(k, to_ru), KEYEVENTF_UNICODE);
    }
    if (add_space) push_key_tap(in, 0, L' ', KEYEVENTF_UNICODE);
    // Восстанавливаем Shift, если пользователь продолжает удерживать его пальцем (например, печатая КАПСОМ)
    push_restore_phys_shifts(in);

    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    switch_system_layout(to_ru);
}

void send_single_unicode_char(wchar_t ch) {
    std::vector<INPUT> in;
    in.reserve(6);
    bool rel_l = false, rel_r = false;
    push_release_shifts(in, rel_l, rel_r);
    push_key_tap(in, 0, ch, KEYEVENTF_UNICODE);
    push_restore_phys_shifts(in);
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

void flush_pending_replace() {
    if (!g_pending_replace.active) return;
    ReplaceJob job = std::move(g_pending_replace);
    g_pending_replace.active = false;
    g_pending_replace.seq.clear();
    g_pending_replace.target_hwnd = NULL;
    if (job.target_hwnd && GetForegroundWindow() != job.target_hwnd) return;
    replace_word_fast(job.seq, job.to_ru, job.extra_bs, job.add_space);
}

void schedule_replace(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs = 0, bool add_space = false) {
    flush_pending_replace();
    g_pending_replace.seq = seq;
    g_pending_replace.to_ru = to_ru;
    g_pending_replace.extra_bs = extra_bs;
    g_pending_replace.add_space = add_space;
    g_pending_replace.target_hwnd = GetForegroundWindow();
    g_pending_replace.active = true;
    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_DO_REPLACE, 0, 0);
}

// === БУФЕР ОБМЕНА И ПЕРЕВОД ВЫДЕЛЕНИЯ ===
struct ClipFormatEntry {
    UINT format = 0;
    std::vector<BYTE> data;
};

bool is_hglobal_clipboard_format(UINT fmt) {
    if (fmt == CF_UNICODETEXT || fmt == CF_TEXT || fmt == CF_OEMTEXT ||
        fmt == CF_DIB || fmt == CF_DIBV5 || fmt == CF_HDROP) {
        return true;
    }
    if (fmt >= 0xC000 && fmt <= 0xFFFF) {
        // Разрешаем только известные безопасные HGLOBAL-форматы (исключаем OLE/IStream/приватные хендлы)
        wchar_t name[128] = {0};
        if (GetClipboardFormatNameW(fmt, name, 127) <= 0) return false;
        std::wstring low = to_lower_w(name);
        static const wchar_t* SAFE_FORMATS[] = {
            L"png", L"jfif", L"gif", L"html format", L"rich text format",
            L"rich text format without objects", L"preferred dropeffect",
            L"uniformresourcelocator", L"uniformresourcelocatorw",
            L"filename", L"filenamew", L"csv",
            L"text/html", L"image/png", L"image/jpeg"
        };
        for (const wchar_t* sf : SAFE_FORMATS) {
            if (low == sf) return true;
        }
    }
    return false;
}

bool open_clipboard_retry(int retries = 6, int delay_ms = 10) {
    for (int i = 0; i < retries; ++i) {
        if (OpenClipboard(g_msg_hwnd)) return true;
        Sleep(delay_ms);
    }
    return false;
}

std::vector<ClipFormatEntry> snapshot_clipboard() {
    std::vector<ClipFormatEntry> snap;
    if (!open_clipboard_retry()) return snap;
    constexpr size_t MAX_TOTAL_BYTES = 32 * 1024 * 1024;
    size_t total = 0;
    UINT fmt = 0;
    while ((fmt = EnumClipboardFormats(fmt)) != 0) {
        if (!is_hglobal_clipboard_format(fmt)) continue;
        HANDLE hData = GetClipboardData(fmt);
        if (!hData || GlobalFlags(hData) == GMEM_INVALID_HANDLE) continue;
        SIZE_T sz = GlobalSize(hData);
        if (sz == 0 || total + sz > MAX_TOTAL_BYTES) continue;
        if (const void* p = GlobalLock(hData)) {
            ClipFormatEntry entry;
            entry.format = fmt;
            entry.data.resize(sz);
            std::memcpy(entry.data.data(), p, sz);
            GlobalUnlock(hData);
            total += sz;
            snap.push_back(std::move(entry));
        }
    }
    CloseClipboard();
    return snap;
}

void restore_clipboard_snapshot(const std::vector<ClipFormatEntry>& snap, DWORD expected_seq) {
    if (GetClipboardSequenceNumber() != expected_seq) return;
    if (!open_clipboard_retry()) return;
    if (GetClipboardSequenceNumber() != expected_seq) {
        CloseClipboard();
        return;
    }
    if (!EmptyClipboard()) {
        CloseClipboard();
        return;
    }
    for (const auto& entry : snap) {
        if (entry.data.empty()) continue;
        if (HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, entry.data.size())) {
            if (void* pMem = GlobalLock(hGlob)) {
                std::memcpy(pMem, entry.data.data(), entry.data.size());
                GlobalUnlock(hGlob);
                if (!SetClipboardData(entry.format, hGlob)) {
                    GlobalFree(hGlob);
                }
            } else {
                GlobalFree(hGlob);
            }
        }
    }
    CloseClipboard();
}

std::wstring get_clipboard_text() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !open_clipboard_retry()) return L"";
    std::wstring text;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(hData))) {
            text = p;
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return text;
}

bool set_clipboard_text(const std::wstring& text) {
    if (!open_clipboard_retry()) return false;
    bool ok = false;
    if (EmptyClipboard()) {
        if (text.empty()) {
            ok = true;
        } else {
            size_t size = (text.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, size)) {
                if (void* pMem = GlobalLock(hGlob)) {
                    std::memcpy(pMem, text.c_str(), size);
                    GlobalUnlock(hGlob);
                    if (SetClipboardData(CF_UNICODETEXT, hGlob)) {
                        ok = true;
                    } else {
                        GlobalFree(hGlob);
                    }
                } else {
                    GlobalFree(hGlob);
                }
            }
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring convert_wstring_smart(const std::wstring& str, bool& out_to_ru) {
    int en = 0, ru = 0;
    for (wchar_t c : str) {
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z')) en++;
        else if ((c >= 0x0410 && c <= 0x044F) || c == 0x0401 || c == 0x0451) ru++;
    }
    bool to_ru = (en >= ru && en > 0) ? true : (ru > 0 ? false : !is_ru_layout_active());
    out_to_ru = to_ru;

    std::wstring out;
    out.reserve(str.size());
    for (wchar_t c : str) {
        wchar_t mapped = c;
        if (to_ru) {
            if (c < 128 && g_en_to_ru_ascii[c]) mapped = g_en_to_ru_ascii[c];
        } else {
            if (c >= 0x0400 && c < 0x0460 && g_ru_to_en_cyr[c - 0x0400]) {
                mapped = g_ru_to_en_cyr[c - 0x0400];
            } else if (c == 0x2116) {
                mapped = L'#';
            } else if (c == L'.') {
                mapped = L'/';
            } else if (c == L',') {
                mapped = L'?';
            }
        }
        out.push_back(mapped);
    }
    return out;
}

DWORD WINAPI SelectionSwitchThread(LPVOID) {
    if (InterlockedCompareExchange(&g_sel_thread_running, 1, 0) != 0) return 0;

    std::vector<ClipFormatEntry> old_clip = snapshot_clipboard();
    DWORD seq_before = GetClipboardSequenceNumber();

    std::vector<INPUT> copy_in;
    if (GetAsyncKeyState(VK_LSHIFT) & 0x8000) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_LSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        copy_in.push_back(rel);
    }
    if (GetAsyncKeyState(VK_RSHIFT) & 0x8000) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_RSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        copy_in.push_back(rel);
    }
    INPUT ctrl_d = {}, ctrl_u = {};
    ctrl_d.type = INPUT_KEYBOARD; ctrl_d.ki.wVk = VK_CONTROL;
    ctrl_u = ctrl_d; ctrl_u.ki.dwFlags = KEYEVENTF_KEYUP;
    copy_in.push_back(ctrl_d);
    push_key_tap(copy_in, 'C', 0, 0);
    copy_in.push_back(ctrl_u);
    SendInput(static_cast<UINT>(copy_in.size()), copy_in.data(), sizeof(INPUT));

    bool changed = false;
    for (int i = 0; i < 25; ++i) {
        Sleep(10);
        if (GetClipboardSequenceNumber() != seq_before) {
            changed = true;
            break;
        }
    }

    if (changed) {
        DWORD seq_after_copy = GetClipboardSequenceNumber();
        std::wstring sel = get_clipboard_text();
        if (!sel.empty()) {
            bool to_ru = false;
            std::wstring conv = convert_wstring_smart(sel, to_ru);
            bool has_newline = (conv.find(L'\n') != std::wstring::npos || conv.find(L'\r') != std::wstring::npos);

            if (conv.size() <= 80 && !has_newline) {
                restore_clipboard_snapshot(old_clip, seq_after_copy);
                std::vector<INPUT> in;
                in.reserve(conv.size() * 2 + 4);
                bool rel_l = false, rel_r = false;
                push_release_shifts(in, rel_l, rel_r);
                for (wchar_t ch : conv) {
                    push_key_tap(in, 0, ch, KEYEVENTF_UNICODE);
                }
                push_restore_phys_shifts(in);
                SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
                // Сброс буферов, переключение раскладки и звук выполняем в UI-потоке строго в правильном порядке
                if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_SELECTION_DONE, to_ru ? 1 : 0, 0);
            } else {
                // Длинный или многострочный текст вставляем целиком через Ctrl+V (не нажимает Enter в чатах)
                if (set_clipboard_text(conv)) {
                    DWORD seq_after_write = GetClipboardSequenceNumber();
                    std::vector<INPUT> paste_in;
                    paste_in.push_back(ctrl_d);
                    push_key_tap(paste_in, 'V', 0, 0);
                    paste_in.push_back(ctrl_u);
                    SendInput(static_cast<UINT>(paste_in.size()), paste_in.data(), sizeof(INPUT));
                    // 240 мс для тяжёлых Electron-приложений (VS Code, Discord, Slack, Chrome)
                    Sleep(240);
                    restore_clipboard_snapshot(old_clip, seq_after_write);
                    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_SELECTION_DONE, to_ru ? 1 : 0, 0);
                } else {
                    restore_clipboard_snapshot(old_clip, seq_after_copy);
                }
            }
        } else {
            restore_clipboard_snapshot(old_clip, seq_after_copy);
        }
    }
    InterlockedExchange(&g_sel_thread_running, 0);
    return 0;
}

void perform_manual_switch(bool from_double_shift) {
    // 1. В Игровом режиме переводим всю набранную фразу целиком (включая знаки ! ? : " ;)
    if (!g_auto_enabled && !g_sentence.empty()) {
        g_sentence_is_ru = !g_sentence_is_ru;
        g_word_is_ru = g_sentence_is_ru;
        g_last_word_is_ru = g_sentence_is_ru;
        schedule_replace(g_sentence, g_sentence_is_ru);
        post_play_effect(1);
        return;
    }
    // 2. В Авто-режиме переводим текущее слово
    if (!g_word.empty()) {
        g_ignore_current = true;
        g_word_is_ru = !g_word_is_ru;
        schedule_replace(g_word, g_word_is_ru);
        post_play_effect(1);
        return;
    }
    // 3. Если только что нажали Пробел в Авто-режиме — переводим последнее слово, не ломая предыдущие слова другой раскладки
    if (!g_last_word.empty()) {
        g_last_word_is_ru = !g_last_word_is_ru;
        schedule_replace(g_last_word, g_last_word_is_ru);
        post_play_effect(1);
        return;
    }
    if (!g_sentence.empty()) {
        g_sentence_is_ru = !g_sentence_is_ru;
        schedule_replace(g_sentence, g_sentence_is_ru);
        post_play_effect(1);
        return;
    }
    // 4. Если буферы набора пусты: если это реальное окно 3D-игры и нажат 2xShift (бег/присед без чата), не шлём лишний Ctrl+C
    if (from_double_shift && g_is_game_window_active.load(std::memory_order_relaxed)) {
        return;
    }
    if (HANDLE h = CreateThread(NULL, 0, SelectionSwitchThread, NULL, 0, NULL)) CloseHandle(h);
}

inline bool is_media_or_browser_vk(DWORD vk) {
    return (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2);
}

// === ХУК КЛАВИАТУРЫ ===
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        KBDLLHOOKSTRUCT* p = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (p->flags & LLKHF_INJECTED) return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);

        if (g_pending_replace.active && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
            flush_pending_replace();
        }

        // Игнорируем мультимедийные клавиши и колесо громкости (чтобы scanCode громкости 46/48/32 не воспринимался как c/b/d)
        if (is_media_or_browser_vk(p->vkCode)) {
            return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
        }

        bool is_lshift = (p->vkCode == VK_LSHIFT);
        bool is_rshift = (p->vkCode == VK_RSHIFT);
        bool is_shift  = (is_lshift || is_rshift || p->vkCode == VK_SHIFT);

        if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
            if (is_lshift) g_phys_lshift.store(false, std::memory_order_relaxed);
            if (is_rshift) g_phys_rshift.store(false, std::memory_order_relaxed);
            if (p->vkCode == VK_SHIFT) {
                g_phys_lshift.store(false, std::memory_order_relaxed);
                g_phys_rshift.store(false, std::memory_order_relaxed);
            }

            if (is_shift) {
                g_shift_is_down = false;
                // 2xShift всегда активен как базовая функция (и в Авто-режиме S, и в Игровом режиме G)
                ULONGLONG now = GetTickCount64();
                if (g_shift_pressed_alone && (now - g_shift_down_time <= 350)) {
                    if (g_last_shift_up_time > 0 &&
                        g_cur_shift_vk == g_last_shift_vk &&
                        (now - g_last_shift_up_time <= 400)) {
                        reset_shift_detector();
                        perform_manual_switch(true);
                    } else {
                        g_last_shift_up_time = now;
                        g_last_shift_vk = g_cur_shift_vk;
                    }
                } else {
                    reset_shift_detector();
                }
                g_shift_pressed_alone = false;
            }
            return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
        }

        if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
            if (is_lshift) g_phys_lshift.store(true, std::memory_order_relaxed);
            if (is_rshift) g_phys_rshift.store(true, std::memory_order_relaxed);

            bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = g_phys_lshift.load(std::memory_order_relaxed) ||
                         g_phys_rshift.load(std::memory_order_relaxed) ||
                         ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
            bool alt   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            bool win   = ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;

            if (is_shift) {
                if (alt || ctrl || win) {
                    // Ручная смена раскладки пользователем (Alt+Shift / Ctrl+Shift) — сбрасываем буферы
                    reset_buffers();
                    reset_shift_detector();
                } else if (!g_shift_is_down) {
                    g_shift_down_time = GetTickCount64();
                    g_cur_shift_vk = p->vkCode;
                    g_shift_is_down = true;
                    g_shift_pressed_alone = true;
                }
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            // Любая другая клавиша отменяет одиночное нажатие Shift
            reset_shift_detector();

            // Горячие клавиши управления F8 (игнорируем сочетания с клавишей Win)
            if (p->vkCode == VK_F8 && !win) {
                if (ctrl && shift) { PostMessageW(g_msg_hwnd, WM_CLOSE, 0, 0); return 1; }
                if (ctrl && !shift && !alt) {
                    // Ctrl+F8: включить Умный автоматический режим
                    g_work_mode.store(WORK_MODE_SMART, std::memory_order_relaxed);
                    save_settings();
                    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_FOREGROUND_CHECK, reinterpret_cast<WPARAM>(GetForegroundWindow()), 1);
                    return 1;
                }
                if (shift && !ctrl && !alt) {
                    g_auto_enabled = !g_auto_enabled;
                    g_work_mode.store(g_auto_enabled ? WORK_MODE_AUTO : WORK_MODE_GAME, std::memory_order_relaxed);
                    save_settings();
                    reset_buffers();
                    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_UPDATE_TRAY, 0, 0);
                    post_play_effect(g_auto_enabled ? 2 : 3);
                    return 1;
                }
                if (alt && !ctrl && !shift) {
                    int cur = g_sound_mode.load(std::memory_order_relaxed);
                    if (cur != 0) {
                        g_last_active_sound_mode.store(cur, std::memory_order_relaxed);
                        g_sound_mode.store(0, std::memory_order_relaxed);
                    } else {
                        g_sound_mode.store(g_last_active_sound_mode.load(std::memory_order_relaxed), std::memory_order_relaxed);
                        post_play_effect(2);
                    }
                    save_settings();
                    return 1;
                }
                if (!ctrl && !shift && !alt) { perform_manual_switch(false); return 1; }
            }

            if (p->vkCode == VK_CONTROL || p->vkCode == VK_LCONTROL || p->vkCode == VK_RCONTROL ||
                p->vkCode == VK_MENU || p->vkCode == VK_LMENU || p->vkCode == VK_RMENU) {
                if (shift) reset_buffers(); // Ctrl+Shift или Alt+Shift
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }
            if (p->vkCode == VK_CAPITAL) {
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            HWND hwnd = GetForegroundWindow();
            ULONGLONG now = GetTickCount64();
            if (hwnd != g_last_hwnd || (now - g_last_tick > 8000)) {
                reset_buffers();
                if (hwnd != g_last_hwnd && g_msg_hwnd) {
                    PostMessageW(g_msg_hwnd, WM_FOREGROUND_CHECK, reinterpret_cast<WPARAM>(hwnd), 0);
                }
                if (!g_file_check_posted && g_msg_hwnd && (now - g_last_file_check_tick > 1000)) {
                    if (PostMessageW(g_msg_hwnd, WM_CHECK_FILES, 0, 0)) {
                        g_file_check_posted = true;
                        g_last_file_check_tick = now;
                    }
                }
            }
            g_last_hwnd = hwnd;
            g_last_tick = now;

            if (ctrl || alt || win ||
                p->vkCode == VK_LEFT || p->vkCode == VK_RIGHT || p->vkCode == VK_UP || p->vkCode == VK_DOWN ||
                p->vkCode == VK_HOME || p->vkCode == VK_END || p->vkCode == VK_PRIOR || p->vkCode == VK_NEXT ||
                p->vkCode == VK_INSERT || p->vkCode == VK_DELETE || p->vkCode == VK_RETURN ||
                p->vkCode == VK_TAB || p->vkCode == VK_ESCAPE) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            if (p->vkCode == VK_BACK) {
                g_last_was_en_shift_punct = false;
                g_dot_after_en = false;
                if (!g_word.empty()) {
                    g_word.pop_back();
                    if (g_word.empty()) g_ignore_current = false;
                } else if (!g_last_word.empty()) {
                    TypedKey back_tk = g_last_word.back();
                    g_last_word.pop_back();
                    // Если стёрли пробел после слова, возвращаем слово в редактируемый буфер (без повторного автосвитча)
                    if (back_tk.def->id == ' ' && !g_last_word.empty() && g_last_word.back().def->id != ' ') {
                        g_word = std::move(g_last_word);
                        g_last_word.clear();
                        g_word_is_ru = g_last_word_is_ru;
                        g_ignore_current = true;
                    }
                }
                if (!g_sentence.empty()) g_sentence.pop_back();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            if (p->vkCode == VK_SPACE) {
                g_last_was_en_shift_punct = false;
                g_dot_after_en = false;
                if (get_active_layout() == ActiveLayout::Other && !g_expect_layout_active) {
                    reset_buffers();
                    return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
                }
                bool switched = false;
                if (g_auto_enabled && !g_ignore_current && !g_word.empty()) {
                    std::string s = extract_ids(g_word);
                    bool single_upper = (g_word.size() == 1 && g_word[0].shift);
                    bool after_en_word = (g_has_sentence_lang_history && g_prev_word_was_en);
                    bool block_single_after_en = (g_word.size() == 1 && after_en_word);

                    bool is_ru_dot_word = (!g_word_is_ru && !g_word.back().shift &&
                                           is_ru_word_ending_with_dot(s, after_en_word) &&
                                           !g_en_exc_exact.count(s.substr(0, s.size() - 1)));
                    bool is_known_ru = (RU_SHORT_WORDS_BY_KEY.count(s) || g_ru_exc_exact.count(s) || is_ru_dot_word);
                    bool is_known_en = (EN_SHORT_WORDS_BY_KEY.count(s) ||
                                        (s.size() >= 3 && g_en_exc_exact.count(s) && !is_plausible_ru(s)));

                    if (!g_word_is_ru && !single_upper && !block_single_after_en &&
                        is_known_ru && !g_en_exc_exact.count(s)) {
                        g_word_is_ru = g_sentence_is_ru = true;
                        schedule_replace(g_word, true, 0, true);
                        post_play_effect(1);
                        switched = true;
                    } else if (g_word_is_ru && is_known_en && !g_ru_exc_exact.count(s)) {
                        g_word_is_ru = g_sentence_is_ru = false;
                        schedule_replace(g_word, false, 0, true);
                        post_play_effect(1);
                        switched = true;
                    }
                }
                if (const KeyDef* sp = find_key_by_scan(SCAN_CODE_SPACE)) {
                    TypedKey sp_tk = {sp, false, false};
                    if (!g_sentence.empty()) push_sentence_key(sp_tk);
                    if (!g_word.empty()) {
                        g_has_sentence_lang_history = true;
                        g_prev_word_was_en = !g_word_is_ru;
                        g_last_word = g_word;
                        g_last_word.push_back(sp_tk);
                        g_last_word_is_ru = g_word_is_ru;
                    } else if (!g_last_word.empty()) {
                        g_last_word.push_back(sp_tk);
                    }
                }
                g_word.clear();
                g_ignore_current = false;
                return switched ? 1 : CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            // Расширенные клавиши (Numpad /, стрелки, мультимедиа) не являются буквенными клавишами основного блока
            if (p->flags & LLKHF_EXTENDED) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            const KeyDef* kd = find_key_by_scan(p->scanCode);
            if (!kd) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            bool caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
            ActiveLayout sys_layout = get_active_layout();

            if (g_expect_layout_active) {
                bool matched = (g_expect_layout_ru && sys_layout == ActiveLayout::Ru) ||
                               (!g_expect_layout_ru && sys_layout == ActiveLayout::En);
                if (matched || (now - g_layout_switch_tick > 250)) {
                    g_expect_layout_active = false;
                }
            }
            // Третья раскладка (украинская, белорусская, казахская, немецкая, французская и т.п.) — не вмешиваемся
            if (sys_layout == ActiveLayout::Other && !g_expect_layout_active) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            bool sys_ru = (sys_layout == ActiveLayout::Ru);
            bool effective_ru = g_expect_layout_active ? g_expect_layout_ru : sys_ru;

            if (g_word.empty()) g_word_is_ru = effective_ru;
            else if (!g_ignore_current && !g_expect_layout_active && sys_ru != g_word_is_ru) {
                // Пользователь сменил раскладку системным сочетанием (например Win+Space)
                g_word.clear();
                g_dot_after_en = false;
                g_word_is_ru = sys_ru;
            }
            if (g_sentence.empty()) g_sentence_is_ru = effective_ru;

            bool prev_was_en_shift_punct = g_last_was_en_shift_punct;
            g_last_was_en_shift_punct = false;

            TypedKey tk = {kd, shift, caps};
            push_sentence_key(tk);

            if (g_dot_after_en) {
                g_dot_after_en = false;
                g_ignore_current = true;
            }

            // Цифровой ряд и символы (\, -, =, !, ?, @, #, $, ^): сохраняем во фразе g_sentence, но не ломаем слова типа cs2 / snake_case
            if (!kd->is_word_key) {
                g_last_word.clear();
                if ((!shift && kd->id >= '0' && kd->id <= '9') || kd->id == '-') {
                    // Токен с цифрой/дефисом/подчёркиванием (cs2, utf-8, my_var, ghbdtn123) — без автосвитча, но доступен для 2xShift/F8
                    g_word.push_back(tk);
                    g_ignore_current = true;
                } else {
                    g_word.clear();
                    g_ignore_current = false;
                }
                if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                    send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                    switch_system_layout(g_expect_layout_ru);
                    return 1;
                }
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            // Слэш в начале команды (/tp, /help) или внутри URL/пути (a/b)
            if (kd->id == '/') {
                bool slash_cmd = (!g_word_is_ru && g_word.empty());
                g_last_word.clear();
                g_word.clear();
                g_ignore_current = slash_cmd; // Команды вида /spawn не переключаются автоматически до пробела
                if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                    send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                    switch_system_layout(g_expect_layout_ru);
                    return 1;
                }
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            // Знак пунктуации с Shift в EN-раскладке после строчной EN-буквы/слова (Note:, https:, key:val, std::cout, dict{a})
            if (!g_word_is_ru && shift && !kd->en_is_letter) {
                if (!g_word.empty()) {
                    std::string cur = extract_ids(g_word);
                    bool prev_lower = !g_word.back().shift;
                    bool en_like = is_plausible_en(cur) || g_en_exc_exact.count(cur) ||
                                   g_en_exc_prefixes.count(cur) || is_builtin_en_word(cur) ||
                                   (cur.size() == 1 && cur[0] >= 'a' && cur[0] <= 'z');
                    if (prev_lower && en_like) {
                        g_last_word.clear();
                        g_word.clear();
                        g_ignore_current = false;
                        g_last_was_en_shift_punct = true;
                        if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                            send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                            switch_system_layout(g_expect_layout_ru);
                            return 1;
                        }
                        return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
                    }
                } else if (prev_was_en_shift_punct) {
                    g_last_word.clear();
                    g_last_was_en_shift_punct = true;
                    if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                        send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                        switch_system_layout(g_expect_layout_ru);
                        return 1;
                    }
                    return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
                }
            }

            // Точка в EN-раскладке: после валидного EN-слова сохраняем в g_word с флагом g_dot_after_en,
            // чтобы на пробеле поймать русские слова на «-ю» (играю, знаю, умею, дую...),
            // а на следующей букве защитить имена файлов/расширения (index.html, app.tsx, icon.svg, re.match).
            if (!g_word_is_ru && kd->id == '.' && !shift && !g_word.empty() && !g_ignore_current) {
                std::string cur = extract_ids(g_word);
                if (is_plausible_en(cur) || g_en_exc_exact.count(cur) || is_builtin_en_word(cur) || is_common_path_segment(cur)) {
                    g_last_word.clear();
                    g_word.push_back(tk);
                    g_dot_after_en = true;
                    if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                        send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                        switch_system_layout(g_expect_layout_ru);
                        return 1;
                    }
                    return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
                }
            }

            g_last_word.clear();
            g_word.push_back(tk);

            if (g_auto_enabled && !g_ignore_current && should_auto_switch(g_word, g_word_is_ru)) {
                g_word_is_ru = !g_word_is_ru;
                g_sentence_is_ru = g_word_is_ru;
                g_ignore_current = true;
                schedule_replace(g_word, g_word_is_ru, -1, false);
                post_play_effect(1);
                return 1;
            }

            // Если раскладка окна ещё не успела переключиться после недавнего автосвитча — допечатываем букву в нужной раскладке без сбоев
            if (g_expect_layout_active && sys_ru != g_expect_layout_ru) {
                send_single_unicode_char(resolve_typed_char(tk, g_expect_layout_ru));
                switch_system_layout(g_expect_layout_ru);
                return 1;
            }
        }
    }
    return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
}

// === КОМПАКТНОЕ МЕНЮ ТРЕЯ И ОКНО СООБЩЕНИЙ ===
void show_tray_menu(HWND hwnd) {
    HMENU hMenu      = CreatePopupMenu();
    HMENU hSoundMenu = CreatePopupMenu();
    HMENU hFilesMenu = CreatePopupMenu();

    int wm = g_work_mode.load(std::memory_order_relaxed);
    int sm = g_sound_mode.load(std::memory_order_relaxed);
    bool autostart = is_autostart_enabled();

    AppendMenuW(hMenu, MF_STRING, ID_TRAY_MODE_SMART, L"Умный режим\tCtrl+F8");
    // Показываем Shift+F8 только на пункте, в который переключит сочетание (без дублирования на обоих)
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_MODE_AUTO,  g_auto_enabled ? L"Авто (S)" : L"Авто (S)\tShift+F8");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_MODE_GAME,  g_auto_enabled ? L"Игровой (G)\tShift+F8" : L"Игровой (G)");
    CheckMenuRadioItem(hMenu, ID_TRAY_MODE_SMART, ID_TRAY_MODE_GAME, ID_TRAY_MODE_SMART + wm, MF_BYCOMMAND);

    AppendMenuW(hSoundMenu, MF_STRING, ID_TRAY_SND_OFF,      L"Выкл\tAlt+F8");
    AppendMenuW(hSoundMenu, MF_STRING, ID_TRAY_SND_BUILTIN,  L"Встроенный");
    AppendMenuW(hSoundMenu, MF_STRING, ID_TRAY_SND_MODEONLY, L"Только режимы");
    AppendMenuW(hSoundMenu, MF_STRING, ID_TRAY_SND_CUSTOM,   L"Свои (.wav)");
    AppendMenuW(hSoundMenu, MF_STRING, ID_TRAY_SND_WIN,      L"Windows");
    CheckMenuRadioItem(hSoundMenu, ID_TRAY_SND_OFF, ID_TRAY_SND_WIN, ID_TRAY_SND_OFF + sm, MF_BYCOMMAND);

    AppendMenuW(hFilesMenu, MF_STRING, ID_TRAY_OPEN_EXC,   L"Исключения (exceptions.txt)");
    AppendMenuW(hFilesMenu, MF_STRING, ID_TRAY_OPEN_GAMES, L"Игры и IDE (games.txt)");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSoundMenu), L"Звук");
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hFilesMenu), L"Списки");
    AppendMenuW(hMenu, MF_STRING | (autostart ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_AUTOSTART, L"Автозапуск с Windows");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Выход\tCtrl+Shift+F8");

    HWND cur_fg = GetForegroundWindow();
    if (!is_transient_foreground_window(cur_fg)) {
        g_last_real_hwnd = cur_fg;
    }

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_BOTTOMALIGN | TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu); // Автоматически освобождает вложенные подменю hSoundMenu и hFilesMenu
}

void reinstall_keyboard_hook_if_needed() {
    HINSTANCE hInst = GetModuleHandleW(NULL);
    HHOOK fresh = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInst, 0);
    if (fresh) {
        if (g_kbd_hook) UnhookWindowsHookEx(g_kbd_hook);
        g_kbd_hook = fresh;
    }
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_wm_taskbar_created && g_wm_taskbar_created != 0) {
        add_tray_icon();
        return 0;
    }

    switch (msg) {
        case WM_INPUT: {
            BYTE buf[128];
            UINT size = sizeof(buf);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
                const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buf);
                if (raw->header.dwType == RIM_TYPEMOUSE) {
                    USHORT flags = raw->data.mouse.usButtonFlags;
                    if (flags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN |
                                 RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN)) {
                        reset_buffers();
                        reset_shift_detector();
                    }
                }
            }
            return 0;
        }
        case WM_DO_REPLACE:
            flush_pending_replace();
            return 0;
        case WM_RESET_BUFFERS:
            reset_buffers();
            return 0;
        case WM_SELECTION_DONE: {
            bool to_ru = (wParam != 0);
            reset_buffers();
            switch_system_layout(to_ru);
            play_effect_now(1);
            return 0;
        }
        case WM_PLAY_SOUND:
            play_effect_now(static_cast<int>(wParam));
            return 0;
        case WM_CHECK_FILES:
            g_file_check_posted = false;
            load_exceptions_if_needed(false);
            load_games_if_needed(false);
            return 0;
        case WM_FOREGROUND_CHECK: {
            load_games_if_needed(false);
            HWND real_fg = GetForegroundWindow();
            HWND fg = real_fg ? real_fg : reinterpret_cast<HWND>(wParam);
            g_last_watchdog_hwnd = fg;
            g_last_watchdog_borderless = is_borderless_fullscreen_window(fg);
            bool force_snd = (lParam != 0);
            bool prev_auto = g_auto_enabled;
            evaluate_foreground_mode(fg, true);
            update_tray_state();
            if (force_snd && prev_auto == g_auto_enabled) {
                play_effect_now(g_auto_enabled ? 2 : 3);
            }
            return 0;
        }
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                g_phys_lshift.store(false, std::memory_order_relaxed);
                g_phys_rshift.store(false, std::memory_order_relaxed);
                reset_buffers();
                reset_shift_detector();
                reinstall_keyboard_hook_if_needed();
                reinstall_win_event_hooks();
                HWND fg = GetForegroundWindow();
                g_last_watchdog_hwnd = fg;
                g_last_watchdog_borderless = is_borderless_fullscreen_window(fg);
                evaluate_foreground_mode(fg, false);
            }
            return TRUE;
        case WM_TIMER:
            if (wParam == TIMER_WATCHDOG_ID) {
                // Синхронизируем флаги физического Shift на случай потери события KEYUP в UAC-окне
                if (!(GetAsyncKeyState(VK_LSHIFT) & 0x8000)) g_phys_lshift.store(false, std::memory_order_relaxed);
                if (!(GetAsyncKeyState(VK_RSHIFT) & 0x8000)) g_phys_rshift.store(false, std::memory_order_relaxed);
                if (g_work_mode.load(std::memory_order_relaxed) == WORK_MODE_SMART) {
                    bool games_changed = load_games_if_needed(false);
                    HWND fg = GetForegroundWindow();
                    bool cur_borderless = is_borderless_fullscreen_window(fg);
                    // Не вызываем повторно detect_is_game_window / CreateToolhelp32Snapshot, если окно и games.txt не менялись
                    if (games_changed || fg != g_last_watchdog_hwnd || cur_borderless != g_last_watchdog_borderless) {
                        g_last_watchdog_hwnd = fg;
                        g_last_watchdog_borderless = cur_borderless;
                        evaluate_foreground_mode(fg, false);
                    }
                }
            }
            return 0;
        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                show_tray_menu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                g_auto_enabled = !g_auto_enabled;
                g_work_mode.store(g_auto_enabled ? WORK_MODE_AUTO : WORK_MODE_GAME, std::memory_order_relaxed);
                save_settings();
                reset_buffers();
                update_tray_state();
                play_effect_now(g_auto_enabled ? 2 : 3);
            }
            return 0;
        case WM_UPDATE_TRAY:
            update_tray_state();
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case ID_TRAY_MODE_SMART: {
                    g_work_mode.store(WORK_MODE_SMART, std::memory_order_relaxed);
                    save_settings();
                    load_games_if_needed(false);
                    HWND target_fg = GetForegroundWindow();
                    if (is_transient_foreground_window(target_fg) && g_last_real_hwnd && IsWindow(g_last_real_hwnd)) {
                        target_fg = g_last_real_hwnd;
                    }
                    evaluate_foreground_mode(target_fg, false);
                    update_tray_state();
                    play_effect_now(g_auto_enabled ? 2 : 3);
                    break;
                }
                case ID_TRAY_MODE_AUTO:
                    g_work_mode.store(WORK_MODE_AUTO, std::memory_order_relaxed);
                    g_auto_enabled = true;
                    save_settings();
                    reset_buffers();
                    update_tray_state();
                    play_effect_now(2);
                    break;
                case ID_TRAY_MODE_GAME:
                    g_work_mode.store(WORK_MODE_GAME, std::memory_order_relaxed);
                    g_auto_enabled = false;
                    save_settings();
                    reset_buffers();
                    update_tray_state();
                    play_effect_now(3);
                    break;
                case ID_TRAY_AUTOSTART: {
                    bool next = !is_autostart_enabled();
                    if (set_autostart_enabled(next)) {
                        WritePrivateProfileStringW(L"Switcher", L"AutostartConfigured", L"1", g_ini_path.c_str());
                        WritePrivateProfileStringW(L"Switcher", L"AutostartEnabled", next ? L"1" : L"0", g_ini_path.c_str());
                        play_effect_now(next ? 2 : 3);
                    }
                    break;
                }
                case ID_TRAY_OPEN_EXC:
                    load_exceptions_if_needed(true);
                    ShellExecuteW(NULL, L"open", L"notepad.exe", g_exc_path.c_str(), NULL, SW_SHOWNORMAL);
                    break;
                case ID_TRAY_OPEN_GAMES:
                    load_games_if_needed(true);
                    ShellExecuteW(NULL, L"open", L"notepad.exe", g_games_path.c_str(), NULL, SW_SHOWNORMAL);
                    break;
                case ID_TRAY_SND_OFF:
                    g_sound_mode.store(0, std::memory_order_relaxed);
                    save_settings();
                    break;
                case ID_TRAY_SND_BUILTIN:
                    g_sound_mode.store(1, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(1, std::memory_order_relaxed);
                    save_settings();
                    play_effect_now(1);
                    break;
                case ID_TRAY_SND_MODEONLY:
                    g_sound_mode.store(2, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(2, std::memory_order_relaxed);
                    save_settings();
                    play_effect_now(2);
                    break;
                case ID_TRAY_SND_CUSTOM:
                    g_sound_mode.store(3, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(3, std::memory_order_relaxed);
                    save_settings();
                    play_effect_now(1);
                    break;
                case ID_TRAY_SND_WIN:
                    g_sound_mode.store(4, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(4, std::memory_order_relaxed);
                    save_settings();
                    play_effect_now(1);
                    break;
                case ID_TRAY_EXIT:
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    break;
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, TIMER_WATCHDOG_ID);
            if (fnPlaySoundW) fnPlaySoundW(NULL, NULL, 0);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool close_other_version_if_running() {
    HWND oldHwnd = FindWindowW(L"NativeSwitcherTrayClass", L"Switcher");
    if (!oldHwnd) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(oldHwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    std::wstring other_path;
    if (HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH * 2] = {0};
        DWORD sz = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(hProc, 0, buf, &sz) && sz > 0) {
            other_path.assign(buf, sz);
        }
        CloseHandle(hProc);
    }

    // Если запущен точно этот же .exe — ничего не закрываем (защита от двойного запуска)
    if (!other_path.empty() && to_lower_w(other_path) == to_lower_w(g_exe_path)) {
        return false;
    }

    // Если запущена другая версия (например, 0.7 или 0.6), мягко выгружаем её для перехода на текущую
    PostMessageW(oldHwnd, WM_CLOSE, 0, 0);
    for (int i = 0; i < 30; ++i) {
        Sleep(50);
        if (!FindWindowW(L"NativeSwitcherTrayClass", L"Switcher")) return true;
    }
    return false;
}

#ifndef SWITCHER_UNIT_TEST
int main() {
    init_paths();

    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"NativeCppSwitcherMutex_v4");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        if (!close_other_version_if_running()) {
            return 0;
        }
        hMutex = CreateMutexW(NULL, TRUE, L"NativeCppSwitcherMutex_v4");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (hMutex) CloseHandle(hMutex);
            return 0;
        }
    }

    load_settings();
    init_autostart_on_startup();
    init_lookup_tables();
    init_audio_and_shell();
    load_exceptions_if_needed(true);
    load_games_if_needed(true);

    g_icon_active = create_badge_icon(RGB(34, 165, 89), L'S');
    g_icon_game   = create_badge_icon(RGB(225, 112, 26), L'G');
    g_wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = TrayWndProc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NativeSwitcherTrayClass";
    RegisterClassExW(&wc);
    g_msg_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Switcher", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);

    // Инициализируем стартовый режим по текущему активному окну
    HWND init_fg = GetForegroundWindow();
    g_last_watchdog_hwnd = init_fg;
    g_last_watchdog_borderless = is_borderless_fullscreen_window(init_fg);
    evaluate_foreground_mode(init_fg, false);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_msg_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    add_tray_icon();

    // Фоновое отслеживание кликов мыши через Raw Input (не нагружает опрос игровой мыши)
    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01;
    rid.usUsage     = 0x02;
    rid.dwFlags     = RIDEV_INPUTSINK;
    rid.hwndTarget  = g_msg_hwnd;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));

    // Событийное отслеживание смены активного окна и восстановления из свёрнутого состояния (0% нагрузки в простое)
    reinstall_win_event_hooks();

    SetTimer(g_msg_hwnd, TIMER_WATCHDOG_ID, 5000, NULL);

    g_kbd_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, wc.hInstance, 0);
    if (!g_kbd_hook) {
        if (g_win_event_hook) UnhookWinEvent(g_win_event_hook);
        if (g_win_min_event_hook) UnhookWinEvent(g_win_min_event_hook);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        DestroyIcon(g_icon_active);
        DestroyIcon(g_icon_game);
        CloseHandle(hMutex);
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_win_event_hook) UnhookWinEvent(g_win_event_hook);
    if (g_win_min_event_hook) UnhookWinEvent(g_win_min_event_hook);
    if (g_kbd_hook) UnhookWindowsHookEx(g_kbd_hook);
    DestroyIcon(g_icon_active);
    DestroyIcon(g_icon_game);
    CloseHandle(hMutex);
    return 0;
}
#endif
