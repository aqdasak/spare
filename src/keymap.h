#pragma once

#include <QString>
#include <QtGlobal>

// Maps a browser KeyboardEvent.code (such as "KeyA" or "ArrowLeft") to a Linux
// evdev keycode, which is what the virtual keyboard sends. Unknown keys map to
// 0 and are dropped.
namespace KeyMap {

quint32 evdev(const QString &code);

} // namespace KeyMap
