// Switcher 0.9 (macOS) — нативный платформенный слой (Objective-C++17, ARC).
// Реализует перехват клавиатуры/мыши через CGEventTap, смену раскладки через Carbon TIS,
// динамическое считывание раскладок («Русская — ПК» и «Русская»), компактное меню в строке меню,
// авто-игровой режим через NSWorkspace, звук через AVAudioPlayer и автозапуск через LaunchAgent.

#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>
#include <mach-o/dyld.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "../core/switcher_core.h"

namespace {

constexpr int64_t kInjectedTag = 0x53573038LL;  // 'SW08' — метка собственных синтезированных событий
constexpr const char* kBundleId = "com.fanon47.switcher";

#ifndef NX_DEVICELSHIFTKEYMASK
#define NX_DEVICELSHIFTKEYMASK 0x00000002
#endif
#ifndef NX_DEVICERSHIFTKEYMASK
#define NX_DEVICERSHIFTKEYMASK 0x00000004
#endif

uint64_t steady_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string ns_to_utf8(NSString* s) {
    if (!s) return std::string();
    const char* c = [s UTF8String];
    return c ? std::string(c) : std::string();
}

NSString* utf8_to_ns(const std::string& s) {
    NSString* res = [NSString stringWithUTF8String:s.c_str()];
    return res ? res : @"";
}

NSString* u16_to_ns(const std::u16string& s) {
    if (s.empty()) return @"";
    return [NSString stringWithCharacters:reinterpret_cast<const unichar*>(s.data()) length:s.size()];
}

std::u16string ns_to_u16(NSString* s) {
    if (!s || s.length == 0) return std::u16string();
    std::u16string out(s.length, 0);
    [s getCharacters:reinterpret_cast<unichar*>(&out[0]) range:NSMakeRange(0, s.length)];
    return out;
}

std::string current_executable_path() {
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    if (sz == 0) return std::string();
    std::vector<char> buf(sz + 1, 0);
    if (_NSGetExecutablePath(buf.data(), &sz) != 0) return std::string();
    NSString* raw = [NSString stringWithUTF8String:buf.data()];
    return ns_to_utf8([raw stringByStandardizingPath]);
}

// ============================================================================
// LaunchAgent автозапуск (~/Library/LaunchAgents/com.fanon47.switcher.plist)
// ============================================================================
NSString* launch_agent_plist_path() {
    NSString* dir = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/LaunchAgents"];
    return [dir stringByAppendingPathComponent:@"com.fanon47.switcher.plist"];
}

bool is_launch_agent_enabled() {
    NSString* path = launch_agent_plist_path();
    if (![[NSFileManager defaultManager] fileExistsAtPath:path]) return false;
    NSDictionary* dict = [NSDictionary dictionaryWithContentsOfFile:path];
    if (!dict) return false;
    NSNumber* runAtLoad = dict[@"RunAtLoad"];
    return runAtLoad ? [runAtLoad boolValue] : true;
}

bool set_launch_agent_enabled(bool enable, const std::string& exe_path) {
    NSFileManager* fm = [NSFileManager defaultManager];
    NSString* plistPath = launch_agent_plist_path();
    if (!enable) {
        if ([fm fileExistsAtPath:plistPath]) {
            NSError* err = nil;
            return [fm removeItemAtPath:plistPath error:&err];
        }
        return true;
    }
    if (exe_path.empty()) return false;
    NSString* dir = [plistPath stringByDeletingLastPathComponent];
    NSError* dirErr = nil;
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:&dirErr];

    NSDictionary* plist = @{
        @"Label" : @"com.fanon47.switcher",
        @"ProgramArguments" : @[ utf8_to_ns(exe_path) ],
        @"RunAtLoad" : @YES,
        @"KeepAlive" : @NO,
        @"ProcessType" : @"Interactive"
    };
    return [plist writeToFile:plistPath atomically:YES];
}

bool is_temporary_launch_path(const std::string& exe_path) {
    if (exe_path.empty()) return true;
    NSString* p = [utf8_to_ns(exe_path) stringByStandardizingPath];
    if ([p hasPrefix:@"/Volumes/"]) return true;
    if ([p hasPrefix:@"/private/var/folders/"] || [p hasPrefix:@"/var/folders/"]) return true;
    if ([p containsString:@"/AppTranslocation/"]) return true;
    NSString* downloads = [[NSHomeDirectory() stringByAppendingPathComponent:@"Downloads"] stringByStandardizingPath];
    if ([p hasPrefix:[downloads stringByAppendingString:@"/"]]) return true;
    return false;
}

std::string input_source_id(TISInputSourceRef src) {
    if (!src) return std::string();
    CFStringRef srcIdRef = static_cast<CFStringRef>(TISGetInputSourceProperty(src, kTISPropertyInputSourceID));
    if (srcIdRef && CFGetTypeID(srcIdRef) == CFStringGetTypeID()) {
        return ns_to_utf8((__bridge NSString*)srcIdRef);
    }
    return std::string();
}

// ============================================================================
// Работа с раскладками macOS (Carbon TIS + UCKeyTranslate)
// ============================================================================
bool input_source_has_lang(TISInputSourceRef src, NSString* langCode) {
    if (!src) return false;
    CFArrayRef langs = static_cast<CFArrayRef>(TISGetInputSourceProperty(src, kTISPropertyInputSourceLanguages));
    if (langs && CFGetTypeID(langs) == CFArrayGetTypeID()) {
        CFIndex count = CFArrayGetCount(langs);
        for (CFIndex i = 0; i < count; ++i) {
            CFStringRef item = static_cast<CFStringRef>(CFArrayGetValueAtIndex(langs, i));
            if (item && CFGetTypeID(item) == CFStringGetTypeID()) {
                NSString* s = (__bridge NSString*)item;
                if ([s isEqualToString:langCode] || [s hasPrefix:[langCode stringByAppendingString:@"-"]]) {
                    return true;
                }
            }
        }
    }
    CFStringRef srcId = static_cast<CFStringRef>(TISGetInputSourceProperty(src, kTISPropertyInputSourceID));
    if (srcId && CFGetTypeID(srcId) == CFStringGetTypeID()) {
        NSString* s = [(__bridge NSString*)srcId lowercaseString];
        if ([langCode isEqualToString:@"ru"]) return [s containsString:@"russian"];
        if ([langCode isEqualToString:@"en"]) {
            return [s containsString:@".abc"] || [s containsString:@".us"] || [s containsString:@"british"] ||
                   [s containsString:@"australian"] || [s containsString:@"canadian"];
        }
    }
    return false;
}

TISInputSourceRef copy_preferred_input_source(bool want_ru, bool allow_non_installed = false,
                                              const std::string& preferred_id = std::string()) {
    NSDictionary* filter = @{
        (__bridge NSString*)kTISPropertyInputSourceCategory : (__bridge NSString*)kTISCategoryKeyboardInputSource,
        (__bridge NSString*)kTISPropertyInputSourceIsSelectCapable : @YES
    };
    CFArrayRef list = TISCreateInputSourceList((__bridge CFDictionaryRef)filter, allow_non_installed ? true : false);
    if (!list) return nullptr;

    TISInputSourceRef best = nullptr;
    bool bestHasLayout = false;
    bool bestIsStandard = false;
    CFIndex count = CFArrayGetCount(list);
    NSString* targetLang = want_ru ? @"ru" : @"en";

    for (CFIndex i = 0; i < count; ++i) {
        TISInputSourceRef cand = static_cast<TISInputSourceRef>(const_cast<void*>(CFArrayGetValueAtIndex(list, i)));
        if (!cand || !input_source_has_lang(cand, targetLang)) continue;

        const std::string curIdStr = input_source_id(cand);
        if (!preferred_id.empty() && curIdStr == preferred_id) {
            if (best) CFRelease(best);
            best = static_cast<TISInputSourceRef>(const_cast<void*>(CFRetain(cand)));
            break;
        }

        NSString* srcId = utf8_to_ns(curIdStr);
        // Предпочитаем стандартные раскладки с таблицей UCKeyLayout
        CFDataRef layoutData = static_cast<CFDataRef>(TISGetInputSourceProperty(cand, kTISPropertyUnicodeKeyLayoutData));
        if (!best || (!bestHasLayout && layoutData != nullptr)) {
            if (best) CFRelease(best);
            best = static_cast<TISInputSourceRef>(const_cast<void*>(CFRetain(cand)));
            bestHasLayout = (layoutData != nullptr);
        }
        if (layoutData != nullptr && !bestIsStandard) {
            if ((!want_ru && ([srcId hasSuffix:@".ABC"] || [srcId hasSuffix:@".US"])) ||
                (want_ru && ([srcId hasSuffix:@".RussianWin"] || [srcId hasSuffix:@".Russian"]))) {
                if (best) CFRelease(best);
                best = static_cast<TISInputSourceRef>(const_cast<void*>(CFRetain(cand)));
                bestHasLayout = true;
                bestIsStandard = true;
                if (preferred_id.empty()) break;
            }
        }
    }
    CFRelease(list);
    return best;
}

char16_t translate_vk(const UCKeyboardLayout* layout, uint16_t vk, bool shift) {
    if (!layout) return 0;
    UInt32 deadKeyState = 0;
    UniChar chars[4] = {0};
    UniCharCount actualLen = 0;
    UInt32 modState = shift ? ((shiftKey >> 8) & 0xFF) : 0;
    OSStatus st = UCKeyTranslate(layout, vk, kUCKeyActionDisplay, modState, LMGetKbdType(),
                                 kUCKeyTranslateNoDeadKeysBit, &deadKeyState, 4, &actualLen, chars);
    if (st != noErr || actualLen == 0) return 0;
    return static_cast<char16_t>(chars[0]);
}

// Резервная таблица kVK_ANSI_* («Русская — ПК»), если у источника ввода нет UCKeyboardLayout
std::vector<sw::LayoutEntry> fallback_macos_pc_entries() {
    return {
        {kVK_ANSI_Grave,        u'`',  u'~',  0x0451, 0x0401},
        {kVK_ANSI_1,            u'1',  u'!',  u'1',   u'!'},
        {kVK_ANSI_2,            u'2',  u'@',  u'2',   u'"'},
        {kVK_ANSI_3,            u'3',  u'#',  u'3',   0x2116},
        {kVK_ANSI_4,            u'4',  u'$',  u'4',   u';'},
        {kVK_ANSI_5,            u'5',  u'%',  u'5',   u'%'},
        {kVK_ANSI_6,            u'6',  u'^',  u'6',   u':'},
        {kVK_ANSI_7,            u'7',  u'&',  u'7',   u'?'},
        {kVK_ANSI_8,            u'8',  u'*',  u'8',   u'*'},
        {kVK_ANSI_9,            u'9',  u'(',  u'9',   u'('},
        {kVK_ANSI_0,            u'0',  u')',  u'0',   u')'},
        {kVK_ANSI_Minus,        u'-',  u'_',  u'-',   u'_'},
        {kVK_ANSI_Equal,        u'=',  u'+',  u'=',   u'+'},
        {kVK_ANSI_Backslash,    u'\\', u'|',  u'\\',  u'/'},
        {kVK_ANSI_Q,            u'q',  u'Q',  0x0439, 0x0419},
        {kVK_ANSI_W,            u'w',  u'W',  0x0446, 0x0426},
        {kVK_ANSI_E,            u'e',  u'E',  0x0443, 0x0423},
        {kVK_ANSI_R,            u'r',  u'R',  0x043A, 0x041A},
        {kVK_ANSI_T,            u't',  u'T',  0x0435, 0x0415},
        {kVK_ANSI_Y,            u'y',  u'Y',  0x043D, 0x041D},
        {kVK_ANSI_U,            u'u',  u'U',  0x0433, 0x0413},
        {kVK_ANSI_I,            u'i',  u'I',  0x0448, 0x0428},
        {kVK_ANSI_O,            u'o',  u'O',  0x0449, 0x0429},
        {kVK_ANSI_P,            u'p',  u'P',  0x0437, 0x0417},
        {kVK_ANSI_LeftBracket,  u'[',  u'{',  0x0445, 0x0425},
        {kVK_ANSI_RightBracket, u']',  u'}',  0x044A, 0x042A},
        {kVK_ANSI_A,            u'a',  u'A',  0x0444, 0x0424},
        {kVK_ANSI_S,            u's',  u'S',  0x044B, 0x042B},
        {kVK_ANSI_D,            u'd',  u'D',  0x0432, 0x0412},
        {kVK_ANSI_F,            u'f',  u'F',  0x0430, 0x0410},
        {kVK_ANSI_G,            u'g',  u'G',  0x043F, 0x041F},
        {kVK_ANSI_H,            u'h',  u'H',  0x0440, 0x0420},
        {kVK_ANSI_J,            u'j',  u'J',  0x043E, 0x041E},
        {kVK_ANSI_K,            u'k',  u'K',  0x043B, 0x041B},
        {kVK_ANSI_L,            u'l',  u'L',  0x0434, 0x0414},
        {kVK_ANSI_Semicolon,    u';',  u':',  0x0436, 0x0416},
        {kVK_ANSI_Quote,        u'\'', u'"',  0x044D, 0x042D},
        {kVK_ANSI_Z,            u'z',  u'Z',  0x044F, 0x042F},
        {kVK_ANSI_X,            u'x',  u'X',  0x0447, 0x0427},
        {kVK_ANSI_C,            u'c',  u'C',  0x0441, 0x0421},
        {kVK_ANSI_V,            u'v',  u'V',  0x043C, 0x041C},
        {kVK_ANSI_B,            u'b',  u'B',  0x0438, 0x0418},
        {kVK_ANSI_N,            u'n',  u'N',  0x0442, 0x0422},
        {kVK_ANSI_M,            u'm',  u'M',  0x044C, 0x042C},
        {kVK_ANSI_Comma,        u',',  u'<',  0x0431, 0x0411},
        {kVK_ANSI_Period,       u'.',  u'>',  0x044E, 0x042E},
        {kVK_ANSI_Slash,        u'/',  u'?',  u'.',   u','}
    };
}

sw::KeyTable build_system_key_table(const std::string& preferred_en_id = std::string(),
                                    const std::string& preferred_ru_id = std::string()) {
    sw::KeyTable table;
    table.build_dynamic(fallback_macos_pc_entries());

    TISInputSourceRef enSrc = copy_preferred_input_source(false, false, preferred_en_id);
    if (!enSrc) enSrc = copy_preferred_input_source(false, true, preferred_en_id);
    TISInputSourceRef ruSrc = copy_preferred_input_source(true, false, preferred_ru_id);
    if (!ruSrc) ruSrc = copy_preferred_input_source(true, true, preferred_ru_id);

    if (enSrc && ruSrc) {
        CFDataRef enData = static_cast<CFDataRef>(TISGetInputSourceProperty(enSrc, kTISPropertyUnicodeKeyLayoutData));
        CFDataRef ruData = static_cast<CFDataRef>(TISGetInputSourceProperty(ruSrc, kTISPropertyUnicodeKeyLayoutData));
        if (enData && ruData) {
            const auto* enLayout = reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(enData));
            const auto* ruLayout = reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(ruData));

            static const uint16_t kPrintableVKs[] = {
                kVK_ANSI_A, kVK_ANSI_S, kVK_ANSI_D, kVK_ANSI_F, kVK_ANSI_H, kVK_ANSI_G,
                kVK_ANSI_Z, kVK_ANSI_X, kVK_ANSI_C, kVK_ANSI_V, kVK_ISO_Section, kVK_ANSI_B,
                kVK_ANSI_Q, kVK_ANSI_W, kVK_ANSI_E, kVK_ANSI_R, kVK_ANSI_Y, kVK_ANSI_T,
                kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_6, kVK_ANSI_5,
                kVK_ANSI_Equal, kVK_ANSI_9, kVK_ANSI_7, kVK_ANSI_Minus, kVK_ANSI_8, kVK_ANSI_0,
                kVK_ANSI_RightBracket, kVK_ANSI_O, kVK_ANSI_U, kVK_ANSI_LeftBracket, kVK_ANSI_I, kVK_ANSI_P,
                kVK_ANSI_L, kVK_ANSI_J, kVK_ANSI_Quote, kVK_ANSI_K, kVK_ANSI_Semicolon, kVK_ANSI_Backslash,
                kVK_ANSI_Comma, kVK_ANSI_Slash, kVK_ANSI_N, kVK_ANSI_M, kVK_ANSI_Period, kVK_ANSI_Grave
            };

            std::vector<sw::LayoutEntry> dyn;
            dyn.reserve(sizeof(kPrintableVKs) / sizeof(kPrintableVKs[0]));
            for (uint16_t vk : kPrintableVKs) {
                char16_t el = translate_vk(enLayout, vk, false);
                char16_t eu = translate_vk(enLayout, vk, true);
                char16_t rl = translate_vk(ruLayout, vk, false);
                char16_t ru = translate_vk(ruLayout, vk, true);
                if (el >= 0x20 && rl >= 0x20) {
                    dyn.push_back({vk, el, eu, rl, ru});
                }
            }
            sw::KeyTable candidate;
            if (candidate.build_dynamic(dyn)) {
                table = std::move(candidate);
            }
        }
    }
    if (enSrc) CFRelease(enSrc);
    if (ruSrc) CFRelease(ruSrc);
    return table;
}

// ============================================================================
// Отрисовка Retina-иконки в строке меню (зелёная S / оранжевая G, как в 0.8)
// ============================================================================
NSImage* create_menubar_badge(NSColor* bgColor, NSString* letter) {
    NSSize sz = NSMakeSize(18.0, 18.0);
    NSImage* img = [NSImage imageWithSize:sz flipped:NO drawingHandler:^BOOL(NSRect dstRect) {
        NSRect box = NSInsetRect(dstRect, 1.0, 1.0);
        NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:4.0 yRadius:4.0];
        [bgColor setFill];
        [path fill];

        NSDictionary* attrs = @{
            NSFontAttributeName : [NSFont boldSystemFontOfSize:12.0],
            NSForegroundColorAttributeName : [NSColor whiteColor]
        };
        NSSize textSz = [letter sizeWithAttributes:attrs];
        NSPoint pt = NSMakePoint(NSMidX(dstRect) - textSz.width * 0.5,
                                 NSMidY(dstRect) - textSz.height * 0.5);
        [letter drawAtPoint:pt withAttributes:attrs];
        return YES;
    }];
    [img setTemplate:NO];
    return img;
}

// ============================================================================
// Классификация клавиш macOS
// ============================================================================
sw::KeyKind classify_macos_vk(uint16_t vk) {
    switch (vk) {
        case kVK_Space: return sw::KeyKind::Space;
        case kVK_Delete: return sw::KeyKind::Backspace;
        case kVK_Shift:
        case kVK_RightShift: return sw::KeyKind::Shift;
        case kVK_Control:
        case kVK_RightControl: return sw::KeyKind::Control;
        case kVK_Option:
        case kVK_RightOption: return sw::KeyKind::Option;
        case kVK_Command:
        case kVK_RightCommand: return sw::KeyKind::Command;
        case kVK_CapsLock: return sw::KeyKind::CapsLock;
        case kVK_F8: return sw::KeyKind::F8;
        case kVK_Return:
        case kVK_ANSI_KeypadEnter: return sw::KeyKind::Enter;
        case kVK_Tab: return sw::KeyKind::Tab;
        case kVK_Escape: return sw::KeyKind::Escape;
        case kVK_LeftArrow:
        case kVK_RightArrow:
        case kVK_UpArrow:
        case kVK_DownArrow:
        case kVK_Home:
        case kVK_End:
        case kVK_PageUp:
        case kVK_PageDown:
        case kVK_ForwardDelete:
        case kVK_Help: return sw::KeyKind::Navigation;
        case kVK_F1: case kVK_F2: case kVK_F3: case kVK_F4:
        case kVK_F5: case kVK_F6: case kVK_F7: case kVK_F9:
        case kVK_F10: case kVK_F11: case kVK_F12: case kVK_F13:
        case kVK_F14: case kVK_F15: case kVK_F16: case kVK_F17:
        case kVK_F18: case kVK_F19: case kVK_F20: return sw::KeyKind::Function;
        case kVK_VolumeUp:
        case kVK_VolumeDown:
        case kVK_Mute:
        case kVK_Function: return sw::KeyKind::Ignored;
        default: break;
    }
    // Клавиши основного блока (0x00..0x32)
    if (vk <= kVK_ANSI_Grave) return sw::KeyKind::Character;
    // Цифровой блок Numpad сбрасывает слово как навигация/прочее
    if (vk >= 0x41 && vk <= 0x5C) return sw::KeyKind::Navigation;
    return sw::KeyKind::Ignored;
}

}  // namespace

// ============================================================================
// Платформенный мост и контроллер приложения
// ============================================================================
@interface SwitcherController : NSObject <NSApplicationDelegate>
- (void)setupAndRun;
@end

namespace {

class MacPlatform final : public sw::Platform {
public:
    __weak SwitcherController* controller = nil;
    std::string support_dir;
    std::string ini_path;
    std::string exc_path;
    std::string games_path;
    std::string cust_switch_wav;
    std::string cust_on_wav;
    std::string cust_off_wav;
    std::string exe_path;

    AVAudioPlayer* mem_switch_player = nil;
    AVAudioPlayer* mem_on_player = nil;
    AVAudioPlayer* mem_off_player = nil;

    AVAudioPlayer* cust_switch_player = nil;
    AVAudioPlayer* cust_on_player = nil;
    AVAudioPlayer* cust_off_player = nil;
    int64_t cust_switch_sig = -1;
    int64_t cust_on_sig = -1;
    int64_t cust_off_sig = -1;

    std::string preferred_en_source_id;
    std::string preferred_ru_source_id;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> sel_busy = std::make_shared<std::atomic<bool>>(false);
    sw::Engine* engine = nullptr;

    ~MacPlatform() override {
        alive->store(false);
    }

    bool record_current_input_source() {
        TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource();
        if (!cur) return false;
        const std::string curId = input_source_id(cur);
        bool changed = false;
        if (!curId.empty()) {
            if (input_source_has_lang(cur, @"ru")) {
                if (preferred_ru_source_id != curId) {
                    preferred_ru_source_id = curId;
                    changed = true;
                }
            } else if (input_source_has_lang(cur, @"en")) {
                if (preferred_en_source_id != curId) {
                    preferred_en_source_id = curId;
                    changed = true;
                }
            }
        }
        CFRelease(cur);
        return changed;
    }

    void init_audio() {
        auto make_player = [](sw::SoundEvent ev) -> AVAudioPlayer* {
            std::vector<uint8_t> wav = sw::builtin_sound_wav(ev);
            NSData* data = [NSData dataWithBytes:wav.data() length:wav.size()];
            NSError* err = nil;
            AVAudioPlayer* p = [[AVAudioPlayer alloc] initWithData:data error:&err];
            if (p) [p prepareToPlay];
            return p;
        };
        mem_switch_player = make_player(sw::SOUND_SWITCH);
        mem_on_player = make_player(sw::SOUND_ON);
        mem_off_player = make_player(sw::SOUND_OFF);

        // Записываем дефолтные switch/on/off.wav в ~/Library/Application Support/Switcher, если их нет
        auto ensure_wav = [](const std::string& path, sw::SoundEvent ev) {
            std::vector<uint8_t> wav = sw::builtin_sound_wav(ev);
            std::string raw(reinterpret_cast<const char*>(wav.data()), wav.size());
            sw::write_file_if_missing(path, raw, 45);
        };
        ensure_wav(cust_switch_wav, sw::SOUND_SWITCH);
        ensure_wav(cust_on_wav, sw::SOUND_ON);
        ensure_wav(cust_off_wav, sw::SOUND_OFF);
    }

    sw::ActiveLayout active_layout() override {
        TISInputSourceRef cur = TISCopyCurrentKeyboardInputSource();
        if (!cur) return sw::ActiveLayout::En;
        sw::ActiveLayout res = sw::ActiveLayout::Other;
        if (input_source_has_lang(cur, @"ru")) res = sw::ActiveLayout::Ru;
        else if (input_source_has_lang(cur, @"en")) res = sw::ActiveLayout::En;
        CFRelease(cur);
        return res;
    }

    bool is_ru_layout_active() override {
        return active_layout() == sw::ActiveLayout::Ru;
    }

    void switch_layout(bool to_ru) override {
        const std::string prefId = to_ru ? preferred_ru_source_id : preferred_en_source_id;
        auto apply = [to_ru, prefId]() {
            TISInputSourceRef target = copy_preferred_input_source(to_ru, false, prefId);
            if (target) {
                TISSelectInputSource(target);
                CFRelease(target);
            }
        };
        if ([NSThread isMainThread]) apply();
        else dispatch_async(dispatch_get_main_queue(), apply);
    }

    static void post_tagged_key(CGEventSourceRef src, CGKeyCode vk, bool down, CGEventFlags flags) {
        CGEventRef ev = CGEventCreateKeyboardEvent(src, vk, down);
        if (!ev) return;
        CGEventSetFlags(ev, flags);
        CGEventSetIntegerValueField(ev, kCGEventSourceUserData, kInjectedTag);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }

    void send_text(int backspaces, const std::u16string& text) override {
        CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStatePrivate);
        for (int i = 0; i < backspaces; ++i) {
            post_tagged_key(src, kVK_Delete, true, 0);
            post_tagged_key(src, kVK_Delete, false, 0);
        }

        // Отправляем Unicode-текст порциями по <= 16 UTF-16 символов (лимит CGEventKeyboardSetUnicodeString)
        size_t pos = 0;
        while (pos < text.size()) {
            if (text[pos] == u'\r') { ++pos; continue; }
            if (text[pos] == u'\n') {
                post_tagged_key(src, kVK_Return, true, 0);
                post_tagged_key(src, kVK_Return, false, 0);
                ++pos;
                continue;
            }
            size_t chunk = 0;
            while (pos + chunk < text.size() && chunk < 16 &&
                   text[pos + chunk] != u'\r' && text[pos + chunk] != u'\n') {
                ++chunk;
            }
            // Не разрываем суррогатную пару UTF-16 (эмодзи и т.п.) на границе порции
            if (chunk > 1 && pos + chunk < text.size() &&
                text[pos + chunk - 1] >= 0xD800 && text[pos + chunk - 1] <= 0xDBFF) {
                --chunk;
            }
            CGEventRef dn = CGEventCreateKeyboardEvent(src, 0, true);
            CGEventRef up = CGEventCreateKeyboardEvent(src, 0, false);
            if (dn && up) {
                CGEventSetFlags(dn, 0);
                CGEventSetFlags(up, 0);
                CGEventKeyboardSetUnicodeString(dn, chunk, reinterpret_cast<const UniChar*>(text.data() + pos));
                CGEventKeyboardSetUnicodeString(up, chunk, reinterpret_cast<const UniChar*>(text.data() + pos));
                CGEventSetIntegerValueField(dn, kCGEventSourceUserData, kInjectedTag);
                CGEventSetIntegerValueField(up, kCGEventSourceUserData, kInjectedTag);
                CGEventPost(kCGHIDEventTap, dn);
                CGEventPost(kCGHIDEventTap, up);
            }
            if (dn) CFRelease(dn);
            if (up) CFRelease(up);
            pos += chunk;
        }
        if (src) CFRelease(src);
    }

    void play_builtin(sw::SoundEvent ev) {
        AVAudioPlayer* p = (ev == sw::SOUND_SWITCH) ? mem_switch_player
                         : (ev == sw::SOUND_ON ? mem_on_player : mem_off_player);
        if (p) {
            p.currentTime = 0.0;
            [p play];
        }
    }

    bool play_custom_cached(sw::SoundEvent ev) {
        const std::string& path = (ev == sw::SOUND_SWITCH) ? cust_switch_wav
                                : (ev == sw::SOUND_ON ? cust_on_wav : cust_off_wav);
        AVAudioPlayer* __strong* slot = (ev == sw::SOUND_SWITCH) ? &cust_switch_player
                                      : (ev == sw::SOUND_ON ? &cust_on_player : &cust_off_player);
        int64_t* sigSlot = (ev == sw::SOUND_SWITCH) ? &cust_switch_sig
                         : (ev == sw::SOUND_ON ? &cust_on_sig : &cust_off_sig);

        int64_t curSig = -1;
        if (!sw::file_signature(path, curSig)) {
            *slot = nil;
            *sigSlot = -1;
            return false;
        }
        if (*slot == nil || *sigSlot != curSig) {
            NSURL* url = [NSURL fileURLWithPath:utf8_to_ns(path)];
            NSError* err = nil;
            AVAudioPlayer* player = [[AVAudioPlayer alloc] initWithContentsOfURL:url error:&err];
            if (!player) {
                *slot = nil;
                *sigSlot = -1;
                return false;
            }
            [player prepareToPlay];
            *slot = player;
            *sigSlot = curSig;
        }
        (*slot).currentTime = 0.0;
        [*slot play];
        return true;
    }

    void play_sound(sw::SoundEvent ev, int sound_mode) override {
        auto aliveFlag = alive;
        MacPlatform* selfPlat = this;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!aliveFlag->load()) return;
            if (sound_mode == sw::SOUND_MODE_BUILTIN || sound_mode == sw::SOUND_MODE_MODES_ONLY) {
                selfPlat->play_builtin(ev);
                return;
            }
            if (sound_mode == sw::SOUND_MODE_CUSTOM) {
                if (selfPlat->play_custom_cached(ev)) return;
            } else if (sound_mode == sw::SOUND_MODE_SYSTEM) {
                NSString* sysName = (ev == sw::SOUND_SWITCH) ? @"Tink"
                                  : (ev == sw::SOUND_ON ? @"Glass" : @"Pop");
                NSSound* snd = [NSSound soundNamed:sysName];
                if (snd) {
                    [snd stop];
                    [snd play];
                    return;
                }
            }
            selfPlat->play_builtin(ev);
        });
    }

    void schedule_flush() override {
        auto aliveFlag = alive;
        MacPlatform* selfPlat = this;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (aliveFlag->load() && selfPlat->engine) selfPlat->engine->flush_pending();
        });
    }

    static NSArray<NSDictionary<NSPasteboardType, NSData*>*>* snapshot_pasteboard(NSPasteboard* pb) {
        NSMutableArray<NSDictionary<NSPasteboardType, NSData*>*>* saved = [NSMutableArray array];
        for (NSPasteboardItem* item in pb.pasteboardItems) {
            NSMutableDictionary<NSPasteboardType, NSData*>* dict = [NSMutableDictionary dictionary];
            for (NSPasteboardType t in item.types) {
                NSData* data = [item dataForType:t];
                if (data) dict[t] = [data copy];
            }
            if (dict.count > 0) [saved addObject:dict];
        }
        return saved;
    }

    static void restore_pasteboard(NSPasteboard* pb,
                                   NSArray<NSDictionary<NSPasteboardType, NSData*>*>* saved,
                                   NSInteger expectedSeq) {
        if (!saved || pb.changeCount != expectedSeq) return;
        [pb clearContents];
        if (saved.count == 0) return;
        NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray arrayWithCapacity:saved.count];
        for (NSDictionary<NSPasteboardType, NSData*>* dict in saved) {
            NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
            for (NSPasteboardType t in dict) {
                [item setData:dict[t] forType:t];
            }
            [items addObject:item];
        }
        [pb writeObjects:items];
    }

    void convert_selection() override {
        bool expected = false;
        if (!sel_busy->compare_exchange_strong(expected, true)) return;

        auto aliveFlag = alive;
        auto busyFlag = sel_busy;
        MacPlatform* selfPlat = this;
        __weak SwitcherController* weakCtrl = controller;

        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            if (!aliveFlag->load()) {
                busyFlag->store(false);
                return;
            }
            __block NSArray<NSDictionary<NSPasteboardType, NSData*>*>* savedClip = nil;
            __block NSInteger seqBefore = 0;
            dispatch_sync(dispatch_get_main_queue(), ^{
                if (!aliveFlag->load() || !weakCtrl) return;
                NSPasteboard* pb = [NSPasteboard generalPasteboard];
                seqBefore = pb.changeCount;
                savedClip = snapshot_pasteboard(pb);
            });

            if (!aliveFlag->load()) {
                busyFlag->store(false);
                return;
            }

            // Отправляем Cmd+C для копирования выделенного фрагмента
            CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStatePrivate);
            post_tagged_key(src, kVK_ANSI_C, true, kCGEventFlagMaskCommand);
            post_tagged_key(src, kVK_ANSI_C, false, kCGEventFlagMaskCommand);

            __block bool changed = false;
            for (int i = 0; i < 25; ++i) {
                usleep(10 * 1000);
                if (!aliveFlag->load()) break;
                dispatch_sync(dispatch_get_main_queue(), ^{
                    if (!aliveFlag->load() || !weakCtrl) return;
                    if ([NSPasteboard generalPasteboard].changeCount != seqBefore) changed = true;
                });
                if (changed) break;
            }

            if (changed && aliveFlag->load()) {
                dispatch_sync(dispatch_get_main_queue(), ^{
                    if (!aliveFlag->load() || !weakCtrl || !selfPlat->engine) return;
                    NSPasteboard* pb = [NSPasteboard generalPasteboard];
                    NSInteger seqAfterCopy = pb.changeCount;
                    NSString* sel = [pb stringForType:NSPasteboardTypeString];
                    if (sel && sel.length > 0) {
                        bool to_ru = false;
                        std::u16string conv = selfPlat->engine->convert_text(
                            ns_to_u16(sel), selfPlat->is_ru_layout_active(), to_ru);
                        const bool has_newline = (conv.find(u'\n') != std::u16string::npos ||
                                                  conv.find(u'\r') != std::u16string::npos);
                        if (conv.size() <= 80 && !has_newline) {
                            restore_pasteboard(pb, savedClip, seqAfterCopy);
                            selfPlat->send_text(0, conv);
                        } else {
                            [pb clearContents];
                            BOOL wrote = [pb setString:u16_to_ns(conv) forType:NSPasteboardTypeString];
                            if (wrote) {
                                NSInteger seqAfterWrite = pb.changeCount;
                                post_tagged_key(src, kVK_ANSI_V, true, kCGEventFlagMaskCommand);
                                post_tagged_key(src, kVK_ANSI_V, false, kCGEventFlagMaskCommand);
                                NSArray<NSDictionary<NSPasteboardType, NSData*>*>* snap = savedClip;
                                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 240 * NSEC_PER_MSEC),
                                               dispatch_get_main_queue(), ^{
                                    if (!aliveFlag->load()) return;
                                    restore_pasteboard([NSPasteboard generalPasteboard], snap, seqAfterWrite);
                                });
                            } else {
                                restore_pasteboard(pb, savedClip, pb.changeCount);
                            }
                        }
                        selfPlat->engine->on_selection_converted(to_ru);
                    } else {
                        restore_pasteboard(pb, savedClip, seqAfterCopy);
                    }
                });
            }

            if (src) CFRelease(src);
            busyFlag->store(false);
        });
    }

    void save_ini(int autostart_configured = -1, int autostart_enabled = -1) {
        if (!engine || ini_path.empty()) return;
        sw::IniFile ini;
        ini.load(ini_path);
        engine->store_settings(ini);
        if (autostart_configured >= 0) ini.set_int("AutostartConfigured", autostart_configured);
        if (autostart_enabled >= 0) ini.set_int("AutostartEnabled", autostart_enabled);
        ini.save(ini_path);
    }

    void mode_changed() override;
    void request_quit() override {
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSApp terminate:nil];
        });
    }
    void settings_changed() override { save_ini(); }
    uint64_t now_ms() override { return steady_ms(); }
};

}  // namespace

// ============================================================================
// Контроллер macOS-приложения (Меню-бар, CGEventTap, NSWorkspace)
// ============================================================================
@implementation SwitcherController {
    std::unique_ptr<MacPlatform> _plat;
    std::unique_ptr<sw::Engine> _engine;

    NSStatusItem* _statusItem;
    NSImage* _iconAuto;
    NSImage* _iconGame;

    NSMenu* _menu;
    NSMenuItem* _itemSmart;
    NSMenuItem* _itemAuto;
    NSMenuItem* _itemGame;
    NSMenuItem* _itemSndOff;
    NSMenuItem* _itemSndBuiltin;
    NSMenuItem* _itemSndModes;
    NSMenuItem* _itemSndCustom;
    NSMenuItem* _itemSndSys;
    NSMenuItem* _itemAutostart;

    CFMachPortRef _eventTap;
    CFRunLoopSourceRef _runLoopSource;
    NSTimer* _watchdogTimer;
    double _watchdogInterval;
    pid_t _lastFrontmostPid;
    NSString* _lastFrontmostBundleId;

    bool _physLShift;
    bool _physRShift;
    bool _promptedAccessibility;
}

- (void)setupPathsAndDefaults {
    NSArray<NSString*>* dirs = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString* base = (dirs.count > 0) ? dirs[0] : [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support"];
    NSString* appSupport = [base stringByAppendingPathComponent:@"Switcher"];
    NSFileManager* fm = [NSFileManager defaultManager];
    [fm createDirectoryAtPath:appSupport withIntermediateDirectories:YES attributes:nil error:nil];

    _plat->support_dir     = ns_to_utf8(appSupport);
    _plat->ini_path        = ns_to_utf8([appSupport stringByAppendingPathComponent:@"settings.ini"]);
    _plat->exc_path        = ns_to_utf8([appSupport stringByAppendingPathComponent:@"exceptions.txt"]);
    _plat->games_path      = ns_to_utf8([appSupport stringByAppendingPathComponent:@"games.txt"]);
    _plat->cust_switch_wav = ns_to_utf8([appSupport stringByAppendingPathComponent:@"switch.wav"]);
    _plat->cust_on_wav     = ns_to_utf8([appSupport stringByAppendingPathComponent:@"on.wav"]);
    _plat->cust_off_wav    = ns_to_utf8([appSupport stringByAppendingPathComponent:@"off.wav"]);
    _plat->exe_path        = current_executable_path();

    // Если внутри .app/Contents/Resources лежат стартовые файлы — копируем их при первом запуске
    NSString* resDir = [[NSBundle mainBundle] resourcePath];
    if (resDir) {
        for (NSString* name in @[ @"exceptions.txt", @"games.txt", @"switch.wav", @"on.wav", @"off.wav" ]) {
            NSString* src = [resDir stringByAppendingPathComponent:name];
            NSString* dst = [appSupport stringByAppendingPathComponent:name];
            if ([fm fileExistsAtPath:src] && ![fm fileExistsAtPath:dst]) {
                [fm copyItemAtPath:src toPath:dst error:nil];
            }
        }
    }
}

- (void)initAutostart {
    sw::IniFile ini;
    ini.load(_plat->ini_path);
    int configured = ini.get_int("AutostartConfigured", 0);
    int wantAuto = ini.get_int("AutostartEnabled", 1);
    const bool tempPath = is_temporary_launch_path(_plat->exe_path);

    if (configured == 0) {
        // Не прописываем в LaunchAgents временный путь (.dmg / ~/Downloads / App Translocation)
        if (tempPath) return;
        if (set_launch_agent_enabled(true, _plat->exe_path)) {
            _plat->save_ini(1, 1);
        }
    } else if (wantAuto != 0) {
        // Если пользователь вручную удалил plist, уважаем его выбор и не включаем автозапуск обратно
        if (!is_launch_agent_enabled()) {
            _plat->save_ini(1, 0);
        } else if (!tempPath) {
            set_launch_agent_enabled(true, _plat->exe_path);
        }
    }
}

- (void)buildMenuBar {
    _iconAuto = create_menubar_badge([NSColor colorWithSRGBRed:34.0 / 255.0 green:165.0 / 255.0 blue:89.0 / 255.0 alpha:1.0], @"S");
    _iconGame = create_menubar_badge([NSColor colorWithSRGBRed:225.0 / 255.0 green:112.0 / 255.0 blue:26.0 / 255.0 alpha:1.0], @"G");

    _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    _menu = [[NSMenu alloc] initWithTitle:@"Switcher"];
    _menu.autoenablesItems = NO;

    unichar f8 = 0xF70B;  // NSF8FunctionKey
    NSString* f8Key = [NSString stringWithCharacters:&f8 length:1];

    // Режимы (компактный Вариант 1 из 0.8 с выровненными справа хоткеями macOS)
    _itemSmart = [[NSMenuItem alloc] initWithTitle:@"Умный режим" action:@selector(onModeSmart:) keyEquivalent:f8Key];
    _itemSmart.keyEquivalentModifierMask = NSEventModifierFlagControl;
    _itemSmart.target = self;

    _itemAuto = [[NSMenuItem alloc] initWithTitle:@"Авто (S)" action:@selector(onModeAuto:) keyEquivalent:f8Key];
    _itemAuto.keyEquivalentModifierMask = NSEventModifierFlagShift;
    _itemAuto.target = self;

    _itemGame = [[NSMenuItem alloc] initWithTitle:@"Игровой (G)" action:@selector(onModeGame:) keyEquivalent:f8Key];
    _itemGame.keyEquivalentModifierMask = NSEventModifierFlagShift;
    _itemGame.target = self;

    [_menu addItem:_itemSmart];
    [_menu addItem:_itemAuto];
    [_menu addItem:_itemGame];
    [_menu addItem:[NSMenuItem separatorItem]];

    // Подменю «Звук»
    NSMenu* soundMenu = [[NSMenu alloc] initWithTitle:@"Звук"];
    soundMenu.autoenablesItems = NO;

    _itemSndOff = [[NSMenuItem alloc] initWithTitle:@"Выкл" action:@selector(onSoundOff:) keyEquivalent:f8Key];
    _itemSndOff.keyEquivalentModifierMask = NSEventModifierFlagOption;
    _itemSndOff.target = self;

    _itemSndBuiltin = [[NSMenuItem alloc] initWithTitle:@"Встроенный" action:@selector(onSoundBuiltin:) keyEquivalent:@""];
    _itemSndBuiltin.target = self;

    _itemSndModes = [[NSMenuItem alloc] initWithTitle:@"Только режимы" action:@selector(onSoundModes:) keyEquivalent:@""];
    _itemSndModes.target = self;

    _itemSndCustom = [[NSMenuItem alloc] initWithTitle:@"Свои (.wav)" action:@selector(onSoundCustom:) keyEquivalent:@""];
    _itemSndCustom.target = self;

    _itemSndSys = [[NSMenuItem alloc] initWithTitle:@"macOS" action:@selector(onSoundSys:) keyEquivalent:@""];
    _itemSndSys.target = self;

    [soundMenu addItem:_itemSndOff];
    [soundMenu addItem:_itemSndBuiltin];
    [soundMenu addItem:_itemSndModes];
    [soundMenu addItem:_itemSndCustom];
    [soundMenu addItem:_itemSndSys];

    NSMenuItem* soundRoot = [[NSMenuItem alloc] initWithTitle:@"Звук" action:nil keyEquivalent:@""];
    soundRoot.submenu = soundMenu;
    [_menu addItem:soundRoot];

    // Подменю «Списки»
    NSMenu* filesMenu = [[NSMenu alloc] initWithTitle:@"Списки"];
    filesMenu.autoenablesItems = NO;

    NSMenuItem* itemExc = [[NSMenuItem alloc] initWithTitle:@"Исключения (exceptions.txt)" action:@selector(onOpenExceptions:) keyEquivalent:@""];
    itemExc.target = self;
    NSMenuItem* itemGames = [[NSMenuItem alloc] initWithTitle:@"Игры и IDE (games.txt)" action:@selector(onOpenGames:) keyEquivalent:@""];
    itemGames.target = self;
    NSMenuItem* itemFolder = [[NSMenuItem alloc] initWithTitle:@"Открыть папку настроек" action:@selector(onOpenSupportFolder:) keyEquivalent:@""];
    itemFolder.target = self;

    [filesMenu addItem:itemExc];
    [filesMenu addItem:itemGames];
    [filesMenu addItem:[NSMenuItem separatorItem]];
    [filesMenu addItem:itemFolder];

    NSMenuItem* filesRoot = [[NSMenuItem alloc] initWithTitle:@"Списки" action:nil keyEquivalent:@""];
    filesRoot.submenu = filesMenu;
    [_menu addItem:filesRoot];

    // Автозапуск
    _itemAutostart = [[NSMenuItem alloc] initWithTitle:@"Автозапуск с macOS" action:@selector(onToggleAutostart:) keyEquivalent:@""];
    _itemAutostart.target = self;
    [_menu addItem:_itemAutostart];

    [_menu addItem:[NSMenuItem separatorItem]];

    // Выход
    NSMenuItem* itemQuit = [[NSMenuItem alloc] initWithTitle:@"Выход" action:@selector(onQuit:) keyEquivalent:f8Key];
    itemQuit.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagShift;
    itemQuit.target = self;
    [_menu addItem:itemQuit];

    _statusItem.menu = _menu;
    [self refreshUI];
}

- (void)refreshUI {
    if (!_statusItem || !_engine) return;
    const bool autoOn = _engine->auto_enabled();
    const int wm = _engine->work_mode();
    const int sm = _engine->sound_mode();

    _statusItem.button.image = autoOn ? _iconAuto : _iconGame;
    if (wm == sw::WORK_MODE_SMART) {
        _statusItem.button.toolTip = autoOn ? @"Switcher 0.9 [Умный]: Авто (S)" : @"Switcher 0.9 [Умный]: Игровой (G)";
    } else {
        _statusItem.button.toolTip = autoOn ? @"Switcher 0.9: Авто (S)" : @"Switcher 0.9: Игровой (G)";
    }

    // Показываем ⇧F8 только на пункте, в который переключит Shift+F8 (без дубля на обоих)
    unichar f8 = 0xF70B;
    NSString* f8Key = [NSString stringWithCharacters:&f8 length:1];
    _itemAuto.keyEquivalent = autoOn ? @"" : f8Key;
    _itemAuto.keyEquivalentModifierMask = autoOn ? 0 : NSEventModifierFlagShift;
    _itemGame.keyEquivalent = autoOn ? f8Key : @"";
    _itemGame.keyEquivalentModifierMask = autoOn ? NSEventModifierFlagShift : 0;

    _itemSmart.state = (wm == sw::WORK_MODE_SMART) ? NSControlStateValueOn : NSControlStateValueOff;
    _itemAuto.state  = (wm == sw::WORK_MODE_AUTO)  ? NSControlStateValueOn : NSControlStateValueOff;
    _itemGame.state  = (wm == sw::WORK_MODE_GAME)  ? NSControlStateValueOn : NSControlStateValueOff;

    _itemSndOff.state     = (sm == sw::SOUND_MODE_OFF)        ? NSControlStateValueOn : NSControlStateValueOff;
    _itemSndBuiltin.state = (sm == sw::SOUND_MODE_BUILTIN)    ? NSControlStateValueOn : NSControlStateValueOff;
    _itemSndModes.state   = (sm == sw::SOUND_MODE_MODES_ONLY) ? NSControlStateValueOn : NSControlStateValueOff;
    _itemSndCustom.state  = (sm == sw::SOUND_MODE_CUSTOM)     ? NSControlStateValueOn : NSControlStateValueOff;
    _itemSndSys.state     = (sm == sw::SOUND_MODE_SYSTEM)     ? NSControlStateValueOn : NSControlStateValueOff;

    _itemAutostart.state = is_launch_agent_enabled() ? NSControlStateValueOn : NSControlStateValueOff;
}

// ----- Действия меню -----
- (void)onModeSmart:(id)sender {
    (void)sender;
    _engine->set_work_mode(sw::WORK_MODE_SMART, false);
    [self evaluateFrontmostAppWithSound:NO];
    _engine->play(_engine->auto_enabled() ? sw::SOUND_ON : sw::SOUND_OFF);
}
- (void)onModeAuto:(id)sender  { (void)sender; _engine->set_work_mode(sw::WORK_MODE_AUTO, true); }
- (void)onModeGame:(id)sender  { (void)sender; _engine->set_work_mode(sw::WORK_MODE_GAME, true); }

- (void)onSoundOff:(id)sender     { (void)sender; _engine->set_sound_mode(sw::SOUND_MODE_OFF, false); }
- (void)onSoundBuiltin:(id)sender { (void)sender; _engine->set_sound_mode(sw::SOUND_MODE_BUILTIN, true); }
- (void)onSoundModes:(id)sender   { (void)sender; _engine->set_sound_mode(sw::SOUND_MODE_MODES_ONLY, true); }
- (void)onSoundCustom:(id)sender  { (void)sender; _engine->set_sound_mode(sw::SOUND_MODE_CUSTOM, true); }
- (void)onSoundSys:(id)sender     { (void)sender; _engine->set_sound_mode(sw::SOUND_MODE_SYSTEM, true); }

- (void)onOpenExceptions:(id)sender {
    (void)sender;
    _engine->reload_files(true);
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:utf8_to_ns(_plat->exc_path)]];
}

- (void)onOpenGames:(id)sender {
    (void)sender;
    _engine->reload_files(true);
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:utf8_to_ns(_plat->games_path)]];
}

- (void)onOpenSupportFolder:(id)sender {
    (void)sender;
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:utf8_to_ns(_plat->support_dir)]];
}

- (void)onToggleAutostart:(id)sender {
    (void)sender;
    bool next = !is_launch_agent_enabled();
    if (set_launch_agent_enabled(next, _plat->exe_path)) {
        _plat->save_ini(1, next ? 1 : 0);
        [self refreshUI];
        _engine->play(next ? sw::SOUND_ON : sw::SOUND_OFF);
    }
}

- (void)onQuit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

// ----- Активное приложение (Smart Mode) -----
- (sw::AppInfo)extractAppInfo:(NSRunningApplication*)app {
    sw::AppInfo info;
    if (!app) return info;
    info.bundle_id = ns_to_utf8(app.bundleIdentifier);
    info.exe_path  = ns_to_utf8(app.executableURL.path);
    info.name      = ns_to_utf8(app.localizedName);
    if (app.bundleURL) {
        NSBundle* b = [NSBundle bundleWithURL:app.bundleURL];
        id cat = [b objectForInfoDictionaryKey:@"LSApplicationCategoryType"];
        if ([cat isKindOfClass:[NSString class]]) info.category = ns_to_utf8((NSString*)cat);
    }
    return info;
}

- (void)evaluateFrontmostAppWithSound:(BOOL)playSound {
    if (!_engine) return;
    _engine->reload_files(false);
    NSRunningApplication* fg = [[NSWorkspace sharedWorkspace] frontmostApplication];
    _lastFrontmostPid = fg ? fg.processIdentifier : 0;
    _lastFrontmostBundleId = fg.bundleIdentifier ? [fg.bundleIdentifier copy] : @"";
    _engine->evaluate_app([self extractAppInfo:fg], playSound ? true : false);
    [self refreshUI];
}

- (void)onWorkspaceAppActivated:(NSNotification*)note {
    _engine->on_focus_changed();
    _engine->reload_files(false);
    NSRunningApplication* app = note.userInfo[NSWorkspaceApplicationKey];
    if (!app) app = [[NSWorkspace sharedWorkspace] frontmostApplication];
    _lastFrontmostPid = app ? app.processIdentifier : 0;
    _lastFrontmostBundleId = app.bundleIdentifier ? [app.bundleIdentifier copy] : @"";
    _engine->evaluate_app([self extractAppInfo:app], true);
    [self refreshUI];
}

- (void)onSystemWake:(NSNotification*)note {
    (void)note;
    _physLShift = false;
    _physRShift = false;
    _engine->reset_all();
    if (_eventTap) CGEventTapEnable(_eventTap, true);
}

// ----- Обработка CGEventTap -----
- (CGEventRef)handleCGEvent:(CGEventRef)event type:(CGEventType)type {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        if (_eventTap) CGEventTapEnable(_eventTap, true);
        return event;
    }

    // Игнорируем собственные синтезированные нажатия
    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kInjectedTag) {
        return event;
    }

    // Встроенная защита macOS: в полях ввода паролей ничего не перехватываем
    if (IsSecureEventInputEnabled()) {
        _physLShift = false;
        _physRShift = false;
        _engine->reset_all();
        return event;
    }

    if (type == kCGEventLeftMouseDown || type == kCGEventRightMouseDown || type == kCGEventOtherMouseDown) {
        _engine->on_mouse_click();
        return event;
    }

    const uint16_t vk = static_cast<uint16_t>(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
    const CGEventFlags flags = CGEventGetFlags(event);

    sw::KeyEvent kev;
    kev.kind    = classify_macos_vk(vk);
    kev.code    = vk;
    kev.time_ms = steady_ms();
    kev.control = (flags & kCGEventFlagMaskControl) != 0;
    kev.option  = (flags & kCGEventFlagMaskAlternate) != 0;
    kev.command = (flags & kCGEventFlagMaskCommand) != 0;
    kev.caps    = (flags & kCGEventFlagMaskAlphaShift) != 0;

    if (type == kCGEventFlagsChanged) {
        if (vk == kVK_Shift || vk == kVK_RightShift) {
            const bool anyShift = (flags & kCGEventFlagMaskShift) != 0;
            kev.shift_side = (vk == kVK_Shift) ? 1 : 2;
            if (!anyShift) {
                _physLShift = false;
                _physRShift = false;
                kev.down = false;
            } else if (vk == kVK_Shift) {
                bool devDown = (flags & NX_DEVICELSHIFTKEYMASK) != 0;
                kev.down = ((flags & (NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK)) != 0) ? devDown : !_physLShift;
                _physLShift = kev.down;
            } else {
                bool devDown = (flags & NX_DEVICERSHIFTKEYMASK) != 0;
                kev.down = ((flags & (NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK)) != 0) ? devDown : !_physRShift;
                _physRShift = kev.down;
            }
            kev.shift = _physLShift || _physRShift || anyShift;
            _engine->handle_key(kev);
            return event;
        }

        if (kev.kind == sw::KeyKind::Control) kev.down = kev.control;
        else if (kev.kind == sw::KeyKind::Option) kev.down = kev.option;
        else if (kev.kind == sw::KeyKind::Command) kev.down = kev.command;
        else if (kev.kind == sw::KeyKind::CapsLock) kev.down = kev.caps;
        else return event;

        kev.shift = (flags & kCGEventFlagMaskShift) != 0;
        _engine->handle_key(kev);
        return event;
    }

    if (type == kCGEventKeyDown || type == kCGEventKeyUp) {
        kev.down  = (type == kCGEventKeyDown);
        kev.shift = _physLShift || _physRShift || ((flags & kCGEventFlagMaskShift) != 0);

        // Защита от автоповтора при зажатии F8
        if (kev.down && kev.kind == sw::KeyKind::F8 &&
            CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0) {
            return nullptr;
        }

        if (_engine->handle_key(kev)) {
            return nullptr;  // Поглощаем клавишу (замена текста отправляется через CGEventPost)
        }
    }
    return event;
}

static CGEventRef event_tap_callback(CGEventTapProxy, CGEventType type, CGEventRef event, void* refcon) {
    SwitcherController* self = (__bridge SwitcherController*)refcon;
    return self ? [self handleCGEvent:event type:type] : event;
}

static void input_sources_changed_cb(CFNotificationCenterRef, void* observer, CFStringRef name, const void*, CFDictionaryRef) {
    SwitcherController* self = (__bridge SwitcherController*)observer;
    if (!self) return;
    if (name && CFStringCompare(name, kTISNotifySelectedKeyboardInputSourceChanged, 0) == kCFCompareEqualTo) {
        [self onSelectedInputSourceChanged];
    } else {
        [self rebuildLayoutTable];
    }
}

- (void)onSelectedInputSourceChanged {
    if (!_plat) return;
    if (_plat->record_current_input_source()) {
        [self rebuildLayoutTable];
    }
}

- (void)rebuildLayoutTable {
    if (_engine && _plat) {
        _engine->set_key_table(build_system_key_table(_plat->preferred_en_source_id, _plat->preferred_ru_source_id));
    }
}

- (void)scheduleWatchdogWithInterval:(double)interval {
    if (_watchdogTimer && _watchdogInterval == interval) return;
    [_watchdogTimer invalidate];
    _watchdogInterval = interval;
    _watchdogTimer = [NSTimer scheduledTimerWithTimeInterval:interval
                                                      target:self
                                                    selector:@selector(onWatchdogTick:)
                                                    userInfo:nil
                                                     repeats:YES];
}

- (bool)tryInstallEventTap {
    if (_eventTap) return true;
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) |
                       CGEventMaskBit(kCGEventKeyUp) |
                       CGEventMaskBit(kCGEventFlagsChanged) |
                       CGEventMaskBit(kCGEventLeftMouseDown) |
                       CGEventMaskBit(kCGEventRightMouseDown) |
                       CGEventMaskBit(kCGEventOtherMouseDown);

    _eventTap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                                 mask, event_tap_callback, (__bridge void*)self);
    if (!_eventTap) return false;

    _runLoopSource = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, _eventTap, 0);
    CFRunLoopAddSource(CFRunLoopGetMain(), _runLoopSource, kCFRunLoopCommonModes);
    CGEventTapEnable(_eventTap, true);
    return true;
}

- (void)promptAccessibilityIfNeeded {
    NSDictionary* opts = @{ (__bridge NSString*)kAXTrustedCheckOptionPrompt : @YES };
    if (AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts)) {
        [self tryInstallEventTap];
        return;
    }
    if (_promptedAccessibility) return;
    _promptedAccessibility = true;

    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Требуется доступ «Универсальный доступ» (Accessibility)";
    alert.informativeText =
        @"Чтобы Switcher мог автоматически переключать раскладку и обрабатывать 2xShift, "
        @"включите Switcher в разделе:\n\n"
        @"Системные настройки → Конфиденциальность и безопасность → Универсальный доступ.\n\n"
        @"Перезапускать программу не нужно — она активируется автоматически сразу после выдачи доступа.";
    [alert addButtonWithTitle:@"Открыть настройки"];
    [alert addButtonWithTitle:@"Позже"];
    if (@available(macOS 14.0, *)) {
        [NSApp activate];
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
    }
    if ([alert runModal] == NSAlertFirstButtonReturn) {
        NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

- (void)onWatchdogTick:(NSTimer*)timer {
    (void)timer;
    // Синхронизируем флаги физического Shift на случай потери события FlagsChanged
    if ((CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskShift) == 0) {
        _physLShift = false;
        _physRShift = false;
    }
    if (!_eventTap) {
        if (AXIsProcessTrusted() && [self tryInstallEventTap]) {
            [self scheduleWatchdogWithInterval:5.0];
        }
    } else if (!CGEventTapIsEnabled(_eventTap)) {
        CGEventTapEnable(_eventTap, true);
    }
    if (_engine && _engine->work_mode() == sw::WORK_MODE_SMART) {
        const bool reloaded = _engine->reload_files(false);
        NSRunningApplication* fg = [[NSWorkspace sharedWorkspace] frontmostApplication];
        const pid_t curPid = fg ? fg.processIdentifier : 0;
        NSString* curBundle = fg.bundleIdentifier ? fg.bundleIdentifier : @"";
        if (reloaded || curPid != _lastFrontmostPid || ![curBundle isEqualToString:(_lastFrontmostBundleId ?: @"")]) {
            _lastFrontmostPid = curPid;
            _lastFrontmostBundleId = [curBundle copy];
            _engine->evaluate_app([self extractAppInfo:fg], false);
            [self refreshUI];
        }
    }
}

- (void)setupAndRun {
    _plat = std::make_unique<MacPlatform>();
    _plat->controller = self;
    [self setupPathsAndDefaults];

    _engine = std::make_unique<sw::Engine>(_plat.get());
    _plat->engine = _engine.get();

    sw::IniFile ini;
    ini.load(_plat->ini_path);
    _engine->load_settings(ini);

    _plat->init_audio();
    _plat->record_current_input_source();
    _engine->set_key_table(build_system_key_table(_plat->preferred_en_source_id, _plat->preferred_ru_source_id));
    _engine->set_data_files(_plat->exc_path, _plat->games_path,
                            sw::default_exceptions_text(), sw::default_games_text_macos());
    _engine->reload_files(true);

    [self initAutostart];
    [self buildMenuBar];
    [self evaluateFrontmostAppWithSound:NO];

    NSNotificationCenter* wsnc = [[NSWorkspace sharedWorkspace] notificationCenter];
    [wsnc addObserver:self selector:@selector(onWorkspaceAppActivated:) name:NSWorkspaceDidActivateApplicationNotification object:nil];
    [wsnc addObserver:self selector:@selector(onSystemWake:) name:NSWorkspaceDidWakeNotification object:nil];

    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), (__bridge const void*)self,
                                    input_sources_changed_cb, kTISNotifyEnabledKeyboardInputSourcesChanged,
                                    nullptr, CFNotificationSuspensionBehaviorDeliverImmediately);
    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), (__bridge const void*)self,
                                    input_sources_changed_cb, kTISNotifySelectedKeyboardInputSourceChanged,
                                    nullptr, CFNotificationSuspensionBehaviorDeliverImmediately);

    const bool tapInstalled = [self tryInstallEventTap];
    if (!tapInstalled) {
        [self promptAccessibilityIfNeeded];
    }

    // 2 с — только пока ждём выдачу прав Accessibility; после активации хука снижаем до 5 с без лишних опросов
    [self scheduleWatchdogWithInterval:tapInstalled ? 5.0 : 2.0];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    if (_plat) _plat->alive->store(false);
    [_watchdogTimer invalidate];
    _watchdogTimer = nil;
    CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetDistributedCenter(), (__bridge const void*)self);
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];
    if (_eventTap) {
        CGEventTapEnable(_eventTap, false);
        if (_runLoopSource) {
            CFRunLoopRemoveSource(CFRunLoopGetMain(), _runLoopSource, kCFRunLoopCommonModes);
            CFRelease(_runLoopSource);
            _runLoopSource = nullptr;
        }
        CFRelease(_eventTap);
        _eventTap = nullptr;
    }
}

@end

namespace {

void MacPlatform::mode_changed() {
    SwitcherController* ctrl = controller;
    if (!ctrl) return;
    if ([NSThread isMainThread]) [ctrl refreshUI];
    else dispatch_async(dispatch_get_main_queue(), ^{ [ctrl refreshUI]; });
}

bool ensure_single_instance_or_upgrade(const std::string& my_exe) {
    NSArray<NSRunningApplication*>* running =
        [NSRunningApplication runningApplicationsWithBundleIdentifier:utf8_to_ns(kBundleId)];
    pid_t me = getpid();
    for (NSRunningApplication* app in running) {
        if (app.processIdentifier == me) continue;
        std::string other_exe = ns_to_utf8([app.executableURL.path stringByStandardizingPath]);
        if (!other_exe.empty() && other_exe == my_exe) {
            return false;  // Уже запущена эта же копия
        }
        // Мягко завершаем более старую копию для бесшовного обновления
        [app terminate];
        for (int i = 0; i < 30 && !app.terminated; ++i) usleep(50 * 1000);
    }
    return true;
}

}  // namespace

int main(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        std::string my_exe = current_executable_path();
        if (!ensure_single_instance_or_upgrade(my_exe)) {
            return 0;
        }

        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];

        SwitcherController* controller = [[SwitcherController alloc] init];
        app.delegate = controller;
        [controller setupAndRun];
        [app run];
    }
    return 0;
}
