// Switcher — кроссплатформенное ядро (C++17, без зависимостей от ОС).
// Содержит всю «умную» логику версии 0.8: анализ слов, биграммы/триграммы, короткие слова,
// словари exceptions.txt / games.txt, 2xShift, режимы Умный / Авто / Игровой, синтез звуков.
// Платформенный слой (macOS: main_macos.mm) реализует интерфейс sw::Platform.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sw {

constexpr const char* kCoreVersion = "0.9.0-macos";

enum class ActiveLayout : int { En = 0, Ru = 1, Other = 2 };

enum WorkMode : int { WORK_MODE_SMART = 0, WORK_MODE_AUTO = 1, WORK_MODE_GAME = 2 };
enum SoundEvent : int { SOUND_SWITCH = 1, SOUND_ON = 2, SOUND_OFF = 3 };
enum SoundMode : int {
    SOUND_MODE_OFF = 0,
    SOUND_MODE_BUILTIN = 1,
    SOUND_MODE_MODES_ONLY = 2,
    SOUND_MODE_CUSTOM = 3,
    SOUND_MODE_SYSTEM = 4
};

// ===================== Unicode =====================
std::u16string utf8_to_u16(const std::string& s);
std::string u16_to_utf8(const std::u16string& s);
std::u16string decode_text_bytes(const std::string& raw);  // UTF-16 LE/BE (с BOM), UTF-8 (с BOM или без) либо CP1251
char16_t to_lower_char(char16_t c);
std::u16string to_lower_u16(std::u16string s);
std::string to_lower_utf8(const std::string& s);

// ===================== Файлы =====================
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
// Пишет файл, только если его нет или он меньше min_valid_size байт (не трогает пользовательские файлы).
bool write_file_if_missing(const std::string& path, const std::string& data, size_t min_valid_size = 1);
bool file_signature(const std::string& path, int64_t& sig);

class IniFile {
public:
    bool load(const std::string& path);
    bool save(const std::string& path) const;
    int get_int(const std::string& key, int def) const;
    void set_int(const std::string& key, int value);

private:
    std::map<std::string, std::string> values_;
};

// ===================== Звуки =====================
struct ToneSeg {
    double freq_start;
    double freq_end;
    int duration_ms;
    double volume;
};
std::vector<uint8_t> synthesize_wav(const std::vector<ToneSeg>& segs);
std::vector<uint8_t> builtin_sound_wav(SoundEvent ev);

std::string default_exceptions_text();
std::string default_games_text_macos();

// ===================== Клавиши и раскладки =====================
struct KeyDef {
    uint16_t code = 0;  // платформенный код физической клавиши (macOS kVK_*, Windows scan code)
    char id = 0;        // канонический идентификатор клавиши (символ ПК-раскладки QWERTY/ЙЦУКЕН)
    char16_t en_low = 0, en_up = 0, ru_low = 0, ru_up = 0;
    bool en_is_letter = false;
    bool ru_is_letter = false;
    bool is_word_key = false;  // участвует ли клавиша в анализе слова
};

struct LayoutEntry {
    uint16_t code;
    char16_t en_low, en_up, ru_low, ru_up;
};

class KeyTable {
public:
    KeyTable();
    void load_pc_default();  // таблица ПК (коды = scan codes Windows), используется в тестах и как резерв
    bool build_dynamic(const std::vector<LayoutEntry>& entries);

    const KeyDef* find(uint16_t code) const;
    const KeyDef* space() const { return &space_; }
    const std::vector<KeyDef>& defs() const { return defs_; }

    char16_t en_to_ru(char16_t c) const;
    char16_t ru_to_en(char16_t c) const;
    bool char_to_id(char16_t c, char& id, bool& is_ru) const;

    static char id_for_ru_letter(char16_t c);
    static bool is_cyrillic_letter(char16_t c);
    static const std::vector<LayoutEntry>& pc_layout_entries();

private:
    void rebuild_indexes();

    std::vector<KeyDef> defs_;
    KeyDef space_;
    std::unordered_map<uint16_t, size_t> by_code_;
    std::unordered_map<char16_t, char16_t> en2ru_, ru2en_;
    std::unordered_map<char16_t, char> en_id_, ru_id_;
};

// ===================== События и платформа =====================
enum class KeyKind {
    Character,   // клавиша основного блока (буква, цифра, знак)
    Space,
    Backspace,
    Shift,
    Control,
    Option,
    Command,
    CapsLock,
    Navigation,  // стрелки, Home/End, PageUp/PageDown, Forward Delete
    Enter,
    Tab,
    Escape,
    F8,
    Function,    // прочие функциональные клавиши
    Ignored      // мультимедийные и неизвестные системные клавиши
};

struct KeyEvent {
    KeyKind kind = KeyKind::Ignored;
    bool down = true;
    uint16_t code = 0;   // для Character — код физической клавиши
    int shift_side = 0;  // для Shift: 1 = левый, 2 = правый
    bool shift = false, control = false, option = false, command = false, caps = false;
    uint64_t time_ms = 0;
};

struct AppInfo {
    std::string bundle_id;  // macOS bundle identifier
    std::string exe_path;   // полный путь к исполняемому файлу
    std::string name;       // отображаемое имя приложения
    std::string category;   // LSApplicationCategoryType
};

class Platform {
public:
    virtual ~Platform() = default;
    virtual bool is_ru_layout_active() = 0;
    virtual ActiveLayout active_layout() { return is_ru_layout_active() ? ActiveLayout::Ru : ActiveLayout::En; }
    virtual void switch_layout(bool to_ru) = 0;
    virtual void send_text(int backspaces, const std::u16string& text) = 0;
    virtual void play_sound(SoundEvent ev, int sound_mode) = 0;
    virtual void schedule_flush() = 0;     // асинхронно вызвать Engine::flush_pending()
    virtual void convert_selection() = 0;  // перевести выделенный текст через буфер обмена
    virtual void mode_changed() = 0;       // обновить иконку и меню
    virtual void request_quit() = 0;
    virtual void settings_changed() = 0;   // сохранить настройки
    virtual uint64_t now_ms() = 0;
};

struct TypedKey {
    const KeyDef* def;
    bool shift;
    bool caps;
};

// ===================== Движок =====================
class Engine {
public:
    explicit Engine(Platform* platform);

    // Клавиатура. Возвращает true, если событие нужно поглотить.
    bool handle_key(const KeyEvent& ev);
    void on_mouse_click();
    void on_focus_changed();
    bool has_pending() const { return pending_.active; }
    void flush_pending();
    void reset_all();

    // Раскладка
    const KeyTable& keys() const { return keys_; }
    void set_key_table(const KeyTable& table);

    // Режимы
    bool auto_enabled() const { return auto_enabled_; }
    int work_mode() const { return work_mode_; }
    bool is_game_window_active() const { return is_game_window_active_; }
    void set_work_mode(int mode, bool play_sound);
    void toggle_auto_game();
    bool evaluate_app(const AppInfo& app, bool play_sound_on_change);  // true, если режим изменился
    bool is_game_app(const AppInfo& app) const;

    // Звук
    int sound_mode() const { return sound_mode_; }
    void set_sound_mode(int mode, bool preview);
    void toggle_mute();
    void play(SoundEvent ev);

    // Словари
    void set_data_files(const std::string& exceptions_path, const std::string& games_path,
                        const std::string& default_exceptions, const std::string& default_games);
    bool reload_files(bool force);
    void load_exceptions_text(const std::u16string& text);
    void load_games_text(const std::u16string& text);

    // Перевод выделенного текста
    std::u16string convert_text(const std::u16string& text, bool current_ru, bool& out_to_ru) const;
    void on_selection_converted(bool to_ru);

    // Настройки
    void load_settings(const IniFile& ini);
    void store_settings(IniFile& ini) const;

private:
    struct ReplaceJob {
        std::vector<TypedKey> seq;
        bool to_ru = false;
        int extra_bs = 0;
        bool add_space = false;
        bool active = false;
    };

    void reset_buffers();
    void reset_shift_detector();
    void push_sentence_key(const TypedKey& tk);
    void perform_manual_switch(bool from_double_shift);
    void schedule_replace(const std::vector<TypedKey>& seq, bool to_ru, int extra_bs, bool add_space);
    void replace_now(const ReplaceJob& job);
    void do_switch_layout(bool to_ru);
    bool retype_if_layout_lagging(const TypedKey& tk, bool sys_ru);
    void apply_auto_target(bool target_auto, bool play_sound_on_change);
    bool should_auto_switch(const std::vector<TypedKey>& word, bool is_ru) const;
    void add_exception_word(const std::u16string& w);
    static char16_t resolve_char(const TypedKey& k, bool to_ru);
    static std::string extract_ids(const std::vector<TypedKey>& word);

    Platform* platform_;
    KeyTable keys_;

    std::vector<TypedKey> word_, last_word_, sentence_;
    bool word_is_ru_ = false;
    bool last_word_is_ru_ = false;
    bool sentence_is_ru_ = false;
    bool has_sentence_lang_history_ = false;
    bool prev_word_was_en_ = false;
    bool ignore_current_ = false;
    bool dot_after_en_ = false;
    bool last_was_en_shift_punct_ = false;

    bool auto_enabled_ = true;
    int work_mode_ = WORK_MODE_SMART;
    int sound_mode_ = SOUND_MODE_BUILTIN;
    int last_active_sound_mode_ = SOUND_MODE_BUILTIN;
    bool is_game_window_active_ = false;

    bool expect_layout_active_ = false;
    bool expect_layout_ru_ = false;
    uint64_t layout_switch_tick_ = 0;
    uint64_t last_tick_ = 0;

    ReplaceJob pending_;

    // Детектор 2xShift
    uint64_t shift_down_time_ = 0;
    uint64_t last_shift_up_time_ = 0;
    int cur_shift_side_ = 0;
    int last_shift_side_ = 0;
    bool has_last_shift_up_ = false;
    bool shift_pressed_alone_ = false;
    bool shift_is_down_ = false;

    // Словари
    std::unordered_set<std::string> ru_exc_prefixes_, en_exc_prefixes_, ru_exc_exact_, en_exc_exact_;
    std::vector<std::string> games_;
    std::string exc_path_, games_path_, default_exc_, default_games_;
    int64_t exc_sig_ = -1;
    int64_t games_sig_ = -1;
};

}  // namespace sw
