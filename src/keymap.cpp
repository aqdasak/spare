#include "keymap.h"

#include <QHash>

#include <xkbcommon/xkbcommon.h>

#include <cstdlib>

namespace {

QHash<QString, quint32> buildMap() {
    QHash<QString, quint32> map;

    // Letters follow the physical QWERTY rows, not the alphabet: KEY_A is 30
    // but KEY_Z is 44. Digits likewise: KEY_1 is 2 and KEY_0 is 11.
    const QHash<QString, quint32> letters{
        {"KeyQ", 16}, {"KeyW", 17}, {"KeyE", 18}, {"KeyR", 19}, {"KeyT", 20},
        {"KeyY", 21}, {"KeyU", 22}, {"KeyI", 23}, {"KeyO", 24}, {"KeyP", 25},
        {"KeyA", 30}, {"KeyS", 31}, {"KeyD", 32}, {"KeyF", 33}, {"KeyG", 34},
        {"KeyH", 35}, {"KeyJ", 36}, {"KeyK", 37}, {"KeyL", 38},
        {"KeyZ", 44}, {"KeyX", 45}, {"KeyC", 46}, {"KeyV", 47}, {"KeyB", 48},
        {"KeyN", 49}, {"KeyM", 50},
    };
    for (auto it = letters.begin(); it != letters.end(); ++it)
        map.insert(it.key(), it.value());
    map.insert("Digit1", 2);
    map.insert("Digit2", 3);
    map.insert("Digit3", 4);
    map.insert("Digit4", 5);
    map.insert("Digit5", 6);
    map.insert("Digit6", 7);
    map.insert("Digit7", 8);
    map.insert("Digit8", 9);
    map.insert("Digit9", 10);
    map.insert("Digit0", 11);

    const QHash<QString, quint32> named{
        {"Escape", 1},        {"Backspace", 14},  {"Tab", 15},          {"Enter", 28},
        {"NumpadEnter", 96},  {"ControlLeft", 29}, {"ControlRight", 97}, {"ShiftLeft", 42},
        {"ShiftRight", 54},   {"AltLeft", 56},    {"AltRight", 100},    {"MetaLeft", 125},
        {"MetaRight", 126},   {"ContextMenu", 127}, {"Space", 57},      {"CapsLock", 58},
        {"Minus", 12},        {"Equal", 13},      {"BracketLeft", 26},  {"BracketRight", 27},
        {"Backslash", 43},    {"Semicolon", 39},  {"Apostrophe", 40},   {"Backquote", 41},
        {"Comma", 51},        {"Period", 52},     {"Slash", 53},        {"IntlBackslash", 86},
        {"ArrowUp", 103},     {"ArrowLeft", 105}, {"ArrowRight", 106},  {"ArrowDown", 108},
        {"Insert", 110},      {"Delete", 111},    {"Home", 102},        {"End", 107},
        {"PageUp", 104},      {"PageDown", 109},  {"PrintScreen", 99},  {"ScrollLock", 70},
        {"Pause", 119},       {"NumLock", 69},    {"NumpadMultiply", 55},{"NumpadAdd", 78},
        {"NumpadSubtract", 74},{"NumpadDecimal", 83},{"NumpadDivide", 98}, {"Numpad0", 82},
        {"Numpad1", 79},      {"Numpad2", 80},    {"Numpad3", 81},      {"Numpad4", 75},
        {"Numpad5", 76},      {"Numpad6", 77},    {"Numpad7", 71},      {"Numpad8", 72},
        {"Numpad9", 73},
    };
    for (auto it = named.begin(); it != named.end(); ++it)
        map.insert(it.key(), it.value());

    // F1 to F10 are 59 to 68, and F11 and F12 follow after 87 and 88.
    map.insert("F1", 59);
    map.insert("F2", 60);
    map.insert("F3", 61);
    map.insert("F4", 62);
    map.insert("F5", 63);
    map.insert("F6", 64);
    map.insert("F7", 65);
    map.insert("F8", 66);
    map.insert("F9", 67);
    map.insert("F10", 68);
    map.insert("F11", 87);
    map.insert("F12", 88);
    return map;
}

} // namespace

quint32 KeyMap::evdev(const QString &code) {
    static const QHash<QString, quint32> map = buildMap();
    return map.value(code, 0);
}

struct KeyLayout::Private {
    xkb_context *context = nullptr;
    xkb_keymap *keymap = nullptr;
    QByteArray text;
    QHash<quint32, Stroke> strokes; // keysym to how it is typed

    ~Private() {
        if (keymap)
            xkb_keymap_unref(keymap);
        if (context)
            xkb_context_unref(context);
    }

    // Every printable keysym the layout can type, with the fewest modifiers
    // that reach it: a character prefers its plain key over one that happens
    // to need Shift or AltGr.
    void collectStrokes() {
        xkb_state *state = xkb_state_new(keymap);
        if (!state)
            return;
        const xkb_keycode_t first = xkb_keymap_min_keycode(keymap);
        const xkb_keycode_t last = xkb_keymap_max_keycode(keymap);
        for (int bits = 0; bits <= 8; ++bits) {
            for (quint32 mask = 0; mask < 256u; ++mask) {
                if (int(qPopulationCount(mask)) != bits)
                    continue;
                xkb_state_update_mask(state, mask, 0, 0, 0, 0, 0);
                for (xkb_keycode_t code = first; code <= last; ++code) {
                    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(state, code);
                    if (keysym == XKB_KEY_NoSymbol || strokes.contains(keysym)
                        || xkb_keysym_to_utf32(keysym) == 0)
                        continue;
                    // The compositor takes evdev codes and adds the XKB offset
                    // itself, so store the code without it.
                    strokes.insert(keysym, Stroke{quint32(code) - 8, mask});
                }
            }
        }
        xkb_state_unref(state);
    }
};

KeyLayout::KeyLayout(const QString &layout) : d(new Private) {
    d->context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!d->context)
        return;
    // The names only borrow the bytes while the call runs, so each attempt
    // keeps its own buffer alive.
    const auto compile = [this](const QByteArray &name) {
        xkb_rule_names names{"evdev", "pc105", name.constData(), "", ""};
        return xkb_keymap_new_from_names(d->context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    };
    const QByteArray name = layout.isEmpty() ? QByteArrayLiteral("us") : layout.toUtf8();
    d->keymap = compile(name);
    // An unknown layout name falls back to the one every keymap has.
    if (!d->keymap && name != "us")
        d->keymap = compile(QByteArrayLiteral("us"));
    if (!d->keymap)
        return;
    char *text = xkb_keymap_get_as_string(d->keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (text) {
        d->text = QByteArray(text);
        std::free(text);
    }
    d->collectStrokes();
}

KeyLayout::~KeyLayout() = default;

bool KeyLayout::isValid() const {
    return d->keymap && !d->text.isEmpty();
}

QByteArray KeyLayout::text() const {
    return d->text;
}

KeyLayout::Stroke KeyLayout::stroke(QChar character) const {
    if (!d->keymap || !character.isPrint())
        return {};
    return d->strokes.value(xkb_utf32_to_keysym(character.unicode()));
}
