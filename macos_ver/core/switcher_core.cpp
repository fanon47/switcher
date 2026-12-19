// Switcher — кроссплатформенное ядро (реализация).
// Логика перенесена из Windows-версии 0.8 (switcher_0_8.cpp) без привязки к WinAPI.
#include "switcher_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace sw {

// ============================================================================
// Unicode
// ============================================================================
namespace {

bool is_valid_utf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= s.size()) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            if ((c1 & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= s.size()) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;  // overlong
            if (c == 0xED && c1 >= 0xA0) return false; // UTF-16 surrogates U+D800..U+DFFF
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= s.size()) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;  // overlong
            if (c == 0xF4 && c1 > 0x8F) return false;  // > U+10FFFF
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

char16_t cp1251_to_u16(unsigned char b) {
    if (b < 0x80) return b;
    if (b >= 0xC0) return static_cast<char16_t>(0x0410 + (b - 0xC0));
    switch (b) {
        case 0xA8: return 0x0401;  // Ё
        case 0xB8: return 0x0451;  // ё
        case 0xB9: return 0x2116;  // №
        case 0xA0: return 0x00A0;
        default: return 0xFFFD;
    }
}

}  // namespace

std::u16string utf8_to_u16(const std::string& s) {
    std::u16string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        size_t len = 0;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { out.push_back(0xFFFD); ++i; continue; }
        if (i + len > s.size()) { out.push_back(0xFFFD); break; }
        bool ok = true;
        for (size_t k = 1; k < len; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) { out.push_back(0xFFFD); ++i; continue; }
        i += len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

std::string u16_to_utf8(const std::u16string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t cp = s[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::u16string decode_text_bytes(const std::string& raw) {
    // UTF-16 LE BOM (классический «Юникод» Блокнота Windows)
    if (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF &&
        static_cast<unsigned char>(raw[1]) == 0xFE) {
        std::u16string out;
        out.reserve((raw.size() - 2) / 2);
        for (size_t i = 2; i + 1 < raw.size(); i += 2) {
            uint16_t lo = static_cast<unsigned char>(raw[i]);
            uint16_t hi = static_cast<unsigned char>(raw[i + 1]);
            out.push_back(static_cast<char16_t>(lo | (hi << 8)));
        }
        return out;
    }
    // UTF-16 BE BOM
    if (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFE &&
        static_cast<unsigned char>(raw[1]) == 0xFF) {
        std::u16string out;
        out.reserve((raw.size() - 2) / 2);
        for (size_t i = 2; i + 1 < raw.size(); i += 2) {
            uint16_t hi = static_cast<unsigned char>(raw[i]);
            uint16_t lo = static_cast<unsigned char>(raw[i + 1]);
            out.push_back(static_cast<char16_t>((hi << 8) | lo));
        }
        return out;
    }
    size_t off = 0;
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        off = 3;
    }
    std::string body = raw.substr(off);
    if (is_valid_utf8(body)) return utf8_to_u16(body);
    std::u16string out;
    out.reserve(body.size());
    for (char ch : body) out.push_back(cp1251_to_u16(static_cast<unsigned char>(ch)));
    return out;
}

char16_t to_lower_char(char16_t c) {
    if (c >= u'A' && c <= u'Z') return static_cast<char16_t>(c - u'A' + u'a');
    if (c >= 0x0410 && c <= 0x042F) return static_cast<char16_t>(c - 0x0410 + 0x0430);
    if (c == 0x0401) return 0x0451;
    return c;
}

std::u16string to_lower_u16(std::u16string s) {
    for (char16_t& c : s) c = to_lower_char(c);
    return s;
}

std::string to_lower_utf8(const std::string& s) {
    return u16_to_utf8(to_lower_u16(utf8_to_u16(s)));
}

// ============================================================================
// Файлы и настройки
// ============================================================================
bool read_file(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[8192];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        out.append(buf, n);
        if (out.size() > 4 * 1024 * 1024) break;
    }
    std::fclose(f);
    return true;
}

bool write_file(const std::string& path, const std::string& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    size_t written = data.empty() ? 0 : std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return written == data.size();
}

bool write_file_if_missing(const std::string& path, const std::string& data, size_t min_valid_size) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && static_cast<size_t>(st.st_size) >= min_valid_size) return false;
    return write_file(path, data);
}

bool file_signature(const std::string& path, int64_t& sig) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return false;
#if defined(__APPLE__)
    const int64_t ns = static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000000000LL +
                       static_cast<int64_t>(st.st_mtimespec.tv_nsec);
#elif defined(__linux__)
    const int64_t ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
                       static_cast<int64_t>(st.st_mtim.tv_nsec);
#else
    const int64_t ns = static_cast<int64_t>(st.st_mtime) * 1000000000LL;
#endif
    uint64_t h = static_cast<uint64_t>(ns) ^ (static_cast<uint64_t>(st.st_size) * 0x9E3779B97F4A7C15ULL);
    h ^= (h >> 30);
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= (h >> 27);
    sig = static_cast<int64_t>(h);
    return true;
}

bool IniFile::load(const std::string& path) {
    std::string raw;
    if (!read_file(path, raw)) return false;
    std::string line;
    for (size_t i = 0; i <= raw.size(); ++i) {
        char ch = (i < raw.size()) ? raw[i] : '\n';
        if (ch == '\r') continue;
        if (ch != '\n') { line.push_back(ch); continue; }
        size_t eq = line.find('=');
        if (!line.empty() && line[0] != '[' && line[0] != '#' && line[0] != ';' && eq != std::string::npos) {
            std::string key = line.substr(0, eq);
            std::string val = line.substr(eq + 1);
            while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
            values_[key] = val;
        }
        line.clear();
    }
    return true;
}

bool IniFile::save(const std::string& path) const {
    std::string out = "[Switcher]\n";
    for (const auto& kv : values_) out += kv.first + "=" + kv.second + "\n";
    return write_file(path, out);
}

int IniFile::get_int(const std::string& key, int def) const {
    auto it = values_.find(key);
    if (it == values_.end() || it->second.empty()) return def;
    char* end = nullptr;
    long v = std::strtol(it->second.c_str(), &end, 10);
    if (end == it->second.c_str()) return def;
    return static_cast<int>(v);
}

void IniFile::set_int(const std::string& key, int value) {
    values_[key] = std::to_string(value);
}

// ============================================================================
// Синтез чистых стерео WAV-звуков (44.1 кГц, 16 бит)
// ============================================================================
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
        int attack_frames = std::min(total_frames / 5, static_cast<int>(SAMPLE_RATE * 0.006));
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
            val = std::max(-32768, std::min(32767, val));
            pcm.push_back(static_cast<int16_t>(val));
            pcm.push_back(static_cast<int16_t>(val));
        }
    }

    const uint32_t data_bytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    const uint32_t riff_size = 36 + data_bytes;
    const uint32_t byte_rate = SAMPLE_RATE * CHANNELS * (BITS / 8);
    const uint16_t block_align = CHANNELS * (BITS / 8);
    const uint32_t fmt_size = 16;
    const uint16_t audio_fmt = 1;

    std::vector<uint8_t> wav(static_cast<size_t>(44) + data_bytes);
    uint8_t* p = wav.data();
    std::memcpy(p + 0, "RIFF", 4);
    std::memcpy(p + 4, &riff_size, 4);
    std::memcpy(p + 8, "WAVE", 4);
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
    if (data_bytes > 0) std::memcpy(p + 44, pcm.data(), data_bytes);
    return wav;
}

std::vector<uint8_t> builtin_sound_wav(SoundEvent ev) {
    switch (ev) {
        case SOUND_ON:  // восходящий аккорд: Авто (S)
            return synthesize_wav({{523.25, 523.25, 65, 0.42}, {783.99, 783.99, 95, 0.46}});
        case SOUND_OFF:  // нисходящий тон: Игровой (G)
            return synthesize_wav({{659.25, 659.25, 65, 0.42}, {440.00, 440.00, 95, 0.44}});
        case SOUND_SWITCH:
        default:  // мягкий щелчок-перелив при переводе слова
            return synthesize_wav({{540.0, 760.0, 42, 0.42}, {780.0, 920.0, 32, 0.28}});
    }
}

std::string default_exceptions_text() {
    return "# Словарь исключений Switcher (по одному слову в строке или через пробел)\n"
           "# Слова с цифрами (вроде cs2, 3d) игнорируются автоматически при наборе.\n"
           "# Русские слова здесь НИКОГДА не будут переключаться на английский:\n"
           "файл\nпрайс\nскрин\nстрейф\nфрейм\nтрейд\nскин\nерунда\nлучше\n\n"
           "# Английские слова и сокращения здесь НИКОГДА не будут переключаться на русский:\n"
           "cfg\nfps\ngpu\ncpu\nrgb\nbind\ngg\nwp\nafk\nstd\nstr\nvs\nos\nhttps\n";
}

std::string default_games_text_macos() {
    return "# Switcher (macOS): приложения, в которых Умный режим включает Игровой режим (G)\n"
           "# По одному в строке, регистр не важен. Поддерживаются:\n"
           "#   bundle id приложения            -> com.microsoft.VSCode\n"
           "#   имя приложения или исполняемого -> pycharm, Dota 2\n"
           "#   часть пути (обязательно с /)    -> /steamapps/common/\n"
           "# Узнать bundle id: osascript -e 'id of app \"Visual Studio Code\"'\n"
           "# Примечание: консольный nvim/vim работает внутри Terminal/iTerm2 — добавляйте GUI-клиент или сам терминал.\n"
           "\n"
           "# Редакторы кода и IDE\n"
           "com.microsoft.vscode\n"
           "com.microsoft.vscodeinsiders\n"
           "com.jetbrains.intellij\n"
           "com.jetbrains.intellij.ce\n"
           "com.jetbrains.pycharm\n"
           "com.jetbrains.pycharm.ce\n"
           "com.todesktop.230313mzl4w4u92\n"
           "cursor\n"
           "com.microsoft.visual-studio\n"
           "visual studio\n"
           "com.sublimetext.4\n"
           "com.sublimetext.3\n"
           "com.sublimetext.2\n"
           "sublime text\n"
           "com.neovide.neovide\n"
           "com.qvacua.vimr\n"
           "com.jetbrains.webstorm\n"
           "dev.zed.zed\n"
           "dev.zed.zed-preview\n"
           "zed\n"
           "notepad++\n"
           "notepad++.exe\n"
           "\n"
           "# Игры (большинство игр определяется автоматически по категории App Store и папкам Steam/Epic)\n"
           "cs2\n"
           "cs2.exe\n"
           "counter-strike 2\n"
           "com.roblox.robloxplayer\n"
           "dota2\n"
           "league of legends\n"
           "world of warcraft\n"
           "hearthstone\n"
           "minecraft\n"
           "acblackflag.exe\n"
           "bodycam.exe\n"
           "ridersrepublic.exe\n";
}

// ============================================================================
// Таблицы анализа слов (идентичны Windows 0.8)
// ============================================================================
namespace {

struct AnalysisTables {
    bool bad_en_bigram[128][128] = {{false}};
    bool bad_ru_bigram[128][128] = {{false}};
    std::vector<uint32_t> bad_en_trigrams;
    std::vector<uint32_t> bad_ru_trigrams;
    std::unordered_set<std::string> ru_short_words;
    std::unordered_set<std::string> en_short_words;
};

uint32_t pack_trigram(char a, char b, char c) {
    return static_cast<uint32_t>(static_cast<unsigned char>(a)) |
           (static_cast<uint32_t>(static_cast<unsigned char>(b)) << 8) |
           (static_cast<uint32_t>(static_cast<unsigned char>(c)) << 16);
}

const AnalysisTables& tables() {
    static const AnalysisTables t = [] {
        AnalysisTables r;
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
        for (const char* bg : BAD_EN_BIGRAMS_RAW)
            r.bad_en_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;

        static const char* BAD_RU_BIGRAMS_RAW[] = {
            "ao","aq","aw","ay","go","ia","ii","io","iq","is","iu","iw","ix","iz","lo","oa","od",
            "og","oi","ok","ol","oo","op","oq","or","os","ou","ov","ow","ox","oz","po","qa","qe","qi",
            "qo","qu","qw","ro","uo","wa","wh","wi","wo","wu","wy","xi","xo"
        };
        for (const char* bg : BAD_RU_BIGRAMS_RAW)
            r.bad_ru_bigram[static_cast<unsigned char>(bg[0])][static_cast<unsigned char>(bg[1])] = true;

        static const char* BAD_EN_TRIGRAMS_RAW[] = {
            "ghb","ghj","ghf","plh","xnj","rfr","tcn","tot","lkz","bkb","ytn","cnh",
            "djn","nfr","vjq","ndj","cdj","gjl","yfl","rnj","ult","rju","njr","plt","cnf",
            "njk","lfk","ckj","ljk","vju","gkj","crj"
        };
        for (const char* tg : BAD_EN_TRIGRAMS_RAW) r.bad_en_trigrams.push_back(pack_trigram(tg[0], tg[1], tg[2]));
        std::sort(r.bad_en_trigrams.begin(), r.bad_en_trigrams.end());

        static const char* BAD_RU_TRIGRAMS_RAW[] = {
            "and","ing","for","are","you","all","any","can","had","was",
            "its","use","con","pro","imp","fro"
        };
        for (const char* tg : BAD_RU_TRIGRAMS_RAW) r.bad_ru_trigrams.push_back(pack_trigram(tg[0], tg[1], tg[2]));
        std::sort(r.bad_ru_trigrams.begin(), r.bad_ru_trigrams.end());

        r.ru_short_words = {
            "d","r","j","e","b","z",
            "yf","gj","pf","bp","jn","lj","cj","rj","yt","yb","yj","jy","nj","ns","ds",
            ";t","lf","tt","b[","bv","tq","nt","ne","nf","xt","e;","f[","j[","jx",
            "lkz","gjl","yfl","ghb","ghj",",tp","bpj","jnj","rnj","xnj","ult","rfr","djn","nfr","tot","bkb","vjq","e;t","dfv","yfv","yfc","dfc","yb[","ybv","bvb"
        };
        r.en_short_words = {
            "i","to","at","is","it","if","as","by","or","an","my","we","me","up","go",
            "the","and","for","you","are","not","but","all","can","had","was","one","our","out","has","him","his","how","see","who","its","why","yes"
        };
        return r;
    }();
    return t;
}

bool is_bad_en_bigram(char a, char b) {
    unsigned char ua = static_cast<unsigned char>(a), ub = static_cast<unsigned char>(b);
    return (ua < 128 && ub < 128) ? tables().bad_en_bigram[ua][ub] : false;
}
bool is_bad_ru_bigram(char a, char b) {
    unsigned char ua = static_cast<unsigned char>(a), ub = static_cast<unsigned char>(b);
    return (ua < 128 && ub < 128) ? tables().bad_ru_bigram[ua][ub] : false;
}
bool is_bad_en_trigram(char a, char b, char c) {
    const auto& v = tables().bad_en_trigrams;
    return std::binary_search(v.begin(), v.end(), pack_trigram(a, b, c));
}
bool is_bad_ru_trigram(char a, char b, char c) {
    const auto& v = tables().bad_ru_trigrams;
    return std::binary_search(v.begin(), v.end(), pack_trigram(a, b, c));
}
bool is_en_vowel(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
}
bool is_ru_vowel_key(char c) {
    return c == 'f' || c == 't' || c == '`' || c == 'b' || c == 'j' || c == 'e' || c == 's' || c == '\'' || c == '.' || c == 'z';
}

bool is_plausible_ru(const std::string& s) {
    if (s.empty() || s[0] == ']' || s[0] == 'm' || s[0] == 's' || s[0] == '/') return false;
    // В русском языке слово на «ю» ('.') не начинается с «ю + гласная» и редких невозможных сочетаний
    // (это также защищает расширения .tsx, .jsx, .svg, .tgz, .fbx, .xlsx, .zst, .bz2, .dbf, .dxf)
    if (s[0] == '.' && s.size() >= 2) {
        const char c1 = s[1];
        if (is_ru_vowel_key(c1) || c1 == 'x' || c1 == 'i' || c1 == 'o' || c1 == 'w' || c1 == 'q' || c1 == ']' || c1 == 'm') {
            return false;
        }
        if (s.size() >= 3) {
            if (c1 == 'd' && s[2] != 't') return false;  // ювелир/ювентус, отсекает .dbf, .dxf
            if (c1 == 'c' && s[2] != 'n') return false;  // юстиция, отсекает .cjs
            if (c1 == 'v' && s[2] != 'j') return false;  // юмор, отсекает .vbs
        }
    }
    bool has_v = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '/') return false;
        if (is_ru_vowel_key(c)) {
            has_v = true;
            // После русской гласной никогда не идёт «ы» (s) или «ь» (m)
            if (i + 1 < s.size() && (s[i + 1] == 's' || s[i + 1] == 'm')) return false;
        }
    }
    if (!has_v) return false;
    for (size_t i = 0; i + 1 < s.size(); ++i)
        if (is_bad_ru_bigram(s[i], s[i + 1])) return false;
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
    for (size_t i = 0; i + 1 < s.size(); ++i)
        if (is_bad_en_bigram(s[i], s[i + 1])) return false;
    return true;
}

// Частые EN-слова/корни со стыками из BAD_EN_BIGRAMS (webcam, webhook, clipboard, upbeat, abc, blitz, waltz, enzyme, benz, abnormal и т.п.),
// которые не могут быть началом русских слов — не удаляем сами биграммы, чтобы не сломать магазин/зима/вирус/фирма/питание/идея.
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

// Имена директорий и файлов без английских гласных (src\main, pkg\app, db.dbf, tmp.svg, btn.tsx)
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

// Проверка русского слова, оканчивающегося на «ю» ('.'), когда пользователь нажал Пробел (играю, знаю, умею, дую, кую, ...)
bool is_ru_word_ending_with_dot(const std::string& s, bool after_en_word) {
    if (s.size() < 3 || s.back() != '.') return false;
    const std::string prefix = s.substr(0, s.size() - 1);
    if (!is_plausible_ru(s)) return false;
    if (is_builtin_en_word(prefix)) return false;

    if (prefix.size() == 2) {
        // Глаголы на -ую (дую, кую, сую, мую, ную, пую, чую, шую) — префикс не является EN-словом
        static const char* UNCONDITIONAL_UYU[] = {"le", "re", "ce", "ve", "ye", "ge", "xe", "ie"};
        for (const char* w : UNCONDITIONAL_UYU) {
            if (prefix == w) return true;
        }
        // рую (he.) / бую (be.): в английском he./be. встречаются в конце фраз — не трогаем после EN-слова
        if (!after_en_word && (prefix == "he" || prefix == "be")) return true;
        return !is_plausible_en(prefix);
    }

    if (!is_plausible_en(prefix)) return true;

    const char prev = prefix[prefix.size() - 2];
    const char last = prefix.back();
    const bool prev_pure_en_vowel = (prev == 'a' || prev == 'e' || prev == 'i' || prev == 'o' || prev == 'u');
    // В английском слово не оканчивается на <не-гласная (включая 'y') != l,r,f> + 'f' (играю=buhf., знаю=pyf., успеваю=ecgtdf.)
    if (last == 'f' && !(prev_pure_en_vowel || prev == 'l' || prev == 'r' || prev == 'f')) {
        return true;
    }
    // В английском слово не оканчивается на d/g/j/k/m/v/w/z + 't' (умею=evt.)
    if (last == 't' && (prev == 'd' || prev == 'g' || prev == 'j' || prev == 'k' ||
                        prev == 'm' || prev == 'v' || prev == 'w' || prev == 'z')) {
        return true;
    }
    return false;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    return !needle.empty() && haystack.find(needle) != std::string::npos;
}

std::string base_name(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

}  // namespace

// ============================================================================
// KeyTable
// ============================================================================
KeyTable::KeyTable() {
    space_.code = 0xFFFF;
    space_.id = ' ';
    space_.en_low = space_.en_up = space_.ru_low = space_.ru_up = u' ';
    load_pc_default();
}

bool KeyTable::is_cyrillic_letter(char16_t c) {
    char16_t l = to_lower_char(c);
    return (l >= 0x0430 && l <= 0x044F) || l == 0x0451;
}

char KeyTable::id_for_ru_letter(char16_t c) {
    // Позиции ЙЦУКЕН на ПК-раскладке: а..я (0x0430..0x044F) и ё
    static const char MAP[] = "f,dult;pbqrkvyjghcnea[wxio]sm'.z";
    char16_t l = to_lower_char(c);
    if (l == 0x0451) return '`';
    if (l >= 0x0430 && l <= 0x044F) return MAP[l - 0x0430];
    return 0;
}

const std::vector<LayoutEntry>& KeyTable::pc_layout_entries() {
    static const std::vector<LayoutEntry> entries = {
        {41, u'`', u'~', 0x0451, 0x0401},
        {2, u'1', u'!', u'1', u'!'},   {3, u'2', u'@', u'2', u'"'},  {4, u'3', u'#', u'3', 0x2116},
        {5, u'4', u'$', u'4', u';'},   {6, u'5', u'%', u'5', u'%'},  {7, u'6', u'^', u'6', u':'},
        {8, u'7', u'&', u'7', u'?'},   {9, u'8', u'*', u'8', u'*'},  {10, u'9', u'(', u'9', u'('},
        {11, u'0', u')', u'0', u')'},  {12, u'-', u'_', u'-', u'_'}, {13, u'=', u'+', u'=', u'+'},
        {43, u'\\', u'|', u'\\', u'/'},
        {16, u'q', u'Q', 0x0439, 0x0419}, {17, u'w', u'W', 0x0446, 0x0426}, {18, u'e', u'E', 0x0443, 0x0423},
        {19, u'r', u'R', 0x043A, 0x041A}, {20, u't', u'T', 0x0435, 0x0415}, {21, u'y', u'Y', 0x043D, 0x041D},
        {22, u'u', u'U', 0x0433, 0x0413}, {23, u'i', u'I', 0x0448, 0x0428}, {24, u'o', u'O', 0x0449, 0x0429},
        {25, u'p', u'P', 0x0437, 0x0417}, {26, u'[', u'{', 0x0445, 0x0425}, {27, u']', u'}', 0x044A, 0x042A},
        {30, u'a', u'A', 0x0444, 0x0424}, {31, u's', u'S', 0x044B, 0x042B}, {32, u'd', u'D', 0x0432, 0x0412},
        {33, u'f', u'F', 0x0430, 0x0410}, {34, u'g', u'G', 0x043F, 0x041F}, {35, u'h', u'H', 0x0440, 0x0420},
        {36, u'j', u'J', 0x043E, 0x041E}, {37, u'k', u'K', 0x043B, 0x041B}, {38, u'l', u'L', 0x0434, 0x0414},
        {39, u';', u':', 0x0436, 0x0416}, {40, u'\'', u'"', 0x044D, 0x042D},
        {44, u'z', u'Z', 0x044F, 0x042F}, {45, u'x', u'X', 0x0447, 0x0427}, {46, u'c', u'C', 0x0441, 0x0421},
        {47, u'v', u'V', 0x043C, 0x041C}, {48, u'b', u'B', 0x0438, 0x0418}, {49, u'n', u'N', 0x0442, 0x0422},
        {50, u'm', u'M', 0x044C, 0x042C}, {51, u',', u'<', 0x0431, 0x0411}, {52, u'.', u'>', 0x044E, 0x042E},
        {53, u'/', u'?', u'.', u','}
    };
    return entries;
}

void KeyTable::load_pc_default() {
    build_dynamic(pc_layout_entries());
}

bool KeyTable::build_dynamic(const std::vector<LayoutEntry>& entries) {
    std::vector<KeyDef> defs;
    std::unordered_set<uint16_t> seen;
    for (const auto& e : entries) {
        if (!seen.insert(e.code).second) continue;
        if (e.en_low < 0x20 || e.ru_low < 0x20 || e.en_low == 0x7F || e.ru_low == 0x7F) continue;

        KeyDef d;
        d.code = e.code;
        d.en_low = e.en_low;
        d.en_up = (e.en_up >= 0x20) ? e.en_up : e.en_low;
        d.ru_low = e.ru_low;
        d.ru_up = (e.ru_up >= 0x20) ? e.ru_up : e.ru_low;
        d.ru_is_letter = is_cyrillic_letter(d.ru_low);
        char16_t en_l = to_lower_char(d.en_low);
        d.en_is_letter = (en_l >= u'a' && en_l <= u'z');

        if (d.ru_is_letter) {
            d.id = id_for_ru_letter(d.ru_low);
        } else if (en_l > 0x20 && en_l < 0x7F) {
            d.id = static_cast<char>(en_l);
        } else {
            continue;
        }
        if (d.id == 0) continue;
        d.is_word_key = d.ru_is_letter || d.en_is_letter || en_l == u'/';
        defs.push_back(d);
    }
    if (defs.size() < 30) return false;
    defs_ = std::move(defs);
    rebuild_indexes();
    return true;
}

void KeyTable::rebuild_indexes() {
    by_code_.clear();
    en2ru_.clear();
    ru2en_.clear();
    en_id_.clear();
    ru_id_.clear();

    auto map_once = [](std::unordered_map<char16_t, char16_t>& m, char16_t from, char16_t to) {
        if (from != to && m.find(from) == m.end()) m.emplace(from, to);
    };

    for (size_t i = 0; i < defs_.size(); ++i) by_code_[defs_[i].code] = i;

    // 1. Клавиши слов (буквы и знаки, которые в другой раскладке являются буквами)
    for (const auto& d : defs_) {
        if (!d.is_word_key) continue;
        map_once(en2ru_, d.en_low, d.ru_low);
        map_once(en2ru_, d.en_up, d.ru_up);
        map_once(ru2en_, d.ru_low, d.en_low);
        map_once(ru2en_, d.ru_up, d.en_up);
        en_id_.emplace(d.en_low, d.id);
        en_id_.emplace(d.en_up, d.id);
        if (is_cyrillic_letter(d.ru_low)) ru_id_.emplace(d.ru_low, d.id);
        if (is_cyrillic_letter(d.ru_up)) ru_id_.emplace(d.ru_up, d.id);
    }
    // 2. Символы цифрового ряда с Shift (@ -> ", # -> №, $ -> ; ...), без перекрытия букв
    for (const auto& d : defs_) {
        if (d.is_word_key || d.en_up == d.ru_up) continue;
        map_once(en2ru_, d.en_up, d.ru_up);
        if (d.ru_up >= 0x80) map_once(ru2en_, d.ru_up, d.en_up);
    }
}

const KeyDef* KeyTable::find(uint16_t code) const {
    auto it = by_code_.find(code);
    return it == by_code_.end() ? nullptr : &defs_[it->second];
}

char16_t KeyTable::en_to_ru(char16_t c) const {
    auto it = en2ru_.find(c);
    return it == en2ru_.end() ? c : it->second;
}

char16_t KeyTable::ru_to_en(char16_t c) const {
    auto it = ru2en_.find(c);
    return it == ru2en_.end() ? c : it->second;
}

bool KeyTable::char_to_id(char16_t c, char& id, bool& is_ru) const {
    auto r = ru_id_.find(c);
    if (r != ru_id_.end()) { id = r->second; is_ru = true; return true; }
    auto e = en_id_.find(c);
    if (e != en_id_.end()) { id = e->second; is_ru = false; return true; }
    return false;
}

// ============================================================================
// Engine
// ============================================================================
Engine::Engine(Platform* platform) : platform_(platform) {}

void Engine::set_key_table(const KeyTable& table) {
    flush_pending();
    keys_ = table;
    reset_buffers();
    reset_shift_detector();
}

char16_t Engine::resolve_char(const TypedKey& k, bool to_ru) {
    if (to_ru) {
        bool upper = k.def->ru_is_letter ? (k.shift != k.caps) : k.shift;
        return upper ? k.def->ru_up : k.def->ru_low;
    }
    bool upper = k.def->en_is_letter ? (k.shift != k.caps) : k.shift;
    return upper ? k.def->en_up : k.def->en_low;
}

std::string Engine::extract_ids(const std::vector<TypedKey>& word) {
    std::string s;
    s.reserve(word.size());
    for (const auto& k : word) s.push_back(k.def->id);
    return s;
}

void Engine::reset_shift_detector() {
    shift_pressed_alone_ = false;
    has_last_shift_up_ = false;
    last_shift_up_time_ = 0;
    last_shift_side_ = 0;
}

void Engine::reset_buffers() {
    pending_.active = false;
    pending_.seq.clear();
    word_.clear();
    last_word_.clear();
    sentence_.clear();
    ignore_current_ = false;
    dot_after_en_ = false;
    last_was_en_shift_punct_ = false;
    expect_layout_active_ = false;
    has_sentence_lang_history_ = false;
    prev_word_was_en_ = false;
}

void Engine::reset_all() {
    reset_buffers();
    reset_shift_detector();
    shift_is_down_ = false;
}

void Engine::on_mouse_click() {
    reset_buffers();
    reset_shift_detector();
}

void Engine::on_focus_changed() {
    reset_buffers();
}

void Engine::push_sentence_key(const TypedKey& tk) {
    constexpr size_t MAX_SENTENCE_LEN = 256;
    if (sentence_.size() >= MAX_SENTENCE_LEN) sentence_.erase(sentence_.begin());
    sentence_.push_back(tk);
}

void Engine::do_switch_layout(bool to_ru) {
    platform_->switch_layout(to_ru);
    expect_layout_active_ = true;
    expect_layout_ru_ = to_ru;
    layout_switch_tick_ = platform_->now_ms();
    last_tick_ = layout_switch_tick_;
}

void Engine::replace_now(const ReplaceJob& job) {
    if (job.seq.empty()) return;
    int total_bs = static_cast<int>(job.seq.size()) + job.extra_bs;
    if (total_bs < 0) total_bs = 0;
    std::u16string text;
    text.reserve(job.seq.size() + 1);
    for (const auto& k : job.seq) text.push_back(resolve_char(k, job.to_ru));
    if (job.add_space) text.push_back(u' ');
    platform_->send_text(total_bs, text);
    do_switch_layout(job.to_ru);
}

void Engine::flush_pending() {
    if (!pending_.active) return;
    ReplaceJob job = std::move(pending_);
    pending_ = ReplaceJob();
    replace_now(job);
}

void Engine::schedule_replace(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs, bool add_space) {
    flush_pending();
    pending_.seq = seq;
    pending_.to_ru = to_ru;
    pending_.extra_bs = extra_bs;
    pending_.add_space = add_space;
    pending_.active = true;
    platform_->schedule_flush();
}

bool Engine::retype_if_layout_lagging(const TypedKey& tk, bool sys_ru) {
    if (expect_layout_active_ && sys_ru != expect_layout_ru_) {
        platform_->send_text(0, std::u16string(1, resolve_char(tk, expect_layout_ru_)));
        do_switch_layout(expect_layout_ru_);
        return true;
    }
    return false;
}

bool Engine::should_auto_switch(const std::vector<TypedKey>& word, bool is_ru) const {
    if (word.size() < 2) return false;
    const std::string s = extract_ids(word);

    if (!is_ru) {
        if (en_exc_prefixes_.count(s) || is_builtin_en_word(s) || !is_plausible_ru(s)) return false;
        // Знак с Shift в конце слова («Note:», «https:», «{», «C:») — это пунктуация, а не русская буква
        const TypedKey& last = word.back();
        if (last.shift && !last.def->en_is_letter) return false;

        for (size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '[' || c == ']' || c == ';') return true;
            if (c == '`') {
                // В раскладке «Русская (Apple)» клавиша «ё» — это обратный слэш '\':
                // не срабатываем на escape (\n, \t), пути (\Users, dir\, src\) и EN-слова после '\'
                if (word[i].def->en_low == u'\\') {
                    if (i == 0 && (s.size() == 2 || word[1].shift || is_plausible_en(s.substr(1)))) continue;
                    if (i + 1 == s.size() && i > 0 &&
                        (is_plausible_en(s.substr(0, i)) || is_common_path_segment(s.substr(0, i)))) {
                        continue;
                    }
                }
                return true;
            }
        }
        if (s[0] == '\'' || s[0] == ',') return true;

        if (s.size() >= 3) {
            for (size_t i = 1; i + 1 < s.size(); ++i)
                if (s[i] == '.' || s[i] == ',') return true;
            // Запятая или апостроф в конце слова — это русская «б»/«э», только если префикс не похож на EN-слово
            if ((s.back() == ',' || s.back() == '\'') && !is_plausible_en(s.substr(0, s.size() - 1))) return true;
            for (size_t i = 0; i + 1 < s.size(); ++i)
                if (is_bad_en_bigram(s[i], s[i + 1])) return true;
            for (size_t i = 0; i + 2 < s.size(); ++i)
                if (is_bad_en_trigram(s[i], s[i + 1], s[i + 2])) return true;
        }
        if (s.size() >= 5) {
            bool any_v = false;
            for (size_t i = s.size() - 5; i < s.size(); ++i)
                if (is_en_vowel(s[i])) any_v = true;
            if (!any_v) return true;
        }
    } else {
        if (ru_exc_prefixes_.count(s) || !is_plausible_en(s)) return false;
        if (s[0] == 'm' || s[0] == ']' || s[0] == 's') return true;
        for (size_t i = 0; i + 1 < s.size(); ++i)
            if (is_bad_ru_bigram(s[i], s[i + 1])) return true;
        for (size_t i = 0; i + 2 < s.size(); ++i)
            if (is_bad_ru_trigram(s[i], s[i + 1], s[i + 2])) return true;
    }
    return false;
}

void Engine::perform_manual_switch(bool from_double_shift) {
    // 1. В Игровом режиме переводим всю набранную фразу целиком
    if (!auto_enabled_ && !sentence_.empty()) {
        sentence_is_ru_ = !sentence_is_ru_;
        word_is_ru_ = sentence_is_ru_;
        last_word_is_ru_ = sentence_is_ru_;
        schedule_replace(sentence_, sentence_is_ru_, 0, false);
        play(SOUND_SWITCH);
        return;
    }
    // 2. В Авто-режиме переводим текущее слово
    if (!word_.empty()) {
        ignore_current_ = true;
        word_is_ru_ = !word_is_ru_;
        schedule_replace(word_, word_is_ru_, 0, false);
        play(SOUND_SWITCH);
        return;
    }
    // 3. Сразу после пробела — последнее слово
    if (!last_word_.empty()) {
        last_word_is_ru_ = !last_word_is_ru_;
        schedule_replace(last_word_, last_word_is_ru_, 0, false);
        play(SOUND_SWITCH);
        return;
    }
    if (!sentence_.empty()) {
        sentence_is_ru_ = !sentence_is_ru_;
        schedule_replace(sentence_, sentence_is_ru_, 0, false);
        play(SOUND_SWITCH);
        return;
    }
    // 4. Буферы пусты: в игре 2xShift не шлёт лишний Cmd+C (бег/присед на Shift)
    if (from_double_shift && is_game_window_active_) return;
    platform_->convert_selection();
}

bool Engine::handle_key(const KeyEvent& ev) {
    if (ev.down && pending_.active) flush_pending();
    if (ev.kind == KeyKind::Ignored) return false;

    // ----- Shift и детектор 2xShift -----
    if (ev.kind == KeyKind::Shift) {
        if (!ev.down) {
            shift_is_down_ = false;
            const uint64_t now = ev.time_ms;
            if (shift_pressed_alone_ && now - shift_down_time_ <= 350) {
                if (has_last_shift_up_ && cur_shift_side_ == last_shift_side_ && now - last_shift_up_time_ <= 400) {
                    reset_shift_detector();
                    perform_manual_switch(true);
                } else {
                    has_last_shift_up_ = true;
                    last_shift_up_time_ = now;
                    last_shift_side_ = cur_shift_side_;
                }
            } else {
                reset_shift_detector();
            }
            shift_pressed_alone_ = false;
        } else {
            if (ev.control || ev.option || ev.command) {
                // Системная смена раскладки (Ctrl/Option/Cmd + Shift)
                reset_buffers();
                reset_shift_detector();
            } else if (!shift_is_down_) {
                shift_down_time_ = ev.time_ms;
                cur_shift_side_ = ev.shift_side;
                shift_is_down_ = true;
                shift_pressed_alone_ = true;
            }
        }
        return false;
    }

    if (!ev.down) return false;

    // Любая другая клавиша отменяет одиночное нажатие Shift
    reset_shift_detector();
    const uint64_t now = ev.time_ms;

    // ----- Горячие клавиши F8 -----
    if (ev.kind == KeyKind::F8 && !ev.command) {
        if (ev.control && ev.shift) { platform_->request_quit(); return true; }
        if (ev.control && !ev.shift && !ev.option) { set_work_mode(WORK_MODE_SMART, true); return true; }
        if (ev.shift && !ev.control && !ev.option) { toggle_auto_game(); return true; }
        if (ev.option && !ev.control && !ev.shift) { toggle_mute(); return true; }
        if (!ev.control && !ev.shift && !ev.option) { perform_manual_switch(false); return true; }
    }

    if (ev.kind == KeyKind::Control || ev.kind == KeyKind::Option || ev.kind == KeyKind::Command) {
        if (ev.shift) reset_buffers();
        return false;
    }
    if (ev.kind == KeyKind::CapsLock) return false;

    if (now - last_tick_ > 8000) reset_buffers();
    last_tick_ = now;

    if (ev.control || ev.option || ev.command || ev.kind == KeyKind::Navigation || ev.kind == KeyKind::Enter ||
        ev.kind == KeyKind::Tab || ev.kind == KeyKind::Escape || ev.kind == KeyKind::Function || ev.kind == KeyKind::F8) {
        reset_buffers();
        return false;
    }

    // ----- Backspace -----
    if (ev.kind == KeyKind::Backspace) {
        last_was_en_shift_punct_ = false;
        dot_after_en_ = false;
        if (!word_.empty()) {
            word_.pop_back();
            if (word_.empty()) ignore_current_ = false;
        } else if (!last_word_.empty()) {
            TypedKey back_tk = last_word_.back();
            last_word_.pop_back();
            // Стёрли пробел после слова — возвращаем слово в редактируемый буфер
            if (back_tk.def->id == ' ' && !last_word_.empty() && last_word_.back().def->id != ' ') {
                word_ = std::move(last_word_);
                last_word_.clear();
                word_is_ru_ = last_word_is_ru_;
                ignore_current_ = true;
            }
        }
        if (!sentence_.empty()) sentence_.pop_back();
        return false;
    }

    // ----- Пробел -----
    if (ev.kind == KeyKind::Space) {
        last_was_en_shift_punct_ = false;
        dot_after_en_ = false;
        if (platform_->active_layout() == ActiveLayout::Other && !expect_layout_active_) {
            reset_buffers();
            return false;
        }
        bool switched = false;
        if (auto_enabled_ && !ignore_current_ && !word_.empty()) {
            const std::string s = extract_ids(word_);
            const bool single_upper = (word_.size() == 1 && word_[0].shift);
            const bool after_en_word = (has_sentence_lang_history_ && prev_word_was_en_);
            const bool block_single_after_en = (word_.size() == 1 && after_en_word);
            const auto& t = tables();

            const bool is_ru_dot_word = (!word_is_ru_ && !word_.back().shift &&
                                         is_ru_word_ending_with_dot(s, after_en_word) &&
                                         !en_exc_exact_.count(s.substr(0, s.size() - 1)));
            const bool is_known_ru = (t.ru_short_words.count(s) || ru_exc_exact_.count(s) || is_ru_dot_word);
            const bool is_known_en = (t.en_short_words.count(s) ||
                                      (s.size() >= 3 && en_exc_exact_.count(s) && !is_plausible_ru(s)));

            if (!word_is_ru_ && !single_upper && !block_single_after_en && is_known_ru &&
                !en_exc_exact_.count(s)) {
                word_is_ru_ = sentence_is_ru_ = true;
                schedule_replace(word_, true, 0, true);
                play(SOUND_SWITCH);
                switched = true;
            } else if (word_is_ru_ && is_known_en && !ru_exc_exact_.count(s)) {
                word_is_ru_ = sentence_is_ru_ = false;
                schedule_replace(word_, false, 0, true);
                play(SOUND_SWITCH);
                switched = true;
            }
        }
        const TypedKey sp_tk = {keys_.space(), false, false};
        if (!sentence_.empty()) push_sentence_key(sp_tk);
        if (!word_.empty()) {
            has_sentence_lang_history_ = true;
            prev_word_was_en_ = !word_is_ru_;
            last_word_ = word_;
            last_word_.push_back(sp_tk);
            last_word_is_ru_ = word_is_ru_;
        } else if (!last_word_.empty()) {
            last_word_.push_back(sp_tk);
        }
        word_.clear();
        ignore_current_ = false;
        return switched;
    }

    // ----- Символьные клавиши -----
    if (ev.kind != KeyKind::Character) {
        reset_buffers();
        return false;
    }
    const KeyDef* kd = keys_.find(ev.code);
    if (!kd) {
        reset_buffers();
        return false;
    }

    const ActiveLayout sys_layout = platform_->active_layout();
    if (expect_layout_active_) {
        const bool matched = (expect_layout_ru_ && sys_layout == ActiveLayout::Ru) ||
                             (!expect_layout_ru_ && sys_layout == ActiveLayout::En);
        if (matched || now - layout_switch_tick_ > 250) expect_layout_active_ = false;
    }
    // Третья раскладка (не RU и не EN: украинская, немецкая, французская и т.д.) — не вмешиваемся
    if (sys_layout == ActiveLayout::Other && !expect_layout_active_) {
        reset_buffers();
        return false;
    }
    const bool sys_ru = (sys_layout == ActiveLayout::Ru);
    const bool effective_ru = expect_layout_active_ ? expect_layout_ru_ : sys_ru;

    if (word_.empty()) {
        word_is_ru_ = effective_ru;
    } else if (!ignore_current_ && !expect_layout_active_ && sys_ru != word_is_ru_) {
        // Пользователь сменил раскладку системным сочетанием
        word_.clear();
        dot_after_en_ = false;
        word_is_ru_ = sys_ru;
    }
    if (sentence_.empty()) sentence_is_ru_ = effective_ru;

    const bool prev_was_en_shift_punct = last_was_en_shift_punct_;
    last_was_en_shift_punct_ = false;

    const TypedKey tk = {kd, ev.shift, ev.caps};
    push_sentence_key(tk);

    // Если предыдущий символ был '.' после валидного EN-слова (index.html, app.tsx, re.match),
    // любой следующий символ превращает токен в имя файла/свойство — не автопереключаем до пробела
    if (dot_after_en_) {
        dot_after_en_ = false;
        ignore_current_ = true;
    }

    // Цифры и знаки: сохраняем во фразе, но не ломаем токены вроде cs2 / utf-8 / snake_case
    if (!kd->is_word_key) {
        last_word_.clear();
        if ((!ev.shift && kd->id >= '0' && kd->id <= '9') || kd->id == '-') {
            word_.push_back(tk);
            ignore_current_ = true;
        } else {
            word_.clear();
            ignore_current_ = false;
        }
        return retype_if_layout_lagging(tk, sys_ru);
    }

    // Слэш в начале команды (/tp) или пути (a/b)
    if (kd->id == '/') {
        const bool slash_cmd = (!word_is_ru_ && word_.empty());
        last_word_.clear();
        word_.clear();
        ignore_current_ = slash_cmd;
        return retype_if_layout_lagging(tk, sys_ru);
    }

    // В раскладке «Русская (Apple)» клавиша '\' соответствует «ё»:
    // защищаем пути Windows (C:\Users, c:\Users, dir\file, src\main, pkg\app)
    if (!word_is_ru_ && kd->en_low == u'\\') {
        const bool is_drive_colon = (word_.size() == 2 && word_[0].def->en_is_letter &&
                                     word_[1].shift && word_[1].def->en_up == u':');
        if (is_drive_colon || (word_.empty() && prev_was_en_shift_punct)) {
            last_word_.clear();
            word_.clear();
            ignore_current_ = true;
            return retype_if_layout_lagging(tk, sys_ru);
        }
        if (!word_.empty()) {
            const std::string cur = extract_ids(word_);
            if (ev.shift || is_plausible_en(cur) || en_exc_exact_.count(cur) || is_common_path_segment(cur)) {
                last_word_.clear();
                word_.clear();
                ignore_current_ = true;
                return retype_if_layout_lagging(tk, sys_ru);
            }
        }
    }

    // Знак пунктуации с Shift в EN-раскладке после строчной EN-буквы/слова (Note:, https:, key:val, std::cout, dict{a})
    if (!word_is_ru_ && ev.shift && !kd->en_is_letter) {
        if (!word_.empty()) {
            const std::string cur = extract_ids(word_);
            const bool prev_lower = !word_.back().shift;
            const bool en_like = is_plausible_en(cur) || en_exc_exact_.count(cur) ||
                                 en_exc_prefixes_.count(cur) || is_builtin_en_word(cur) ||
                                 (cur.size() == 1 && cur[0] >= 'a' && cur[0] <= 'z');
            if (prev_lower && en_like) {
                last_word_.clear();
                word_.clear();
                ignore_current_ = false;
                last_was_en_shift_punct_ = true;
                return retype_if_layout_lagging(tk, sys_ru);
            }
        } else if (prev_was_en_shift_punct) {
            // Повторный знак пунктуации вроде std::cout
            last_word_.clear();
            last_was_en_shift_punct_ = true;
            return retype_if_layout_lagging(tk, sys_ru);
        }
    }

    // Точка в EN-раскладке: после валидного EN-слова (index.html, app.tsx, hello., buhf., le.)
    // сохраняем в word_ с флагом dot_after_en_ — на пробеле поймаем «играю/знаю/умею/дую»,
    // а на следующей букве защитим имя файла / расширение (.tsx, .svg, index.html, re.match).
    if (!word_is_ru_ && kd->id == '.' && !ev.shift && !word_.empty() && !ignore_current_) {
        const std::string cur = extract_ids(word_);
        if (is_plausible_en(cur) || en_exc_exact_.count(cur) || is_builtin_en_word(cur) || is_common_path_segment(cur)) {
            last_word_.clear();
            word_.push_back(tk);
            dot_after_en_ = true;
            return retype_if_layout_lagging(tk, sys_ru);
        }
    }

    last_word_.clear();
    word_.push_back(tk);

    if (auto_enabled_ && !ignore_current_ && should_auto_switch(word_, word_is_ru_)) {
        word_is_ru_ = !word_is_ru_;
        sentence_is_ru_ = word_is_ru_;
        ignore_current_ = true;
        schedule_replace(word_, word_is_ru_, -1, false);
        play(SOUND_SWITCH);
        return true;
    }

    // Раскладка ещё не успела переключиться — допечатываем букву в нужной раскладке
    return retype_if_layout_lagging(tk, sys_ru);
}

// ----- Режимы -----
void Engine::apply_auto_target(bool target_auto, bool play_sound_on_change) {
    if (target_auto == auto_enabled_) return;
    auto_enabled_ = target_auto;
    reset_buffers();
    platform_->mode_changed();
    if (play_sound_on_change) play(auto_enabled_ ? SOUND_ON : SOUND_OFF);
}

void Engine::set_work_mode(int mode, bool play_sound) {
    if (mode < WORK_MODE_SMART || mode > WORK_MODE_GAME) mode = WORK_MODE_SMART;
    work_mode_ = mode;
    const bool target = (mode == WORK_MODE_SMART) ? !is_game_window_active_ : (mode == WORK_MODE_AUTO);
    apply_auto_target(target, false);
    platform_->mode_changed();
    platform_->settings_changed();
    if (play_sound) play(auto_enabled_ ? SOUND_ON : SOUND_OFF);
}

void Engine::toggle_auto_game() {
    auto_enabled_ = !auto_enabled_;
    work_mode_ = auto_enabled_ ? WORK_MODE_AUTO : WORK_MODE_GAME;
    reset_buffers();
    platform_->settings_changed();
    platform_->mode_changed();
    play(auto_enabled_ ? SOUND_ON : SOUND_OFF);
}

bool Engine::is_game_app(const AppInfo& app) const {
    const std::string bundle = to_lower_utf8(app.bundle_id);
    std::string path = to_lower_utf8(app.exe_path);
    std::replace(path.begin(), path.end(), '\\', '/');
    const std::string exe = base_name(path);
    std::string exe_stem = exe;
    if (exe_stem.size() > 4 && exe_stem.compare(exe_stem.size() - 4, 4, ".exe") == 0) {
        exe_stem.resize(exe_stem.size() - 4);
    }
    const std::string name = to_lower_utf8(app.name);
    const std::string category = to_lower_utf8(app.category);

    // 1. Пользовательский список games.txt — высший приоритет
    for (const auto& raw_pat : games_) {
        if (raw_pat.empty()) continue;
        std::string pat = raw_pat;
        std::replace(pat.begin(), pat.end(), '\\', '/');
        if (pat.find('/') != std::string::npos) {
            if (contains_ci(path, pat)) return true;
            continue;
        }
        if (pat == bundle || pat == exe || pat == exe_stem || pat == name) return true;
    }

    // 2. Обычные программы (браузеры, мессенджеры, терминалы, лаунчеры) — всегда Авто
    static const char* NON_GAME_BUNDLES[] = {
        "com.apple.finder", "com.apple.safari", "com.google.chrome", "org.mozilla.firefox", "com.microsoft.edgemac",
        "com.brave.browser", "com.operasoftware.opera", "com.vivaldi.vivaldi", "ru.yandex.desktop.yandex-browser",
        "com.tdesktop.telegram", "ru.keepcoder.telegram", "com.hnc.discord", "com.tinyspeck.slackmacgap",
        "com.microsoft.teams2", "net.whatsapp.whatsapp", "com.apple.terminal", "com.googlecode.iterm2",
        "com.apple.dt.xcode", "com.apple.textedit", "com.apple.notes", "com.apple.mail", "com.apple.systempreferences",
        "com.valvesoftware.steam", "com.epicgames.epicgameslauncher", "org.videolan.vlc", "com.colliderli.iina",
        "io.mpv", "com.apple.quicktimeplayerx", "com.apple.dock", "com.apple.spotlight", "com.apple.loginwindow"
    };
    for (const char* ng : NON_GAME_BUNDLES)
        if (bundle == ng) return false;

    // 3. Категория приложения из Info.plist (public.app-category.games, *-games)
    if (contains_ci(category, "games")) return true;

    // 4. Типичные папки игр и лаунчеров
    static const char* GAME_DIRS[] = {
        "/steamapps/common/", "/epic games/", "/riot games/", "/battle.net/", "/world of warcraft/",
        "/gog games/", "/crossover/", "/whisky/", "/heroic/", "/games/"
    };
    for (const char* dir : GAME_DIRS)
        if (contains_ci(path, dir)) return true;

    // 5. Windows-игры через Wine / CrossOver / Whisky
    static const char* WINE_EXES[] = {"wine64-preloader", "wine-preloader", "wineloader", "wine64", "wine"};
    for (const char* w : WINE_EXES)
        if (exe == w) return true;

    return false;
}

bool Engine::evaluate_app(const AppInfo& app, bool play_sound_on_change) {
    const std::string bundle = to_lower_utf8(app.bundle_id);
    const bool transient =
        (bundle.empty() && app.exe_path.empty() && app.name.empty()) ||
        bundle == "com.fanon47.switcher" ||
        bundle == "com.apple.dock" ||
        bundle == "com.apple.controlcenter" ||
        bundle == "com.apple.notificationcenterui" ||
        bundle == "com.apple.systemuiserver";

    if (work_mode_ == WORK_MODE_SMART && transient) {
        return false;
    }

    if (!transient) {
        is_game_window_active_ = is_game_app(app);
    }
    bool target = auto_enabled_;
    if (work_mode_ == WORK_MODE_SMART) target = !is_game_window_active_;
    else if (work_mode_ == WORK_MODE_AUTO) target = true;
    else target = false;
    const bool changed = (target != auto_enabled_);
    apply_auto_target(target, play_sound_on_change);
    return changed;
}

// ----- Звук -----
void Engine::play(SoundEvent ev) {
    if (sound_mode_ == SOUND_MODE_OFF) return;
    if (sound_mode_ == SOUND_MODE_MODES_ONLY && ev == SOUND_SWITCH) return;
    platform_->play_sound(ev, sound_mode_);
}

void Engine::set_sound_mode(int mode, bool preview) {
    if (mode < SOUND_MODE_OFF || mode > SOUND_MODE_SYSTEM) mode = SOUND_MODE_BUILTIN;
    sound_mode_ = mode;
    if (mode != SOUND_MODE_OFF) last_active_sound_mode_ = mode;
    platform_->settings_changed();
    platform_->mode_changed();
    if (preview && mode != SOUND_MODE_OFF) play(mode == SOUND_MODE_MODES_ONLY ? SOUND_ON : SOUND_SWITCH);
}

void Engine::toggle_mute() {
    if (sound_mode_ != SOUND_MODE_OFF) {
        last_active_sound_mode_ = sound_mode_;
        sound_mode_ = SOUND_MODE_OFF;
    } else {
        sound_mode_ = last_active_sound_mode_;
        play(SOUND_ON);
    }
    platform_->settings_changed();
    platform_->mode_changed();
}

// ----- Словари -----
void Engine::set_data_files(const std::string& exceptions_path, const std::string& games_path,
                            const std::string& default_exceptions, const std::string& default_games) {
    exc_path_ = exceptions_path;
    games_path_ = games_path;
    default_exc_ = default_exceptions;
    default_games_ = default_games;
    exc_sig_ = games_sig_ = -1;
}

bool Engine::reload_files(bool force) {
    bool reloaded = false;
    auto reload_one = [&](const std::string& path, int64_t& sig, const std::string& def, bool is_games) {
        if (path.empty()) return;
        write_file_if_missing(path, def);
        int64_t cur = -1;
        if (!file_signature(path, cur)) return;
        if (!force && cur == sig) return;
        sig = cur;
        std::string raw;
        if (!read_file(path, raw)) return;
        const std::u16string text = decode_text_bytes(raw);
        if (is_games) load_games_text(text);
        else load_exceptions_text(text);
        reloaded = true;
    };
    reload_one(exc_path_, exc_sig_, default_exc_, false);
    reload_one(games_path_, games_sig_, default_games_, true);
    return reloaded;
}

void Engine::add_exception_word(const std::u16string& w) {
    bool has_ru = false, has_en = false;
    std::string seq;
    seq.reserve(w.size());
    for (char16_t c : w) {
        char id = 0;
        bool is_ru = false;
        if (!keys_.char_to_id(c, id, is_ru)) {
            // Слово содержит цифры или знаки (например cs2, 3d, 2r) — не вырезаем их молча,
            // иначе в словарь попадут обрывки (d, r, cs), ломающие переключение предлогов
            return;
        }
        (is_ru ? has_ru : has_en) = true;
        seq.push_back(id);
    }
    if (seq.empty() || (has_ru && has_en)) return;
    auto& prefixes = has_ru ? ru_exc_prefixes_ : en_exc_prefixes_;
    auto& exact = has_ru ? ru_exc_exact_ : en_exc_exact_;
    exact.insert(seq);
    for (size_t len = 2; len <= seq.size(); ++len) prefixes.insert(seq.substr(0, len));
}

void Engine::load_exceptions_text(const std::u16string& text) {
    ru_exc_prefixes_.clear();
    en_exc_prefixes_.clear();
    ru_exc_exact_.clear();
    en_exc_exact_.clear();
    std::u16string cur;
    bool in_comment = false;
    for (char16_t ch : text) {
        if (ch == u'#') in_comment = true;
        if (ch == u'\r' || ch == u'\n') {
            if (!cur.empty()) { add_exception_word(cur); cur.clear(); }
            in_comment = false;
        } else if (!in_comment) {
            if (ch == u' ' || ch == u'\t' || ch == u',' || ch == u';') {
                if (!cur.empty()) { add_exception_word(cur); cur.clear(); }
            } else {
                cur.push_back(ch);
            }
        }
    }
    if (!cur.empty()) add_exception_word(cur);
}

void Engine::load_games_text(const std::u16string& text) {
    games_.clear();
    std::u16string line;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char16_t ch = (i < text.size()) ? text[i] : u'\n';
        if (ch != u'\r' && ch != u'\n') { line.push_back(ch); continue; }
        const size_t hash = line.find(u'#');
        if (hash != std::u16string::npos) line.resize(hash);
        while (!line.empty() && (line.back() == u' ' || line.back() == u'\t')) line.pop_back();
        size_t start = 0;
        while (start < line.size() && (line[start] == u' ' || line[start] == u'\t')) ++start;
        if (start < line.size()) games_.push_back(u16_to_utf8(to_lower_u16(line.substr(start))));
        line.clear();
    }
}

// ----- Перевод выделенного текста -----
std::u16string Engine::convert_text(const std::u16string& text, bool current_ru, bool& out_to_ru) const {
    int en = 0, ru = 0;
    for (char16_t c : text) {
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')) ++en;
        else if ((c >= 0x0410 && c <= 0x044F) || c == 0x0401 || c == 0x0451) ++ru;
    }
    const bool to_ru = (en >= ru && en > 0) ? true : (ru > 0 ? false : !current_ru);
    out_to_ru = to_ru;
    std::u16string out;
    out.reserve(text.size());
    for (char16_t c : text) out.push_back(to_ru ? keys_.en_to_ru(c) : keys_.ru_to_en(c));
    return out;
}

void Engine::on_selection_converted(bool to_ru) {
    reset_buffers();
    do_switch_layout(to_ru);
    play(SOUND_SWITCH);
}

// ----- Настройки -----
void Engine::load_settings(const IniFile& ini) {
    int wm = ini.get_int("WorkMode", WORK_MODE_SMART);
    if (wm < WORK_MODE_SMART || wm > WORK_MODE_GAME) wm = WORK_MODE_SMART;
    work_mode_ = wm;
    if (wm == WORK_MODE_AUTO) auto_enabled_ = true;
    else if (wm == WORK_MODE_GAME) auto_enabled_ = false;

    int sm = ini.get_int("SoundMode", SOUND_MODE_BUILTIN);
    if (sm < SOUND_MODE_OFF || sm > SOUND_MODE_SYSTEM) sm = SOUND_MODE_BUILTIN;
    sound_mode_ = sm;

    int last = ini.get_int("LastActiveSoundMode", SOUND_MODE_BUILTIN);
    if (last < SOUND_MODE_BUILTIN || last > SOUND_MODE_SYSTEM) last = SOUND_MODE_BUILTIN;
    last_active_sound_mode_ = last;
}

void Engine::store_settings(IniFile& ini) const {
    ini.set_int("WorkMode", work_mode_);
    ini.set_int("SoundMode", sound_mode_);
    ini.set_int("LastActiveSoundMode", last_active_sound_mode_);
}

}  // namespace sw
