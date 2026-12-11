// Sends browser input to Hyprland with the virtual pointer and virtual
// keyboard protocols. See remoteinput.h for why this runs in its own thread.

#include "remoteinput.h"

#include <QDateTime>
#include <QMutex>
#include <QQueue>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "keymap.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

namespace {

constexpr uint32_t kTimestamp = 0; // filled per event

quint32 nowMs() {
    return static_cast<quint32>(QDateTime::currentMSecsSinceEpoch());
}

struct InputState {
    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    wl_seat *seat = nullptr;
    zwlr_virtual_pointer_manager_v1 *pointerManager = nullptr;
    zwp_virtual_keyboard_manager_v1 *keyboardManager = nullptr;
    zwlr_virtual_pointer_v1 *pointer = nullptr;
    zwp_virtual_keyboard_v1 *keyboard = nullptr;
    uint32_t pointerManagerVersion = 1;
};

void handleGlobal(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    auto *state = static_cast<InputState *>(data);
    if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        if (!state->seat)
            state->seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 7u)));
    } else if (std::strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
        state->pointerManagerVersion = std::min(version, 2u);
        state->pointerManager = static_cast<zwlr_virtual_pointer_manager_v1 *>(
            wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, state->pointerManagerVersion));
    } else if (std::strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
        state->keyboardManager = static_cast<zwp_virtual_keyboard_manager_v1 *>(
            wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1));
    }
}

void handleGlobalRemove(void *, wl_registry *, uint32_t) {}

const wl_registry_listener registryListener = {handleGlobal, handleGlobalRemove};

bool uploadKeymap(InputState *state, const QByteArray &keymap) {
    if (keymap.isEmpty())
        return false;

    const int fd = static_cast<int>(syscall(SYS_memfd_create, "spare-keymap", MFD_CLOEXEC));
    if (fd < 0)
        return false;
    if (ftruncate(fd, keymap.size()) != 0) {
        close(fd);
        return false;
    }
    ssize_t written = 0;
    while (written < keymap.size()) {
        const ssize_t n = write(fd, keymap.constData() + written, keymap.size() - written);
        if (n <= 0) {
            close(fd);
            return false;
        }
        written += n;
    }
    zwp_virtual_keyboard_v1_keymap(state->keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   static_cast<uint32_t>(keymap.size()));
    close(fd);
    return true;
}

} // namespace

struct RemoteInput::Private {
    enum class Type { Move, Button, Scroll, Key, Quit };
    struct Command {
        Type type = Type::Move;
        double u = 0;
        double v = 0;
        int button = 0;
        bool pressed = false;
        double steps = 0;
        quint32 code = 0;
        QChar character;
        quint32 modifiers = 0;
    };

    RemoteInput *q = nullptr;
    QMutex mutex;
    QQueue<Command> queue;
    int wake[2] = {-1, -1};
    std::atomic<bool> stopped{false};
    std::atomic<bool> running{false};
    std::thread thread;

    int monitorX = 0;
    int monitorY = 0;
    int monitorWidth = 1;
    int monitorHeight = 1;
    int layoutX = 0;
    int layoutY = 0;
    int layoutWidth = 1;
    int layoutHeight = 1;
    QByteArray layout = "us";

    void post(const Command &command) {
        {
            QMutexLocker lock(&mutex);
            queue.enqueue(command);
        }
        if (wake[1] >= 0) {
            const char byte = 1;
            [[maybe_unused]] const ssize_t n = ::write(wake[1], &byte, 1);
        }
    }

    // A compositor-wide absolute position, from a fraction of the monitor.
    void target(double u, double v, uint32_t *x, uint32_t *y) const {
        const double globalX = monitorX + qBound(0.0, u, 1.0) * monitorWidth;
        const double globalY = monitorY + qBound(0.0, v, 1.0) * monitorHeight;
        *x = static_cast<uint32_t>(qBound(0.0, globalX - layoutX, static_cast<double>(layoutWidth)));
        *y = static_cast<uint32_t>(qBound(0.0, globalY - layoutY, static_cast<double>(layoutHeight)));
    }

    void run() {
        InputState state;
        state.display = wl_display_connect(nullptr);
        if (!state.display) {
            emit q->failed(RemoteInput::tr("Could not connect to Hyprland's Wayland socket."));
            return;
        }
        state.registry = wl_display_get_registry(state.display);
        wl_registry_add_listener(state.registry, &registryListener, &state);
        if (wl_display_roundtrip(state.display) < 0 || !state.seat || !state.pointerManager || !state.keyboardManager) {
            emit q->failed(RemoteInput::tr("Hyprland did not offer its virtual pointer and keyboard."));
            wl_display_disconnect(state.display);
            return;
        }
        state.pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(state.pointerManager, state.seat);
        state.keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(state.keyboardManager, state.seat);
        const KeyLayout keyLayout(QString::fromUtf8(layout));
        uploadKeymap(&state, keyLayout.text());
        wl_display_roundtrip(state.display);

        while (!stopped.load()) {
            QQueue<Command> commands;
            {
                QMutexLocker lock(&mutex);
                commands.swap(queue);
            }
            for (const Command &command : commands) {
                if (command.type == Type::Quit)
                    stopped.store(true);
                else if (command.type == Type::Move) {
                    uint32_t x = 0, y = 0;
                    target(command.u, command.v, &x, &y);
                    zwlr_virtual_pointer_v1_motion_absolute(state.pointer, nowMs(), x, y,
                                                            static_cast<uint32_t>(layoutWidth),
                                                            static_cast<uint32_t>(layoutHeight));
                    if (state.pointerManagerVersion >= 2)
                        zwlr_virtual_pointer_v1_frame(state.pointer);
                } else if (command.type == Type::Button) {
                    zwlr_virtual_pointer_v1_button(state.pointer, nowMs(), static_cast<uint32_t>(command.button),
                                                   command.pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                                                                   : WL_POINTER_BUTTON_STATE_RELEASED);
                    if (state.pointerManagerVersion >= 2)
                        zwlr_virtual_pointer_v1_frame(state.pointer);
                } else if (command.type == Type::Scroll) {
                    zwlr_virtual_pointer_v1_axis_source(state.pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
                    zwlr_virtual_pointer_v1_axis(state.pointer, nowMs(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                                 wl_fixed_from_double(-command.steps * 15));
                    zwlr_virtual_pointer_v1_axis_discrete(state.pointer, nowMs(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                                          wl_fixed_from_double(-command.steps * 15),
                                                          static_cast<int>(command.steps));
                    if (state.pointerManagerVersion >= 2)
                        zwlr_virtual_pointer_v1_frame(state.pointer);
                } else if (command.type == Type::Key) {
                    quint32 code = command.code;
                    quint32 modifiers = command.modifiers;
                    if (!command.character.isNull()) {
                        const KeyLayout::Stroke stroke = keyLayout.stroke(command.character);
                        if (stroke.evdev != 0) {
                            code = stroke.evdev;
                            // The layout decides Shift and AltGr; Ctrl, Alt and
                            // Super still mean the shortcut the user pressed,
                            // unless the character itself needs AltGr, which
                            // browsers report as Ctrl+Alt.
                            modifiers = stroke.modifiers;
                            if ((stroke.modifiers & ~1u) == 0)
                                modifiers |= command.modifiers & (4u | 8u | 64u);
                        }
                    }
                    zwp_virtual_keyboard_v1_modifiers(state.keyboard, modifiers, 0, 0, 0);
                    // Wayland keyboards take evdev codes; the compositor adds
                    // the XKB offset itself.
                    zwp_virtual_keyboard_v1_key(state.keyboard, nowMs(), code,
                                                command.pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                                                : WL_KEYBOARD_KEY_STATE_RELEASED);
                }
            }
            if (state.display)
                wl_display_flush(state.display);
            if (stopped.load())
                break;

            pollfd fds[2] = {{wl_display_get_fd(state.display), POLLIN, 0}, {wake[0], POLLIN, 0}};
            // A finite wait keeps the thread responsive even if a wake byte is lost.
            if (poll(fds, 2, 200) < 0 && errno != EINTR)
                break;
            if (fds[1].revents & POLLIN) {
                char buffer[64];
                while (::read(wake[0], buffer, sizeof buffer) > 0) {}
            }
            if (fds[0].revents & POLLIN) {
                if (wl_display_dispatch(state.display) < 0)
                    break;
            } else {
                wl_display_dispatch_pending(state.display);
            }
        }

        if (state.keyboard)
            zwp_virtual_keyboard_v1_destroy(state.keyboard);
        if (state.pointer)
            zwlr_virtual_pointer_v1_destroy(state.pointer);
        if (state.display)
            wl_display_flush(state.display);
        if (state.display)
            wl_display_disconnect(state.display);
    }
};

RemoteInput::RemoteInput(QObject *parent) : QObject(parent), d(new Private) {
    d->q = this;
}

RemoteInput::~RemoteInput() {
    stop();
}

void RemoteInput::setGeometry(int monitorX, int monitorY, int monitorWidth, int monitorHeight, int layoutX,
                              int layoutY, int layoutWidth, int layoutHeight) {
    d->monitorX = monitorX;
    d->monitorY = monitorY;
    d->monitorWidth = qMax(1, monitorWidth);
    d->monitorHeight = qMax(1, monitorHeight);
    d->layoutX = layoutX;
    d->layoutY = layoutY;
    d->layoutWidth = qMax(1, layoutWidth);
    d->layoutHeight = qMax(1, layoutHeight);
}

void RemoteInput::setLayout(const QString &layout) {
    d->layout = layout.toUtf8();
}

void RemoteInput::start() {
    if (d->running.exchange(true))
        return;
    if (pipe2(d->wake, O_NONBLOCK | O_CLOEXEC) != 0)
        d->wake[0] = d->wake[1] = -1;
    d->thread = std::thread(&Private::run, d.get());
}

void RemoteInput::stop() {
    if (!d->running.exchange(false))
        return;
    d->stopped.store(true);
    if (d->wake[1] >= 0) {
        const char byte = 1;
        [[maybe_unused]] const ssize_t n = ::write(d->wake[1], &byte, 1);
    }
    if (d->thread.joinable())
        d->thread.join();
    if (d->wake[0] >= 0)
        close(d->wake[0]);
    if (d->wake[1] >= 0)
        close(d->wake[1]);
    d->wake[0] = d->wake[1] = -1;
}

void RemoteInput::move(double u, double v) {
    Private::Command command;
    command.type = Private::Type::Move;
    command.u = u;
    command.v = v;
    d->post(command);
}

void RemoteInput::button(int evdevButton, bool pressed) {
    Private::Command command;
    command.type = Private::Type::Button;
    command.button = evdevButton;
    command.pressed = pressed;
    d->post(command);
}

void RemoteInput::scroll(double steps) {
    Private::Command command;
    command.type = Private::Type::Scroll;
    command.steps = steps;
    d->post(command);
}

void RemoteInput::key(quint32 evdevCode, QChar character, bool pressed, quint32 modifiers) {
    Private::Command command;
    command.type = Private::Type::Key;
    command.code = evdevCode;
    command.character = character;
    command.pressed = pressed;
    command.modifiers = modifiers;
    d->post(command);
}
