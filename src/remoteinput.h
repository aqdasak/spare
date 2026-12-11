#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

// Sends the browser's mouse and keyboard to Hyprland through the compositor's
// virtual pointer and virtual keyboard protocols. Everything happens on a
// private Wayland connection in a worker thread: calls from the window only
// queue an event, and a pipe wakes the worker so it can marshal it.
//
// Coordinates travel as fractions of the spare monitor (0 to 1). The worker
// turns them into the compositor-wide position that virtual pointers expect.
class RemoteInput : public QObject {
    Q_OBJECT

public:
    explicit RemoteInput(QObject *parent = nullptr);
    ~RemoteInput() override;

    // The spare monitor's placement and logical size, plus the bounding box of
    // every monitor, both in compositor coordinates. Called before start().
    void setGeometry(int monitorX, int monitorY, int monitorWidth, int monitorHeight,
                     int layoutX, int layoutY, int layoutWidth, int layoutHeight);
    // Hyprland's keyboard layout, so typed characters match the host's layout.
    void setLayout(const QString &layout);

    void start();
    void stop();

    void move(double u, double v);
    void button(int evdevButton, bool pressed);
    void scroll(double steps);
    // evdevCode is the physical key; character, when printable, is what the
    // viewer's browser says it typed, so the host's layout can type exactly
    // that.
    void key(quint32 evdevCode, QChar character, bool pressed, quint32 modifiers);

signals:
    // A missing protocol or a dropped compositor connection. The host shows it
    // rather than silently dropping the browser's input.
    void failed(const QString &message);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
