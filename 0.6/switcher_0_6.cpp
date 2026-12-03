#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

// === КОНСТАНТЫ И СООБЩЕНИЯ ===
#ifndef INPUTLANGCHANGE_FORWARD
#define INPUTLANGCHANGE_FORWARD 0x0002
#endif

#define WM_TRAYICON       (WM_USER + 1)
#define WM_UPDATE_TRAY    (WM_USER + 2)
#define WM_PLAY_SOUND     (WM_USER + 3)
#define WM_CHECK_EXC      (WM_USER + 4)
#define WM_DO_REPLACE     (WM_USER + 5)

#define ID_TRAY_TOGGLE    1001
#define ID_TRAY_SND_OFF   1002
#define ID_TRAY_SND_ALL   1003
#define ID_TRAY_SND_MODE  1004
#define ID_TRAY_SND_CUST  1005
#define ID_TRAY_OPEN_EXC  1006
#define ID_TRAY_EXIT      1007

constexpr DWORD PLAYSOUND_ASYNC_FLAGS = 0x00020003; // SND_FILENAME | SND_ASYNC | SND_NODEFAULT
constexpr WORD  PRIMARY_LANG_RU       = 0x19;       // LANG_RUSSIAN
constexpr WORD  PRIMARY_LANG_EN       = 0x09;       // LANG_ENGLISH
constexpr DWORD SCAN_CODE_SPACE       = 57;
constexpr size_t MAX_SENTENCE_LEN     = 256;

// === ПУТИ И ЗВУК ===
std::wstring g_exe_dir;
std::wstring g_win_media_dir;
std::wstring g_exc_path;

std::wstring g_win_snd_switch;
std::wstring g_win_snd_on;
std::wstring g_win_snd_off;
std::wstring g_cust_snd_switch;
std::wstring g_cust_snd_on;
std::wstring g_cust_snd_off;

std::atomic<int> g_sound_mode(1);
std::atomic<int> g_last_active_sound_mode(1);

typedef BOOL(WINAPI* PlaySoundW_t)(LPCWSTR, HMODULE, DWORD);
PlaySoundW_t fnPlaySoundW = nullptr;

void init_paths() {
    wchar_t buf[MAX_PATH] = {0};
    DWORD len = GetModuleFileNameW(NULL, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::wstring path(buf, len);
        size_t pos = path.find_last_of(L"\\/");
        g_exe_dir = (pos != std::wstring::npos) ? path.substr(0, pos + 1) : L"";
    }
    g_exc_path        = g_exe_dir + L"exceptions.txt";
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
    g_win_snd_switch = g_win_media_dir + L"Windows Navigation Start.wav";
    g_win_snd_on     = g_win_media_dir + L"Speech On.wav";
    g_win_snd_off    = g_win_media_dir + L"Speech Off.wav";
}

void init_audio() {
    if (HMODULE h = LoadLibraryW(L"winmm.dll")) {
        fnPlaySoundW = reinterpret_cast<PlaySoundW_t>(GetProcAddress(h, "PlaySoundW"));
    }
}

void play_effect_now(int event_type) {
    int mode = g_sound_mode.load(std::memory_order_relaxed);
    if (mode == 0 || !fnPlaySoundW || (mode == 2 && event_type == 1)) return;
    const wchar_t* path = nullptr;
    if (mode <= 2) {
        path = (event_type == 1) ? g_win_snd_switch.c_str()
             : (event_type == 2  ? g_win_snd_on.c_str() : g_win_snd_off.c_str());
    } else if (mode == 3) {
        path = (event_type == 1) ? g_cust_snd_switch.c_str()
             : (event_type == 2  ? g_cust_snd_on.c_str() : g_cust_snd_off.c_str());
    }
    if (path) fnPlaySoundW(path, NULL, PLAYSOUND_ASYNC_FLAGS);
}

// === ТАБЛИЦА КЛАВИШ И O(1) ИНДЕКСЫ ===
struct KeyDef {
    DWORD scan;
    char id;
    wchar_t en_low, en_up, ru_low, ru_up;
    bool en_is_letter;
    bool ru_is_letter;
};

static const KeyDef KEY_MAP[] = {
    {41, '`',  L'`',  L'~',  0x0451, 0x0401, false, true},
    {16, 'q',  L'q',  L'Q',  0x0439, 0x0419, true,  true},
    {17, 'w',  L'w',  L'W',  0x0446, 0x0426, true,  true},
    {18, 'e',  L'e',  L'E',  0x0443, 0x0423, true,  true},
    {19, 'r',  L'r',  L'R',  0x043A, 0x041A, true,  true},
    {20, 't',  L't',  L'T',  0x0435, 0x0415, true,  true},
    {21, 'y',  L'y',  L'Y',  0x043D, 0x041D, true,  true},
    {22, 'u',  L'u',  L'U',  0x0433, 0x0413, true,  true},
    {23, 'i',  L'i',  L'I',  0x0448, 0x0428, true,  true},
    {24, 'o',  L'o',  L'O',  0x0449, 0x0429, true,  true},
    {25, 'p',  L'p',  L'P',  0x0437, 0x0417, true,  true},
    {26, '[',  L'[',  L'{',  0x0445, 0x0425, false, true},
    {27, ']',  L']',  L'}',  0x044A, 0x042A, false, true},
    {30, 'a',  L'a',  L'A',  0x0444, 0x0424, true,  true},
    {31, 's',  L's',  L'S',  0x044B, 0x042B, true,  true},
    {32, 'd',  L'd',  L'D',  0x0432, 0x0412, true,  true},
    {33, 'f',  L'f',  L'F',  0x0430, 0x0410, true,  true},
    {34, 'g',  L'g',  L'G',  0x043F, 0x041F, true,  true},
    {35, 'h',  L'h',  L'H',  0x0440, 0x0420, true,  true},
    {36, 'j',  L'j',  L'J',  0x043E, 0x041E, true,  true},
    {37, 'k',  L'k',  L'K',  0x043B, 0x041B, true,  true},
    {38, 'l',  L'l',  L'L',  0x0434, 0x0414, true,  true},
    {39, ';',  L';',  L':',  0x0436, 0x0416, false, true},
    {40, '\'', L'\'', L'"',  0x044D, 0x042D, false, true},
    {44, 'z',  L'z',  L'Z',  0x044F, 0x042F, true,  true},
    {45, 'x',  L'x',  L'X',  0x0447, 0x0427, true,  true},
    {46, 'c',  L'c',  L'C',  0x0441, 0x0421, true,  true},
    {47, 'v',  L'v',  L'V',  0x043C, 0x041C, true,  true},
    {48, 'b',  L'b',  L'B',  0x0438, 0x0418, true,  true},
    {49, 'n',  L'n',  L'N',  0x0442, 0x0422, true,  true},
    {50, 'm',  L'm',  L'M',  0x044C, 0x042C, true,  true},
    {51, ',',  L',',  L'<',  0x0431, 0x0411, false, true},
    {52, '.',  L'.',  L'>',  0x044E, 0x042E, false, true},
    {53, '/',  L'/',  L'?',  L'.',   L',',   false, false},
    {57, ' ',  L' ',  L' ',  L' ',   L' ',   false, false}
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

const std::unordered_set<std::string> RU_SHORT_WORDS_BY_KEY = {
    "d","r","j","e","b","z",
    "yf","gj","pf","bp","jn","lj","cj","rj","jb","dj","yt","yb","yj","jy","nj","ns","ds","kb",
    ";t","lf","tt","bx","bv","tq","ye","nt","ne","nf","xt","e;","fx","jx",
    "lkz","gjl","yfl","ghb","ghj","otp","jbj","bpj","jnj","rnj","xnj","ult","rfr","djn","nfr","tot","bkb","vjq","e;t","dfv","yfv","yfc","dfc","yb[","ybv","bvb"
};

const std::unordered_set<std::string> EN_SHORT_WORDS_BY_KEY = {
    "a","i","to","in","at","is","it","if","of","as","by","or","an","my","we","he","me","up","go",
    "the","and","for","you","are","not","but","all","can","had","was","one","our","out","has","him","his","how","see","who","its","why","yes"
};

void init_lookup_tables() {
    for (const auto& k : KEY_MAP) {
        if (k.scan < 128) g_scan_lut[k.scan] = &k;
        if (k.id == ' ') continue;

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

    static const char* BAD_EN_BIGRAMS_RAW[] = {
        "bc","bd","bf","bg","bh","bj","bk","bm","bn","bp","bq","bv","bw","bx","bz","cb","cf","cj","cv","cx",
        "cz","db","df","dh","dk","dq","dv","dx","dz","fb","fc","fd","fg","fh","fj","fk","fm","fn","fp","fq",
        "fs","fv","fw","fx","fz","gb","gf","gj","gk","gq","gv","gx","gz","hb","hc","hd","hf","hg","hj","hk",
        "hm","hp","hq","hv","hw","hx","hz","jb","jc","jd","jf","jg","jh","jj","jk","jl","jm","jn","jp","jq",
        "jr","js","jt","jv","jw","jx","jy","jz","kb","kc","kd","kf","kg","kh","kj","km","kp","kq","kr","kt",
        "kv","kw","kx","kz","lh","lj","lq","lx","lz","mf","mh","mj","mk","mq","mv","mx","mz","nh","nx","nz",
        "pb","pf","pk","pq","pv","px","pz","qa","qb","qc","qd","qe","qf","qg","qh","qi","qj","qk","ql","qm",
        "qn","qo","qp","qq","qr","qs","qt","qv","qw","qx","qy","qz","rj","rq","rx","rz","sb","sf","sj","sv",
        "sx","sz","tb","tf","tj","tk","tq","tv","tx","tz","uq","vb","vc","vd","vf","vg","vh","vj","vk","vl",
        "vm","vn","vp","vq","vr","vs","vt","vw","vx","vz","wb","wf","wj","wk","wq","wv","wx","wz","xb","xd",
        "xf","xg","xh","xj","xk","xl","xm","xn","xq","xr","xs","xv","xw","xz","yj","yq","zb","zc","zd","zf",
        "zg","zh","zj","zk","zm","zn","zp","zq","zr","zs","zt","zv","zw","zx"
    };
    for (const char* bg : BAD_EN_BIGRAMS_RAW) {
        g_bad_en_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;
    }

    static const char* BAD_RU_BIGRAMS_RAW[] = {
        "ai","ao","aq","aw","ay","go","ia","ii","io","iq","is","iu","iw","ix","iz","lo","oa","od",
        "og","oi","ok","ol","oo","op","oq","or","os","ou","ov","ow","ox","oz","po","qa","qe","qi",
        "qo","qu","qw","ro","uo","wa","wh","wi","wo","wr","wu","wy","xi","xo"
    };
    for (const char* bg : BAD_RU_BIGRAMS_RAW) {
        g_bad_ru_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;
    }

    static const char* BAD_EN_TRIGRAMS_RAW[] = {
        "ghb","ght","ghj","ghf","plh","xnj","rfr","tcn","tot","lkz","bkb","ytn","cnh",
        "djn","nfr","vjq","ndj","cdj","gjl","yfl","rnj","ult","rju","njr","plt","cnf"
    };
    for (const char* tg : BAD_EN_TRIGRAMS_RAW) {
        g_bad_en_trigrams.push_back(pack_trigram(tg[0], tg[1], tg[2]));
    }
    std::sort(g_bad_en_trigrams.begin(), g_bad_en_trigrams.end());

    static const char* BAD_RU_TRIGRAMS_RAW[] = {
        "and","ing","for","are","you","all","any","can","had","was",
        "new","its","use","con","pro","imp","fro","ell"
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
};

HHOOK g_kbd_hook = NULL;
HWND g_msg_hwnd = NULL;
UINT g_wm_taskbar_created = 0;
NOTIFYICONDATAW g_nid = {};
HICON g_icon_active = NULL;
HICON g_icon_game = NULL;

volatile LONG g_sel_thread_running = 0;

std::vector<TypedKey> g_word;
std::vector<TypedKey> g_sentence;
bool g_word_is_ru = false;
bool g_sentence_is_ru = false;
bool g_ignore_current = false;
bool g_auto_enabled = false; // Со старта включен Игровой режим (G)

ReplaceJob g_pending_replace;

// === ДЕТЕКТОР 2xSHIFT ===
ULONGLONG g_last_shift_up_time = 0;
ULONGLONG g_shift_down_time = 0;
bool g_shift_pressed_alone = false;
bool g_shift_is_down = false;

HWND g_last_hwnd = NULL;
ULONGLONG g_last_tick = 0;
ULONGLONG g_last_exc_check_tick = 0;
bool g_exc_check_posted = false;

// === СЛОВАРЬ ИСКЛЮЧЕНИЙ (exceptions.txt) ===
// Префиксы (длина >= 2) защищают слово в процессе набора;
// точные совпадения защищают слово при проверке на пробеле (не ломая однобуквенные слова).
std::unordered_set<std::string> g_ru_exc_prefixes;
std::unordered_set<std::string> g_en_exc_prefixes;
std::unordered_set<std::string> g_ru_exc_exact;
std::unordered_set<std::string> g_en_exc_exact;
FILETIME g_exc_last_write = {0, 0};

void post_play_effect(int event_type) {
    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_PLAY_SOUND, static_cast<WPARAM>(event_type), 0);
}

void reset_buffers() {
    g_word.clear();
    g_sentence.clear();
    g_ignore_current = false;
}

void push_sentence_key(const TypedKey& tk) {
    if (g_sentence.size() >= MAX_SENTENCE_LEN) {
        g_sentence.erase(g_sentence.begin());
    }
    g_sentence.push_back(tk);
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

void load_exceptions_if_needed(bool force = false) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(g_exc_path.c_str(), GetFileExInfoStandard, &fad)) {
        HANDLE hCreate = CreateFileW(g_exc_path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hCreate != INVALID_HANDLE_VALUE) {
            const char* def =
                "# Словарь исключений Switcher (по одному слову в строке или через пробел)\r\n"
                "# Русские слова здесь НИКОГДА не будут переключаться на английский:\r\n"
                "файл\r\nпрайс\r\nскрин\r\nстрейф\r\nфрейм\r\nтрейд\r\nскин\r\nерунда\r\n\r\n"
                "# Английские слова и сокращения здесь НИКОГДА не будут переключаться на русский:\r\n"
                "cfg\r\nfps\r\ngpu\r\ncpu\r\nrgb\r\nbind\r\ncs2\r\ngg\r\nwp\r\nafk\r\nstd\r\nstr\r\nvs\r\nos\r\n";
            DWORD written = 0;
            WriteFile(hCreate, def, lstrlenA(def), &written, NULL);
            CloseHandle(hCreate);
        }
        if (!GetFileAttributesExW(g_exc_path.c_str(), GetFileExInfoStandard, &fad)) return;
    }

    if (!force && CompareFileTime(&fad.ftLastWriteTime, &g_exc_last_write) == 0) return;
    g_exc_last_write = fad.ftLastWriteTime;

    HANDLE hFile = CreateFileW(g_exc_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return;

    DWORD size = GetFileSize(hFile, NULL), read = 0;
    if (size > 0 && size < 1024 * 1024) {
        std::string raw(size, '\0');
        if (ReadFile(hFile, &raw[0], size, &read, NULL) && read > 0) {
            raw.resize(read);
            int off = (raw.size() >= 3 &&
                       static_cast<unsigned char>(raw[0]) == 0xEF &&
                       static_cast<unsigned char>(raw[1]) == 0xBB &&
                       static_cast<unsigned char>(raw[2]) == 0xBF) ? 3 : 0;
            UINT cp = CP_UTF8;
            int wlen = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, raw.c_str() + off, static_cast<int>(raw.size()) - off, NULL, 0);
            if (wlen <= 0) {
                cp = 1251;
                wlen = MultiByteToWideChar(cp, 0, raw.c_str() + off, static_cast<int>(raw.size()) - off, NULL, 0);
            }
            if (wlen > 0) {
                std::wstring wstr(wlen, L'\0'), cur;
                MultiByteToWideChar(cp, 0, raw.c_str() + off, static_cast<int>(raw.size()) - off, &wstr[0], wlen);
                g_ru_exc_prefixes.clear();
                g_en_exc_prefixes.clear();
                g_ru_exc_exact.clear();
                g_en_exc_exact.clear();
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
            }
        }
    }
    CloseHandle(hFile);
}

// === ИКОНКИ И ТРЕЙ ===
HICON create_badge_icon(COLORREF bg_color, wchar_t letter) {
    int cx = GetSystemMetrics(SM_CXSMICON);
    int cy = GetSystemMetrics(SM_CYSMICON);
    if (cx <= 0) cx = 16;
    if (cy <= 0) cy = 16;

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmColor = CreateCompatibleBitmap(hdcScreen, cx, cy);
    HBITMAP hbmMask  = CreateBitmap(cx, cy, 1, 1, NULL);
    HGDIOBJ hOldBmp  = SelectObject(hdcMem, hbmColor);

    RECT rc = {0, 0, cx, cy};
    HBRUSH hBrush = CreateSolidBrush(bg_color);
    FillRect(hdcMem, &rc, hBrush);
    DeleteObject(hBrush);

    SetBkMode(hdcMem, TRANSPARENT);
    SetTextColor(hdcMem, RGB(255, 255, 255));
    int font_h = (cy * 13) / 16;
    HFONT hFont = CreateFontW(font_h, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ hOldFont = SelectObject(hdcMem, hFont);
    wchar_t buf[2] = {letter, 0};
    DrawTextW(hdcMem, buf, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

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
    wcscpy_s(g_nid.szTip, g_auto_enabled
        ? L"Switcher: \x0410\x0432\x0442\x043E\x043F\x0435\x0440\x0435\x043A\x043B\x044E\x0447\x0435\x043D\x0438\x0435 \x0412\x041A\x041B (2xShift / F8)"
        : L"Switcher: \x0418\x0433\x0440\x043E\x0432\x043E\x0439 \x0440\x0435\x0436\x0438\x043C (F8 = \x0444\x0440\x0430\x0437\x0430/\x0432\x044B\x0434\x0435\x043B\x0435\x043D\x0438\x0435)");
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

// === РАСКЛАДКА И АНАЛИЗ СЛОВ ===
inline const KeyDef* find_key_by_scan(DWORD scan) {
    return (scan < 128) ? g_scan_lut[scan] : nullptr;
}

HWND get_focused_hwnd() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return NULL;
    GUITHREADINFO gti = {sizeof(GUITHREADINFO)};
    return (GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, NULL), &gti) && gti.hwndFocus) ? gti.hwndFocus : hwnd;
}

bool is_ru_layout_active() {
    HWND h = get_focused_hwnd();
    if (!h) return false;
    HKL hkl = GetKeyboardLayout(GetWindowThreadProcessId(h, NULL));
    return (LOWORD(reinterpret_cast<UINT_PTR>(hkl)) & 0x3FF) == PRIMARY_LANG_RU;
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
        // Указываем конкретный HKL — безопасно отправлять и в focus, и в top без риска двойного переключения
        if (focus) PostMessageW(focus, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(target));
        if (top && top != focus) PostMessageW(top, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(target));
    } else {
        HWND dst = focus ? focus : top;
        if (dst) PostMessageW(dst, WM_INPUTLANGCHANGEREQUEST, INPUTLANGCHANGE_FORWARD, 0);
    }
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
    bool has_v = false;
    for (char c : s) {
        if (c == '/') return false;
        if (is_ru_vowel_key(c)) has_v = true;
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

bool should_auto_switch(const std::vector<TypedKey>& word, bool is_ru) {
    if (word.size() < 2) return false;
    std::string s = extract_ids(word);

    if (!is_ru) {
        if (g_en_exc_prefixes.count(s) || !is_plausible_ru(s)) return false;
        for (char c : s) if (c == '[' || c == ']' || c == ';' || c == '`') return true;
        if (s[0] == '\'' || s[0] == ',') return true;

        if (s.size() >= 3) {
            for (size_t i = 1; i < s.size(); ++i)
                if (s[i] == ',' || s[i] == '\'' || s[i] == '.') return true;
            for (size_t i = 0; i + 1 < s.size(); ++i)
                if (is_bad_en_bigram(s[i], s[i + 1])) return true;
            for (size_t i = 0; i + 2 < s.size(); ++i)
                if (is_bad_en_trigram(s[i], s[i + 1], s[i + 2])) return true;
        }
        if (s.size() >= 4) {
            bool any_v = false;
            for (size_t i = s.size() - 4; i < s.size(); ++i) if (is_en_vowel(s[i])) any_v = true;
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

void push_release_shifts(std::vector<INPUT>& in) {
    if (GetAsyncKeyState(VK_LSHIFT) & 0x8000) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_LSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        in.push_back(rel);
    }
    if (GetAsyncKeyState(VK_RSHIFT) & 0x8000) {
        INPUT rel = {}; rel.type = INPUT_KEYBOARD; rel.ki.wVk = VK_RSHIFT; rel.ki.dwFlags = KEYEVENTF_KEYUP;
        in.push_back(rel);
    }
}

void replace_word_fast(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs = 0, bool add_space = false) {
    if (seq.empty()) return;
    std::vector<INPUT> in;
    int total_bs = static_cast<int>(seq.size()) + extra_bs;
    if (total_bs < 0) total_bs = 0;
    in.reserve((total_bs + seq.size() + 3) * 2);

    push_release_shifts(in);
    for (int i = 0; i < total_bs; ++i) push_key_tap(in, VK_BACK, 0, 0);
    for (const auto& k : seq) {
        wchar_t ch;
        if (to_ru) {
            bool upper = k.def->ru_is_letter ? (k.shift ^ k.caps) : k.shift;
            ch = upper ? k.def->ru_up : k.def->ru_low;
        } else {
            bool upper = k.def->en_is_letter ? (k.shift ^ k.caps) : k.shift;
            ch = upper ? k.def->en_up : k.def->en_low;
        }
        push_key_tap(in, 0, ch, KEYEVENTF_UNICODE);
    }
    if (add_space) push_key_tap(in, 0, L' ', KEYEVENTF_UNICODE);

    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    switch_system_layout(to_ru);
}

void flush_pending_replace() {
    if (!g_pending_replace.active) return;
    ReplaceJob job = std::move(g_pending_replace);
    g_pending_replace.active = false;
    g_pending_replace.seq.clear();
    replace_word_fast(job.seq, job.to_ru, job.extra_bs, job.add_space);
}

void schedule_replace(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs = 0, bool add_space = false) {
    flush_pending_replace();
    g_pending_replace.seq = seq;
    g_pending_replace.to_ru = to_ru;
    g_pending_replace.extra_bs = extra_bs;
    g_pending_replace.add_space = add_space;
    g_pending_replace.active = true;
    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_DO_REPLACE, 0, 0);
}

// === БУФЕР ОБМЕНА И ПЕРЕВОД ВЫДЕЛЕНИЯ ===
bool open_clipboard_retry(int retries = 5, int delay_ms = 10) {
    for (int i = 0; i < retries; ++i) {
        if (OpenClipboard(NULL)) return true;
        Sleep(delay_ms);
    }
    return false;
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

void set_clipboard_text(const std::wstring& text) {
    if (!open_clipboard_retry()) return;
    EmptyClipboard();
    if (!text.empty()) {
        size_t size = (text.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, size)) {
            if (void* pMem = GlobalLock(hGlob)) {
                memcpy(pMem, text.c_str(), size);
                GlobalUnlock(hGlob);
                if (!SetClipboardData(CF_UNICODETEXT, hGlob)) {
                    GlobalFree(hGlob);
                }
            } else {
                GlobalFree(hGlob);
            }
        }
    }
    CloseClipboard();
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

    bool had_text = IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
    std::wstring old_clip = had_text ? get_clipboard_text() : L"";
    DWORD seq_before = GetClipboardSequenceNumber();

    std::vector<INPUT> copy_in;
    push_release_shifts(copy_in);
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
        std::wstring sel = get_clipboard_text();
        if (had_text) set_clipboard_text(old_clip);
        if (!sel.empty()) {
            bool to_ru = false;
            std::wstring conv = convert_wstring_smart(sel, to_ru);
            std::vector<INPUT> in;
            in.reserve(conv.size() * 2);
            for (wchar_t ch : conv) {
                if (ch == L'\r') continue;
                if (ch == L'\n') push_key_tap(in, VK_RETURN, 0, 0);
                else push_key_tap(in, 0, ch, KEYEVENTF_UNICODE);
            }
            SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
            switch_system_layout(to_ru);
            post_play_effect(1);
        }
    }
    InterlockedExchange(&g_sel_thread_running, 0);
    return 0;
}

void perform_manual_switch() {
    // 1. Если есть набранный текст в буфере — переводим мгновенно без Ctrl+C
    if (!g_auto_enabled && !g_sentence.empty()) {
        g_sentence_is_ru = !g_sentence_is_ru;
        g_word_is_ru = g_sentence_is_ru;
        schedule_replace(g_sentence, g_sentence_is_ru);
        post_play_effect(1);
        return;
    }
    if (!g_word.empty()) {
        g_ignore_current = true;
        g_word_is_ru = !g_word_is_ru;
        schedule_replace(g_word, g_word_is_ru);
        post_play_effect(1);
        return;
    }
    if (!g_sentence.empty()) {
        g_sentence_is_ru = !g_sentence_is_ru;
        schedule_replace(g_sentence, g_sentence_is_ru);
        post_play_effect(1);
        return;
    }
    // 2. Если буферы пусты (выделение мышью / Shift+стрелками / Ctrl+A) — переводим выделение в потоке
    if (HANDLE h = CreateThread(NULL, 0, SelectionSwitchThread, NULL, 0, NULL)) CloseHandle(h);
}

// === ХУК КЛАВИАТУРЫ ===
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        KBDLLHOOKSTRUCT* p = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (p->flags & LLKHF_INJECTED) return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);

        // Если предыдущая замена ещё не успела выполниться в цикле сообщений, выполняем её до обработки новой клавиши
        if (g_pending_replace.active && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
            flush_pending_replace();
        }

        bool is_shift = (p->vkCode == VK_SHIFT || p->vkCode == VK_LSHIFT || p->vkCode == VK_RSHIFT);

        if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
            if (is_shift) {
                g_shift_is_down = false;
                if (g_auto_enabled) { // 2xShift активен ТОЛЬКО вне Игрового режима
                    ULONGLONG now = GetTickCount64();
                    if (g_shift_pressed_alone && (now - g_shift_down_time <= 350)) {
                        if (g_last_shift_up_time > 0 && (now - g_last_shift_up_time <= 400)) {
                            g_last_shift_up_time = 0;
                            g_shift_pressed_alone = false;
                            perform_manual_switch();
                        } else {
                            g_last_shift_up_time = now;
                        }
                    } else {
                        g_last_shift_up_time = 0;
                    }
                } else {
                    g_last_shift_up_time = 0;
                }
                g_shift_pressed_alone = false;
            }
            return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
        }

        if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
            bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            bool alt   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            bool win   = ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;

            if (is_shift) {
                if (g_auto_enabled && !ctrl && !alt && !win) {
                    if (!g_shift_is_down) {
                        g_shift_down_time = GetTickCount64();
                        g_shift_is_down = true;
                        g_shift_pressed_alone = true;
                    }
                } else {
                    g_shift_pressed_alone = false;
                    g_last_shift_up_time = 0;
                }
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }
            g_shift_pressed_alone = false;
            g_last_shift_up_time = 0;

            if (p->vkCode == VK_F8) {
                if (ctrl && shift) { PostMessageW(g_msg_hwnd, WM_CLOSE, 0, 0); return 1; }
                if (shift && !ctrl && !alt) {
                    g_auto_enabled = !g_auto_enabled;
                    reset_buffers();
                    PostMessageW(g_msg_hwnd, WM_UPDATE_TRAY, 0, 0);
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
                    return 1;
                }
                if (!ctrl && !shift && !alt) { perform_manual_switch(); return 1; }
            }

            if (p->vkCode == VK_CONTROL || p->vkCode == VK_LCONTROL || p->vkCode == VK_RCONTROL ||
                p->vkCode == VK_MENU || p->vkCode == VK_LMENU || p->vkCode == VK_RMENU || p->vkCode == VK_CAPITAL) {
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            HWND hwnd = GetForegroundWindow();
            ULONGLONG now = GetTickCount64();
            if (hwnd != g_last_hwnd || (now - g_last_tick > 8000)) {
                reset_buffers();
                // Выносим проверку файла исключений из хука в очередь сообщений (не чаще раза в секунду)
                if (!g_exc_check_posted && (now - g_last_exc_check_tick > 1000)) {
                    g_exc_check_posted = true;
                    g_last_exc_check_tick = now;
                    if (g_msg_hwnd) PostMessageW(g_msg_hwnd, WM_CHECK_EXC, 0, 0);
                }
            }
            g_last_hwnd = hwnd;
            g_last_tick = now;

            if (ctrl || alt || win ||
                p->vkCode == VK_LEFT || p->vkCode == VK_RIGHT || p->vkCode == VK_UP || p->vkCode == VK_DOWN ||
                p->vkCode == VK_HOME || p->vkCode == VK_END || p->vkCode == VK_PRIOR || p->vkCode == VK_NEXT ||
                p->vkCode == VK_DELETE || p->vkCode == VK_RETURN || p->vkCode == VK_TAB || p->vkCode == VK_ESCAPE) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            if (p->vkCode == VK_BACK) {
                if (!g_word.empty()) g_word.pop_back();
                if (!g_sentence.empty()) g_sentence.pop_back();
                if (g_word.empty()) g_ignore_current = false;
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            if (p->vkCode == VK_SPACE) {
                bool switched = false;
                if (g_auto_enabled && !g_ignore_current && !g_word.empty()) {
                    std::string s = extract_ids(g_word);
                    if (!g_word_is_ru && RU_SHORT_WORDS_BY_KEY.count(s) && !g_en_exc_exact.count(s)) {
                        g_word_is_ru = g_sentence_is_ru = true;
                        schedule_replace(g_word, true, 0, true);
                        post_play_effect(1);
                        switched = true;
                    } else if (g_word_is_ru && EN_SHORT_WORDS_BY_KEY.count(s) && !g_ru_exc_exact.count(s)) {
                        g_word_is_ru = g_sentence_is_ru = false;
                        schedule_replace(g_word, false, 0, true);
                        post_play_effect(1);
                        switched = true;
                    }
                }
                if (const KeyDef* sp = find_key_by_scan(SCAN_CODE_SPACE)) {
                    if (!g_sentence.empty()) push_sentence_key({sp, false, false});
                }
                g_word.clear();
                g_ignore_current = false;
                return switched ? 1 : CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            const KeyDef* kd = find_key_by_scan(p->scanCode);
            if (!kd) {
                reset_buffers();
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            bool caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
            bool sys_ru = is_ru_layout_active();
            if (g_word.empty()) g_word_is_ru = sys_ru;
            if (g_sentence.empty()) g_sentence_is_ru = sys_ru;

            TypedKey tk = {kd, shift, caps};
            push_sentence_key(tk);

            if ((!g_word_is_ru && (kd->id == '.' || kd->id == '/')) || (g_word_is_ru && kd->id == '/')) {
                g_word.clear();
                g_ignore_current = false;
                return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
            }

            g_word.push_back(tk);

            if (g_auto_enabled && !g_ignore_current && should_auto_switch(g_word, g_word_is_ru)) {
                g_word_is_ru = !g_word_is_ru;
                g_sentence_is_ru = g_word_is_ru;
                g_ignore_current = true;
                schedule_replace(g_word, g_word_is_ru, -1, false);
                post_play_effect(1);
                return 1;
            }
        }
    }
    return CallNextHookEx(g_kbd_hook, nCode, wParam, lParam);
}

// === МЕНЮ ТРЕЯ И ОКНО СООБЩЕНИЙ ===
void show_tray_menu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING | (g_auto_enabled ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_TOGGLE,
                L"\x0410\x0432\x0442\x043E\x043F\x0435\x0440\x0435\x043A\x043B\x044E\x0447\x0435\x043D\x0438\x0435 (\x0421\x043D\x044F\x0442\x044C = \x0418\x0433\x0440\x043E\x0432\x043E\x0439 \x0440\x0435\x0436\x0438\x043C) [Shift+F8]");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_OPEN_EXC, L"\x041E\x0442\x043A\x0440\x044B\x0442\x044C \x0441\x043B\x043E\x0432\x0430\x0440\x044C \x0438\x0441\x043A\x043B\x044E\x0447\x0435\x043D\x0438\x0439 (exceptions.txt)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SND_OFF,  L"\x0417\x0432\x0443\x043A: \x0412\x044B\x043A\x043B\x044E\x0447\x0435\x043D (\x041F\x043E\x043B\x043D\x0430\x044F \x0442\x0438\x0448\x0438\x043D\x0430) [Alt+F8]");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SND_ALL,  L"\x0417\x0432\x0443\x043A: \x0412\x0441\x0435 \x044D\x0444\x0444\x0435\x043A\x0442\x044B (\x041F\x0435\x0440\x0435\x0432\x043E\x0434 + \x0420\x0435\x0436\x0438\x043C\x044B)");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SND_MODE, L"\x0417\x0432\x0443\x043A: \x0422\x043E\x043B\x044C\x043A\x043E \x043F\x0435\x0440\x0435\x043A\x043B\x044E\x0447\x0435\x043D\x0438\x0435 \x0418\x0433\x0440\x043E\x0432\x043E\x0433\x043E \x0440\x0435\x0436\x0438\x043C\x0430");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SND_CUST, L"\x0417\x0432\x0443\x043A: \x0421\x0432\x043E\x0438 \x0444\x0430\x0439\x043B\x044B (switch/on/off.wav)");
    int mode = g_sound_mode.load(std::memory_order_relaxed);
    CheckMenuRadioItem(hMenu, ID_TRAY_SND_OFF, ID_TRAY_SND_CUST, ID_TRAY_SND_OFF + mode, MF_BYCOMMAND);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"\x0412\x044B\x0445\x043E\x0434 [Ctrl+Shift+F8]");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_BOTTOMALIGN | TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_wm_taskbar_created && g_wm_taskbar_created != 0) {
        add_tray_icon();
        return 0;
    }

    switch (msg) {
        case WM_INPUT: {
            // Асинхронный Raw Input вместо WH_MOUSE_LL — не тормозит опрос игровой мыши
            BYTE buf[sizeof(RAWINPUT) + 16];
            UINT size = sizeof(buf);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
                const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buf);
                if (raw->header.dwType == RIM_TYPEMOUSE) {
                    USHORT flags = raw->data.mouse.usButtonFlags;
                    if (flags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN)) {
                        reset_buffers();
                    }
                }
            }
            return 0;
        }
        case WM_DO_REPLACE:
            flush_pending_replace();
            return 0;
        case WM_PLAY_SOUND:
            play_effect_now(static_cast<int>(wParam));
            return 0;
        case WM_CHECK_EXC:
            g_exc_check_posted = false;
            load_exceptions_if_needed(false);
            return 0;
        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                show_tray_menu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                g_auto_enabled = !g_auto_enabled;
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
                case ID_TRAY_TOGGLE:
                    g_auto_enabled = !g_auto_enabled;
                    reset_buffers();
                    update_tray_state();
                    play_effect_now(g_auto_enabled ? 2 : 3);
                    break;
                case ID_TRAY_OPEN_EXC:
                    load_exceptions_if_needed(true);
                    ShellExecuteW(NULL, L"open", L"notepad.exe", g_exc_path.c_str(), NULL, SW_SHOWNORMAL);
                    break;
                case ID_TRAY_SND_OFF:
                    g_sound_mode.store(0, std::memory_order_relaxed);
                    break;
                case ID_TRAY_SND_ALL:
                    g_sound_mode.store(1, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(1, std::memory_order_relaxed);
                    play_effect_now(1);
                    break;
                case ID_TRAY_SND_MODE:
                    g_sound_mode.store(2, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(2, std::memory_order_relaxed);
                    play_effect_now(2);
                    break;
                case ID_TRAY_SND_CUST:
                    g_sound_mode.store(3, std::memory_order_relaxed);
                    g_last_active_sound_mode.store(3, std::memory_order_relaxed);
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
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int main() {
    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"NativeCppSwitcherMutex_v4");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    init_paths();
    init_lookup_tables();
    init_audio();
    load_exceptions_if_needed(true);

    g_icon_active = create_badge_icon(RGB(34, 165, 89), L'S');
    g_icon_game   = create_badge_icon(RGB(225, 112, 26), L'G');
    g_wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {sizeof(wc), 0, TrayWndProc, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"NativeSwitcherTrayClass", NULL};
    RegisterClassExW(&wc);
    g_msg_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Switcher", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_msg_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    add_tray_icon();

    // Регистрация Raw Input для фонового отслеживания кликов мыши без WH_MOUSE_LL
    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
    rid.usUsage     = 0x02; // HID_USAGE_GENERIC_MOUSE
    rid.dwFlags     = RIDEV_INPUTSINK;
    rid.hwndTarget  = g_msg_hwnd;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));

    g_kbd_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, wc.hInstance, 0);
    if (!g_kbd_hook) {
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

    UnhookWindowsHookEx(g_kbd_hook);
    DestroyIcon(g_icon_active);
    DestroyIcon(g_icon_game);
    CloseHandle(hMutex);
    return 0;
}
