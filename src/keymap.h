#pragma once

#include <QByteArray>
#include <QChar>
#include <QString>
#include <QtGlobal>

#include <memory>

// Maps a browser KeyboardEvent.code (such as "KeyA" or "ArrowLeft") to a Linux
// evdev keycode, which is what the virtual keyboard sends. Unknown keys map to
// 0 and are dropped.
namespace KeyMap {

quint32 evdev(const QString &code);

} // namespace KeyMap

// The host's XKB layout, compiled once: the keymap text the virtual keyboard
// uploads, and the key and modifiers that type a given character on it. A
// browser reports characters from the viewer's own layout, which may not be
// the host's, so typing by character keeps what is typed and what appears the
// same on both machines.
class KeyLayout {
public:
    struct Stroke {
        quint32 evdev = 0;     // 0 when the character can't be typed
        quint32 modifiers = 0; // XKB modifier mask (Shift 1, Ctrl 4, Alt 8, …)
    };

    explicit KeyLayout(const QString &layout);
    ~KeyLayout();
    KeyLayout(const KeyLayout &) = delete;
    KeyLayout &operator=(const KeyLayout &) = delete;

    bool isValid() const;
    // The XKB keymap as text, empty if it couldn't be compiled.
    QByteArray text() const;
    Stroke stroke(QChar character) const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};
