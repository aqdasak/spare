#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>

#include <functional>

// Creates and removes a Hyprland headless output, and keeps its placement.
// Every hyprctl call is asynchronous, so the window never waits on the
// compositor.
class HeadlessMonitor : public QObject {
    Q_OBJECT

public:
    explicit HeadlessMonitor(const QString &hyprctl = {}, const QString &stateFile = {},
                             QObject *parent = nullptr);
    ~HeadlessMonitor() override;

    bool active() const { return !m_name.isEmpty(); }
    QString name() const { return m_name; }

    // Placement of the spare monitor, in compositor (logical) coordinates.
    int x() const { return m_x; }
    int y() const { return m_y; }
    int width() const { return m_logicalWidth; }
    int height() const { return m_logicalHeight; }
    int workspace() const { return m_workspace; }
    // Hyprland's keyboard layout (for example "us"), so the browser's keys
    // type what the host's keyboard would.
    QString keyboardLayout() const { return m_keyboardLayout; }
    // Bounding box of every monitor: what a virtual pointer's absolute
    // coordinates are measured against.
    int layoutX() const { return m_layoutX; }
    int layoutY() const { return m_layoutY; }
    int layoutWidth() const { return m_layoutWidth; }
    int layoutHeight() const { return m_layoutHeight; }

    void start(int width, int height);
    void stop();
    // Blocking removal for when the app quits, keeping no output behind.
    void stopNow();
    void moveFocusedWindowHere();
    // The same, but to a monitor that isn't the spare one.
    void moveFocusedWindowToHost();
    void refresh();

    // Cleans up an output a previous run left behind after a crash.
    void recover();

signals:
    void started();
    void stopped();
    void changed();
    void failed(const QString &message);

private:
    using Callback = std::function<void(bool ok, const QByteArray &out, const QByteArray &err)>;

    void run(const QStringList &arguments, Callback callback);
    void readMonitors();
    void applyPlacement();
    void fail(const QString &message);
    void cancel();
    void remember(const QString &name);
    void moveFocusedWindowTo(int workspace);

    QString m_hyprctl;
    QString m_stateFile;
    QString m_keyboardLayout = "us";
    QProcess m_process;
    QTimer m_timeout;
    Callback m_callback;
    QString m_name;
    QString m_wantedName;
    int m_requestedWidth = 1920;
    int m_requestedHeight = 1080;
    int m_x = 0;
    int m_y = 0;
    int m_logicalWidth = 1920;
    int m_logicalHeight = 1080;
    int m_workspace = 0;
    int m_layoutX = 0;
    int m_layoutY = 0;
    int m_layoutWidth = 1920;
    int m_layoutHeight = 1080;
    bool m_starting = false;
    bool m_cancelled = false;
};
