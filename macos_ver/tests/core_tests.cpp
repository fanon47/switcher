// Тесты кроссплатформенного ядра Switcher.
// Эмулируют реальную печать: «виртуальное поле ввода» + системная раскладка + события клавиатуры.
// Сборка на Windows:  g++ -std=c++17 core/switcher_core.cpp tests/core_tests.cpp -o build/core_tests.exe
// Сборка на macOS:    ./build_macos.sh test
#include "../core/switcher_core.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failed = 0;
int g_passed = 0;

void check(bool cond, const char* name, const std::string& details = std::string()) {
    if (cond) {
        ++g_passed;
        std::printf("  [PASS] %s\n", name);
    } else {
        ++g_failed;
        std::printf("  [FAIL] %s %s\n", name, details.c_str());
    }
}

std::string show(const std::u16string& s) { return "got: \"" + sw::u16_to_utf8(s) + "\""; }

// ----- Фейковая платформа: текстовое поле + раскладка -----
struct FakePlatform : sw::Platform {
    bool layout_ru = false;
    sw::ActiveLayout layout_override = sw::ActiveLayout::En;
    bool use_layout_override = false;
    std::u16string text;
    bool flush_requested = false;
    bool selection_requested = false;
    bool quit_requested = false;
    int sounds = 0;
    uint64_t clock = 100000;

    bool is_ru_layout_active() override { return active_layout() == sw::ActiveLayout::Ru; }
    sw::ActiveLayout active_layout() override {
        if (use_layout_override) return layout_override;
        return layout_ru ? sw::ActiveLayout::Ru : sw::ActiveLayout::En;
    }
    void switch_layout(bool to_ru) override {
        layout_ru = to_ru;
        if (use_layout_override) layout_override = to_ru ? sw::ActiveLayout::Ru : sw::ActiveLayout::En;
    }
    void send_text(int backspaces, const std::u16string& t) override {
        for (int i = 0; i < backspaces && !text.empty(); ++i) text.pop_back();
        text += t;
    }
    void play_sound(sw::SoundEvent, int) override { ++sounds; }
    void schedule_flush() override { flush_requested = true; }
    void convert_selection() override { selection_requested = true; }
    void mode_changed() override {}
    void request_quit() override { quit_requested = true; }
    void settings_changed() override {}
    uint64_t now_ms() override { return clock; }
};

struct Harness {
    FakePlatform plat;
    sw::Engine eng{&plat};

    Harness(int mode = sw::WORK_MODE_AUTO, bool ru = false) {
        plat.layout_ru = ru;
        sw::KeyTable t;
        t.load_pc_default();
        eng.set_key_table(t);
        eng.set_work_mode(mode, false);
        eng.load_exceptions_text(sw::utf8_to_u16(sw::default_exceptions_text()));
        eng.load_games_text(sw::utf8_to_u16(sw::default_games_text_macos()));
    }

    void pump() {
        while (plat.flush_requested) {
            plat.flush_requested = false;
            eng.flush_pending();
        }
    }

    sw::KeyEvent base(sw::KeyKind kind, bool down) {
        sw::KeyEvent ev;
        ev.kind = kind;
        ev.down = down;
        ev.time_ms = plat.clock;
        return ev;
    }

    // Нажатие физической клавиши: если ядро не поглотило — «ОС» печатает символ текущей раскладки
    void key(uint16_t code, bool shift = false) {
        const sw::KeyDef* d = eng.keys().find(code);
        sw::KeyEvent ev = base(sw::KeyKind::Character, true);
        ev.code = code;
        ev.shift = shift;
        bool swallowed = eng.handle_key(ev);
        if (!swallowed && d) plat.text.push_back(plat.layout_ru ? (shift ? d->ru_up : d->ru_low) : (shift ? d->en_up : d->en_low));
        pump();
        ev.down = false;
        eng.handle_key(ev);
        plat.clock += 45;
    }

    void space() {
        sw::KeyEvent ev = base(sw::KeyKind::Space, true);
        if (!eng.handle_key(ev)) plat.text.push_back(u' ');
        pump();
        plat.clock += 45;
    }

    void backspace() {
        sw::KeyEvent ev = base(sw::KeyKind::Backspace, true);
        if (!eng.handle_key(ev) && !plat.text.empty()) plat.text.pop_back();
        pump();
        plat.clock += 45;
    }

    void shift_event(bool down, int side = 1) {
        sw::KeyEvent ev = base(sw::KeyKind::Shift, down);
        ev.shift_side = side;
        ev.shift = down;
        eng.handle_key(ev);
        pump();
    }

    void double_shift(int side = 1) {
        plat.clock += 500;
        shift_event(true, side);  plat.clock += 60;
        shift_event(false, side); plat.clock += 90;
        shift_event(true, side);  plat.clock += 60;
        shift_event(false, side); plat.clock += 500;
    }

    // Печать по физическим клавишам, заданным латинскими символами ПК-раскладки
    void type_keys(const std::string& ascii) {
        for (char c : ascii) {
            if (c == ' ') { space(); continue; }
            bool found = false;
            for (const auto& d : eng.keys().defs()) {
                if (d.en_low == static_cast<char16_t>(c)) { key(d.code, false); found = true; break; }
                if (d.en_up == static_cast<char16_t>(c)) { key(d.code, true); found = true; break; }
            }
            if (!found) std::printf("  !! no key for '%c'\n", c);
        }
    }

    // Печать русского слова «по клавишам» (как будто пользователь забыл переключить раскладку)
    void type_ru_keys(const std::u16string& ru) {
        for (char16_t c : ru) {
            if (c == u' ') { space(); continue; }
            for (const auto& d : eng.keys().defs()) {
                if (d.ru_low == c) { key(d.code, false); break; }
                if (d.ru_up == c) { key(d.code, true); break; }
            }
        }
    }
};

void test_key_table() {
    std::printf("\n== KeyTable ==\n");
    sw::KeyTable t;
    t.load_pc_default();
    // id букв ЙЦУКЕН должны совпадать с Windows 0.8
    std::string ids;
    for (char16_t c : std::u16string(u"йцукенгшщзхъфывапролджэячсмитьбюё")) ids.push_back(sw::KeyTable::id_for_ru_letter(c));
    check(ids == "qwertyuiop[]asdfghjkl;'zxcvbnm,.`", "ID букв ЙЦУКЕН как в Windows 0.8", "got: " + ids);

    const sw::KeyDef* slash = t.find(53);
    check(slash && slash->id == '/' && slash->is_word_key, "Клавиша / — клавиша слова (id '/')");
    const sw::KeyDef* two = t.find(3);
    check(two && two->id == '2' && !two->is_word_key, "Цифра 2 — не клавиша слова");
    check(t.en_to_ru(u'@') == u'"' && t.en_to_ru(u'#') == 0x2116, "Перевод @ -> \" и # -> №");
    check(t.ru_to_en(u'.') == u'/' && t.ru_to_en(u',') == u'?' && t.ru_to_en(0x2116) == u'#', "Перевод . -> / , -> ? № -> #");

    // Динамическая раскладка: «ё» на другой физической клавише (как в «Русская (Apple)»)
    std::vector<sw::LayoutEntry> apple = sw::KeyTable::pc_layout_entries();
    for (auto& e : apple) {
        if (e.code == 41) { e.ru_low = u']'; e.ru_up = u'['; }        // ` -> ] [
        if (e.code == 43) { e.ru_low = 0x0451; e.ru_up = 0x0401; }   // \ -> ё Ё
    }
    sw::KeyTable a;
    check(a.build_dynamic(apple), "Динамическая сборка раскладки Apple-типа");
    const sw::KeyDef* yo = a.find(43);
    check(yo && yo->id == '`' && yo->is_word_key, "«ё» на клавише \\ получает id '`'");
    const sw::KeyDef* grave = a.find(41);
    check(grave && !grave->is_word_key, "Клавиша ` без русской буквы — не клавиша слова");
}

void test_auto_switch() {
    std::printf("\n== Автопереключение ==\n");
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("ghbdtn ");
        check(h.plat.text == u"привет ", "ghbdtn -> привет", show(h.plat.text));
        check(h.plat.layout_ru, "Раскладка переключилась на RU");
    }
    {
        Harness h(sw::WORK_MODE_AUTO, true);
        h.type_keys("hello ");
        check(h.plat.text == u"hello ", "руддщ -> hello", show(h.plat.text));
        check(!h.plat.layout_ru, "Раскладка переключилась на EN");
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"как дела ");
        check(h.plat.text == u"как дела ", "rfr ltkf -> как дела", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("z ");
        check(h.plat.text == u"я ", "Короткое слово z -> я", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("cs2 cfg http ");
        check(h.plat.text == u"cs2 cfg http ", "cs2 / cfg / http остаются латиницей", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("https://github.com ");
        check(h.plat.text == u"https://github.com ", "URL https://github.com не ломается", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("Note: the code works ");
        check(h.plat.text == u"Note: the code works ", "Английская фраза с двоеточием не ломается", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("night light right don't can't it's ");
        check(h.plat.text == u"night light right don't can't it's ",
              "night / light / right и сокращения don't / can't / it's остаются EN", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("kexit ");
        check(h.plat.text == u"лучше ", "Слово из исключений kexit + пробел -> лучше", show(h.plat.text));
        check(h.plat.layout_ru, "После kexit -> лучше раскладка RU");
    }
    {
        Harness h(sw::WORK_MODE_AUTO, true);
        h.type_ru_keys(u"лучше ");
        check(h.plat.text == u"лучше ", "Русское слово лучше в исключениях не переводится в EN", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, true);
        h.type_ru_keys(u"мы ");
        check(h.plat.text == u"мы ", "Русское «мы» (vs) не портится словарём исключений", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.eng.load_exceptions_text(u"");
        h.type_keys("cfg ");
        check(h.plat.text == u"сап ", "Без исключений cfg переводится (проверка словаря)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_GAME, false);
        h.type_keys("ghbdtn ");
        check(h.plat.text == u"ghbdtn ", "Игровой режим: автопереключение выключено", show(h.plat.text));
    }
    // Регрессии: буква «ю» (точка), расширения файлов, запятые в EN, раскладка «Русская (Apple)»
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"люблю ");
        check(h.plat.text == u"люблю ", "k.,k. -> люблю (буква «ю» в EN-раскладке)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"люди ");
        check(h.plat.text == u"люди ", "k.lb -> люди (буква «ю»)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"ключ ");
        check(h.plat.text == u"ключ ", "rk.x -> ключ (буква «ю»)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"июль ");
        check(h.plat.text == u"июль ", "b.km -> июль (буква «ю»)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("index.html main.cpp file.txt ");
        check(h.plat.text == u"index.html main.cpp file.txt ", "Имена файлов с точкой не ломаются", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("yes, please. end, start ");
        check(h.plat.text == u"yes, please. end, start ", "Английская пунктуация (. и ,) не ломается", show(h.plat.text));
    }
    {
        // Раскладка «Русская (Apple)»: «ё» на клавише '\'
        Harness h(sw::WORK_MODE_AUTO, false);
        std::vector<sw::LayoutEntry> apple = sw::KeyTable::pc_layout_entries();
        for (auto& e : apple) {
            if (e.code == 41) { e.ru_low = u']'; e.ru_up = u'['; }
            if (e.code == 43) { e.ru_low = 0x0451; e.ru_up = 0x0401; }
        }
        sw::KeyTable t;
        t.build_dynamic(apple);
        h.eng.set_key_table(t);

        h.type_keys("\\n \\t dir\\file ");
        check(h.plat.text == u"\\n \\t dir\\file ", "Apple-раскладка: \\n, \\t и dir\\file не переключаются в «ё»", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        std::vector<sw::LayoutEntry> apple = sw::KeyTable::pc_layout_entries();
        for (auto& e : apple) {
            if (e.code == 41) { e.ru_low = u']'; e.ru_up = u'['; }
            if (e.code == 43) { e.ru_low = 0x0451; e.ru_up = 0x0401; }
        }
        sw::KeyTable t;
        t.build_dynamic(apple);
        h.eng.set_key_table(t);

        h.type_ru_keys(u"всё ");
        check(h.plat.text == u"всё ", "Apple-раскладка: dc\\ -> всё", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        std::vector<sw::LayoutEntry> apple = sw::KeyTable::pc_layout_entries();
        for (auto& e : apple) {
            if (e.code == 41) { e.ru_low = u']'; e.ru_up = u'['; }
            if (e.code == 43) { e.ru_low = 0x0451; e.ru_up = 0x0401; }
        }
        sw::KeyTable t;
        t.build_dynamic(apple);
        h.eng.set_key_table(t);

        h.type_ru_keys(u"ёлка ");
        check(h.plat.text == u"ёлка ", "Apple-раскладка: \\krf -> ёлка", show(h.plat.text));
    }
    // Регрессии v0.9: расширения файлов, частые EN-слова, код, «ю» на конце слова, пути Apple, цифры в exceptions.txt, третья раскладка
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("app.tsx mod.jsx icon.svg arc.tgz file.cjs db.dbf mesh.fbx scr.vbs cad.dxf book.xlsx pack.zst raw.bz2 ");
        check(h.plat.text == u"app.tsx mod.jsx icon.svg arc.tgz file.cjs db.dbf mesh.fbx scr.vbs cad.dxf book.xlsx pack.zst raw.bz2 ",
              "Расширения с именами файлов (.tsx/.jsx/.svg/.tgz/.cjs/.dbf/.fbx/.vbs/.dxf/.xlsx/.zst/.bz2) не ломаются", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys(".tsx .jsx .svg .tgz .cjs .dbf .fbx .vbs .dxf .xlsx .zst .bz2 ");
        check(h.plat.text == u".tsx .jsx .svg .tgz .cjs .dbf .fbx .vbs .dxf .xlsx .zst .bz2 ",
              "Голые расширения (.tsx/.jsx/.svg/...) не ломаются", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("object subject submit subnet webcam webhook webmail clipboard upbeat faq abc blitz waltz enzyme benz spf strcmp strchr ");
        check(h.plat.text == u"object subject submit subnet webcam webhook webmail clipboard upbeat faq abc blitz waltz enzyme benz spf strcmp strchr ",
              "Частые EN-слова и C-функции (object/webcam/clipboard/abc/blitz/enzyme/strcmp...) остаются EN", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("key:val std::cout dict{a} re.match ");
        check(h.plat.text == u"key:val std::cout dict{a} re.match ",
              "Код и пунктуация внутри токена (key:val, std::cout, dict{a}, re.match) не ломаются", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"магазин зима вирус фирма лиса рис питание читает идея тяжело ");
        check(h.plat.text == u"магазин зима вирус фирма лиса рис питание читает идея тяжело ",
              "Русские слова (магазин/зима/вирус/фирма/лиса/рис/питание/читает/идея/тяжело) по-прежнему переключаются", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"играю ");
        check(h.plat.text == u"играю ", "buhf. -> играю", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"знаю ");
        check(h.plat.text == u"знаю ", "pyf. -> знаю", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"умею ");
        check(h.plat.text == u"умею ", "evt. -> умею", show(h.plat.text));
    }
    {
        const std::u16string verbs[] = {u"дую ", u"кую ", u"рую ", u"сую ", u"мую ", u"ную ", u"пую ", u"чую ", u"шую ", u"бую "};
        bool all_ok = true;
        std::string failed_info;
        for (const auto& v : verbs) {
            Harness h(sw::WORK_MODE_AUTO, false);
            h.type_ru_keys(v);
            if (h.plat.text != v) {
                all_ok = false;
                failed_info += sw::u16_to_utf8(v) + "=>" + sw::u16_to_utf8(h.plat.text) + "; ";
            }
        }
        check(all_ok, "Глаголы на -ую (дую/кую/рую/сую/мую/ную/пую/чую/шую/бую) переключаются", failed_info);
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("Let it be. Who is he. ");
        check(h.plat.text == u"Let it be. Who is he. ", "Английские фразы с be. / he. в конце не портятся", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_ru_keys(u"Жизнь ");
        check(h.plat.text == u"Жизнь ", "Заглавная Ж в начале слова (:bpym -> Жизнь)", show(h.plat.text));
    }
    {
        // Apple-раскладка: пути Windows C:\Users и src\main.cpp, pkg\app
        Harness h(sw::WORK_MODE_AUTO, false);
        std::vector<sw::LayoutEntry> apple = sw::KeyTable::pc_layout_entries();
        for (auto& e : apple) {
            if (e.code == 41) { e.ru_low = u']'; e.ru_up = u'['; }
            if (e.code == 43) { e.ru_low = 0x0451; e.ru_up = 0x0401; }
        }
        sw::KeyTable t;
        t.build_dynamic(apple);
        h.eng.set_key_table(t);

        h.type_keys("C:\\Users\\dev src\\main.cpp pkg\\app ");
        check(h.plat.text == u"C:\\Users\\dev src\\main.cpp pkg\\app ",
              "Apple-раскладка: пути C:\\Users\\dev, src\\main.cpp, pkg\\app не ломаются", show(h.plat.text));
    }
    {
        // Слова с цифрами в exceptions.txt (cs2, 3d, 2r, 4j, 2e, 1b, 2z) не портят русские предлоги в/к/о/у/и/я
        Harness h(sw::WORK_MODE_AUTO, false);
        h.eng.load_exceptions_text(u"cs2\n3d\n2r\n4j\n2e\n1b\n2z\n");
        h.type_keys("d r j e b z ");
        check(h.plat.text == u"в к о у и я ",
              "Цифры в exceptions.txt (3d/2r/4j/2e/1b/2z) не ломают русские предлоги в/к/о/у/и/я", show(h.plat.text));
    }
    {
        // Третья раскладка (не RU и не EN) не трактуется как EN и не вызывает ложных переключений
        Harness h(sw::WORK_MODE_AUTO, false);
        h.plat.use_layout_override = true;
        h.plat.layout_override = sw::ActiveLayout::Other;
        h.type_keys("ghbdtn z ");
        check(h.plat.text == u"ghbdtn z " && h.plat.layout_override == sw::ActiveLayout::Other,
              "Третья раскладка (ActiveLayout::Other) не автопереключается", show(h.plat.text));
    }
}

void test_double_shift() {
    std::printf("\n== 2xShift ==\n");
    {
        Harness h(sw::WORK_MODE_GAME, false);
        h.type_keys("ghbdtn rfr ltkf");
        h.double_shift();
        check(h.plat.text == u"привет как дела", "Игровой режим: вся фраза переводится", show(h.plat.text));
        h.double_shift();
        check(h.plat.text == u"ghbdtn rfr ltkf", "Повторный 2xShift возвращает фразу обратно", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("hello");
        h.double_shift();
        check(h.plat.text == u"руддщ", "Авто: текущее слово переводится вручную", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("hello ");
        h.double_shift();
        check(h.plat.text == u"руддщ ", "Авто: после пробела переводится последнее слово", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("hello !");
        h.double_shift();
        check(h.plat.text == u"руддщ !", "Авто: после «hello !» 2xShift не портит «!» и первую букву", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_GAME, false);
        h.type_keys("abc");
        sw::KeyEvent f8 = h.base(sw::KeyKind::F8, true);
        h.eng.handle_key(f8);  // назначена отложенная замена (flush ещё не вызван)
        h.plat.text = u"NEW";
        h.eng.on_focus_changed();  // смена поля до выполнения замены
        h.pump();
        check(h.plat.text == u"NEW", "Смена фокуса отменяет отложенную замену (второе поле не портится)", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.plat.clock += 500;
        h.shift_event(true);
        h.key(35, true);  // Shift+H
        h.shift_event(false);
        h.plat.clock += 80;
        h.shift_event(true);
        h.plat.clock += 50;
        h.shift_event(false);
        h.type_keys("ello");
        check(h.plat.text == u"Hello", "Shift как модификатор не вызывает 2xShift", show(h.plat.text));
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.plat.clock += 500;
        h.shift_event(true, 1);  h.plat.clock += 50;
        h.shift_event(false, 1); h.plat.clock += 80;
        h.shift_event(true, 2);  h.plat.clock += 50;
        h.shift_event(false, 2);
        check(!h.plat.selection_requested, "Левый + правый Shift не считаются двойным нажатием");
    }
    {
        Harness h(sw::WORK_MODE_AUTO, false);
        h.type_keys("hel");
        h.eng.on_mouse_click();
        h.double_shift();
        check(h.plat.text == u"hel" && h.plat.selection_requested, "После клика мышью 2xShift переводит выделение");
    }
    {
        Harness h(sw::WORK_MODE_SMART, false);
        sw::AppInfo game;
        game.bundle_id = "com.roblox.RobloxPlayer";
        h.eng.evaluate_app(game, false);
        h.double_shift();
        check(!h.plat.selection_requested, "В игре 2xShift с пустым буфером не шлёт Cmd+C");
    }
}

void test_hotkeys_and_modes() {
    std::printf("\n== Горячие клавиши и режимы ==\n");
    Harness h(sw::WORK_MODE_AUTO, false);
    sw::KeyEvent f8 = h.base(sw::KeyKind::F8, true);
    f8.shift = true;
    check(h.eng.handle_key(f8) && !h.eng.auto_enabled() && h.eng.work_mode() == sw::WORK_MODE_GAME, "Shift+F8 -> Игровой режим");
    check(h.eng.handle_key(f8) && h.eng.auto_enabled() && h.eng.work_mode() == sw::WORK_MODE_AUTO, "Shift+F8 -> снова Авто");

    sw::KeyEvent mute = h.base(sw::KeyKind::F8, true);
    mute.option = true;
    h.eng.handle_key(mute);
    check(h.eng.sound_mode() == sw::SOUND_MODE_OFF, "Option+F8 выключает звук");
    h.eng.handle_key(mute);
    check(h.eng.sound_mode() == sw::SOUND_MODE_BUILTIN, "Option+F8 возвращает звук");

    sw::KeyEvent quit = h.base(sw::KeyKind::F8, true);
    quit.control = true;
    quit.shift = true;
    h.eng.handle_key(quit);
    check(h.plat.quit_requested, "Ctrl+Shift+F8 -> выход");

    Harness s(sw::WORK_MODE_SMART, false);
    s.eng.load_games_text(sw::utf8_to_u16(sw::default_games_text_macos()));
    sw::AppInfo vscode{"com.microsoft.VSCode", "/Applications/Visual Studio Code.app/Contents/MacOS/Electron", "Code", "public.app-category.developer-tools"};
    sw::AppInfo intellij{"com.jetbrains.intellij", "/Applications/IntelliJ IDEA.app/Contents/MacOS/idea", "IntelliJ IDEA", ""};
    sw::AppInfo pycharm{"com.jetbrains.pycharm.ce", "/Applications/PyCharm CE.app/Contents/MacOS/pycharm", "PyCharm CE", ""};
    sw::AppInfo cursor{"com.todesktop.230313mzl4w4u92", "/Applications/Cursor.app/Contents/MacOS/Cursor", "Cursor", ""};
    sw::AppInfo vs{"com.microsoft.visual-studio", "/Applications/Visual Studio.app/Contents/MacOS/VisualStudio", "Visual Studio", ""};
    sw::AppInfo sublime{"com.sublimetext.4", "/Applications/Sublime Text.app/Contents/MacOS/sublime_text", "Sublime Text", ""};
    sw::AppInfo neovide{"com.neovide.neovide", "/Applications/Neovide.app/Contents/MacOS/neovide", "Neovide", ""};
    sw::AppInfo webstorm{"com.jetbrains.webstorm", "/Applications/WebStorm.app/Contents/MacOS/webstorm", "WebStorm", ""};
    sw::AppInfo zed{"dev.zed.Zed", "/Applications/Zed.app/Contents/MacOS/zed", "Zed", ""};
    sw::AppInfo notepadpp{"", "/Users/me/CrossOver/notepad++.exe", "Notepad++", ""};
    sw::AppInfo safari{"com.apple.Safari", "/Applications/Safari.app/Contents/MacOS/Safari", "Safari", "public.app-category.productivity"};
    sw::AppInfo xcode{"com.apple.dt.Xcode", "/Applications/Xcode.app/Contents/MacOS/Xcode", "Xcode", "public.app-category.developer-tools"};
    sw::AppInfo steam_game{"com.example.game", "/Users/me/Library/Application Support/Steam/steamapps/common/Game/Game.app/Contents/MacOS/Game", "Game", ""};
    sw::AppInfo store_game{"com.example.puzzle", "/Applications/Puzzle.app/Contents/MacOS/Puzzle", "Puzzle", "public.app-category.puzzle-games"};
    sw::AppInfo cs2_app{"", "/Users/me/Games/CS2/cs2.exe", "Counter-Strike 2", ""};
    sw::AppInfo ac_game{"", "/Users/me/Games/AssassinsCreed/ACBlackFlag.exe", "ACBlackFlag", ""};
    sw::AppInfo switcher_self{"com.fanon47.switcher", "/Applications/Switcher.app/Contents/MacOS/Switcher", "Switcher", ""};
    sw::AppInfo mac_dock{"com.apple.dock", "/System/Library/CoreServices/Dock.app/Contents/MacOS/Dock", "Dock", ""};

    check(s.eng.is_game_app(vscode), "VS Code из games.txt -> Игровой режим");
    check(s.eng.is_game_app(intellij), "IntelliJ IDEA из games.txt -> Игровой режим");
    check(s.eng.is_game_app(pycharm), "PyCharm CE из games.txt -> Игровой режим");
    check(s.eng.is_game_app(cursor), "Cursor из games.txt -> Игровой режим");
    check(s.eng.is_game_app(vs), "Visual Studio из games.txt -> Игровой режим");
    check(s.eng.is_game_app(sublime), "Sublime Text из games.txt -> Игровой режим");
    check(s.eng.is_game_app(neovide), "Neovim (Neovide) из games.txt -> Игровой режим");
    check(s.eng.is_game_app(webstorm), "WebStorm из games.txt -> Игровой режим");
    check(s.eng.is_game_app(zed), "Zed из games.txt -> Игровой режим");
    check(s.eng.is_game_app(notepadpp), "Notepad++ из games.txt -> Игровой режим");
    check(!s.eng.is_game_app(safari), "Safari -> Авто");
    check(!s.eng.is_game_app(xcode), "Xcode не путается с «code» -> Авто");
    check(s.eng.is_game_app(steam_game), "Игра из папки Steam -> Игровой режим");
    check(s.eng.is_game_app(store_game), "Категория *-games -> Игровой режим");
    check(s.eng.is_game_app(cs2_app), "CS2 (cs2.exe) -> Игровой режим");
    check(s.eng.is_game_app(ac_game), "Игра из папки /Games/ (ACBlackFlag.exe) -> Игровой режим");

    s.eng.evaluate_app(vscode, false);
    check(!s.eng.auto_enabled(), "Умный режим: переход в VS Code включает G");
    s.eng.evaluate_app(switcher_self, false);
    check(!s.eng.auto_enabled(), "Умный режим: открытие меню Switcher не сбрасывает G на S");
    s.eng.evaluate_app(mac_dock, false);
    check(!s.eng.auto_enabled(), "Умный режим: системный Dock не сбрасывает G на S");
    s.eng.evaluate_app(safari, false);
    check(s.eng.auto_enabled(), "Умный режим: переход в Safari возвращает S");
    s.eng.evaluate_app(pycharm, false);
    check(!s.eng.auto_enabled(), "Умный режим: переход в PyCharm включает G");
    s.eng.evaluate_app(cs2_app, false);
    check(!s.eng.auto_enabled(), "Умный режим: переход в CS2 оставляет G");
    s.eng.evaluate_app(safari, false);
    check(s.eng.auto_enabled(), "Умный режим: выход из CS2 в Safari возвращает S");
}

void test_selection_and_files() {
    std::printf("\n== Перевод выделения, файлы, звуки ==\n");
    Harness h;
    bool to_ru = false;
    check(h.eng.convert_text(u"Ghbdtn", false, to_ru) == u"Привет" && to_ru, "Выделение Ghbdtn -> Привет");
    check(h.eng.convert_text(u"руддщ", true, to_ru) == u"hello" && !to_ru, "Выделение руддщ -> hello");

    std::string cp1251 = "\xEF\xE8\xF0\xEE\xE3";  // «пирог» в CP1251
    check(sw::decode_text_bytes(cp1251) == u"пирог", "Чтение exceptions.txt в CP1251");
    check(sw::decode_text_bytes("\xEF\xBB\xBF\xD0\xBF\xD1\x80\xD0\xB8") == u"при", "Чтение UTF-8 с BOM");
    // UTF-16 LE BOM («при»: 0x043F, 0x0440, 0x0438) и UTF-16 BE BOM
    std::string utf16le("\xFF\xFE\x3F\x04\x40\x04\x38\x04", 8);
    std::string utf16be("\xFE\xFF\x04\x3F\x04\x40\x04\x38", 8);
    check(sw::decode_text_bytes(utf16le) == u"при", "Чтение UTF-16 LE BOM (формат Блокнота)");
    check(sw::decode_text_bytes(utf16be) == u"при", "Чтение UTF-16 BE BOM");
    // Overlong UTF-8 (0xC0 0xAF) и суррогаты UTF-8 (0xED 0xA0 0x80) отклоняются валидатором UTF-8 (идут в CP1251)
    std::string overlong("\xC0\xAF", 2);
    check(sw::decode_text_bytes(overlong) != u"/", "Overlong UTF-8 отклоняется decode_text_bytes");
    std::string surrogate("\xED\xA0\x80", 3);
    check(sw::decode_text_bytes(surrogate).size() == 3, "UTF-8 суррогат отклоняется decode_text_bytes");

    sw::IniFile ini;
    ini.set_int("WorkMode", 2);
    ini.set_int("SoundMode", 4);
    const std::string path = "build_test_settings.ini";
    check(ini.save(path), "Сохранение settings.ini");
    sw::IniFile back;
    check(back.load(path) && back.get_int("WorkMode", 0) == 2 && back.get_int("SoundMode", 0) == 4, "Чтение settings.ini");
    std::remove(path.c_str());

    std::vector<uint8_t> wav = sw::builtin_sound_wav(sw::SOUND_ON);
    check(wav.size() > 1000 && std::string(wav.begin(), wav.begin() + 4) == "RIFF", "Синтез WAV (RIFF, стерео 44.1 кГц)");

    // Защита от гонки раскладки после on_selection_converted:
    // если ОС ещё не успела переключить раскладку на RU, следующий символ допечатывается в RU
    {
        struct LaggingPlatform : FakePlatform {
            void switch_layout(bool) override { /* эмулируем задержку ОС */ }
        };
        LaggingPlatform lp;
        sw::Engine eng(&lp);
        sw::KeyTable t;
        t.load_pc_default();
        eng.set_key_table(t);
        eng.set_work_mode(sw::WORK_MODE_AUTO, false);

        eng.on_selection_converted(true);
        sw::KeyEvent ev;
        ev.kind = sw::KeyKind::Character;
        ev.down = true;
        ev.code = 33;  // 'f' -> 'а'
        ev.time_ms = lp.clock + 20;
        bool swallowed = eng.handle_key(ev);
        check(swallowed && lp.text == u"а", "После on_selection_converted защита от лага раскладки активна", show(lp.text));
    }

    // Проверка ресурсов: resources/exceptions.txt (работает при запуске и из macos_ver/, и из корня репо)
    {
        std::string exc_raw;
        bool loaded = sw::read_file("resources/exceptions.txt", exc_raw) ||
                      sw::read_file("macos_ver/resources/exceptions.txt", exc_raw);
        check(loaded && !exc_raw.empty(), "Файл resources/exceptions.txt найден и прочитан");
        if (loaded) {
            Harness hr(sw::WORK_MODE_AUTO, false);
            hr.eng.load_exceptions_text(sw::decode_text_bytes(exc_raw));
            hr.type_keys("https://github.com ");
            check(hr.plat.text == u"https://github.com ", "resources/exceptions.txt защищает https://github.com", show(hr.plat.text));
        }
    }
}

}  // namespace

int main() {
    std::printf("Switcher core tests (%s)\n", sw::kCoreVersion);
    test_key_table();
    test_auto_switch();
    test_double_shift();
    test_hotkeys_and_modes();
    test_selection_and_files();
    std::printf("\nRESULT: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
