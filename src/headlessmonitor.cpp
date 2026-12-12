#include "headlessmonitor.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>

#include <cmath>

namespace {

QList<QJsonObject> monitorsFrom(const QByteArray &json) {
    QList<QJsonObject> monitors;
    const QJsonDocument document = QJsonDocument::fromJson(json);
    for (const QJsonValue &value : document.array())
        monitors << value.toObject();
    return monitors;
}

QStringList namesFrom(const QList<QJsonObject> &monitors) {
    QStringList names;
    for (const QJsonObject &monitor : monitors)
        names << monitor.value("name").toString();
    return names;
}

} // namespace

HeadlessMonitor::HeadlessMonitor(const QString &hyprctl, const QString &stateFile, QObject *parent)
    : QObject(parent), m_hyprctl(hyprctl.isEmpty() ? QStringLiteral("hyprctl") : hyprctl),
      m_stateFile(stateFile) {
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(5000);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        // Killing ends the process, and `finished` reports the failure through
        // the waiting callback.
        if (m_process.state() != QProcess::NotRunning)
            m_process.kill();
    });
    connect(&m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
                m_timeout.stop();
                const QByteArray out = m_process.readAllStandardOutput();
                const QByteArray err = m_process.readAllStandardError();
                Callback callback = std::move(m_callback);
                m_callback = nullptr;
                if (!callback)
                    return;
                callback(code == 0 && status == QProcess::NormalExit, out, err);
            });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (m_process.state() != QProcess::NotRunning)
            return;
        m_timeout.stop();
        Callback callback = std::move(m_callback);
        m_callback = nullptr;
        if (callback)
            callback(false, {}, m_process.readAllStandardError());
        else
            fail(tr("hyprctl is not installed."));
    });
}

HeadlessMonitor::~HeadlessMonitor() {
    stopNow();
}

void HeadlessMonitor::run(const QStringList &arguments, Callback callback) {
    if (m_process.state() != QProcess::NotRunning) {
        if (callback)
            callback(false, {}, "busy");
        return;
    }
    m_callback = std::move(callback);
    m_process.setProgram(m_hyprctl);
    m_process.setArguments(arguments);
    m_timeout.start();
    m_process.start();
}

void HeadlessMonitor::start(int width, int height) {
    if (m_starting || active())
        return;
    m_starting = true;
    m_cancelled = false;
    m_requestedWidth = qMax(640, width);
    m_requestedHeight = qMax(360, height);

    run({"monitors", "-j"}, [this](bool ok, const QByteArray &before, const QByteArray &err) {
        if (!ok) {
            fail(tr("Could not ask Hyprland for its monitors: %1").arg(QString::fromUtf8(err).trimmed()));
            return;
        }
        if (m_cancelled) {
            cancel();
            return;
        }
        const QStringList existing = namesFrom(monitorsFrom(before));
        run({"output", "create", "headless"}, [this, existing](bool created, const QByteArray &, const QByteArray &err) {
            if (!created) {
                fail(tr("Could not create the spare monitor: %1").arg(QString::fromUtf8(err).trimmed()));
                return;
            }
            // Find the new output before honouring a cancel: once it exists, its
            // name is what lets stop() remove it again.
            run({"monitors", "-j"}, [this, existing](bool listed, const QByteArray &json, const QByteArray &err) {
                if (!listed) {
                    fail(tr("Could not find the new monitor: %1").arg(QString::fromUtf8(err).trimmed()));
                    return;
                }
                for (const QString &name : namesFrom(monitorsFrom(json))) {
                    if (!existing.contains(name) && name.startsWith("HEADLESS")) {
                        m_wantedName = name;
                        break;
                    }
                }
                if (m_wantedName.isEmpty()) {
                    fail(tr("Hyprland created a monitor but did not name it."));
                    return;
                }
                if (m_cancelled) {
                    cancel();
                    return;
                }
                applyPlacement();
            });
        });
    });
}

void HeadlessMonitor::applyPlacement() {
    // Hyprland 0.57 configures monitors with Lua; the keyword form silently
    // does nothing there (it prints "unknown request" and still exits 0), so
    // ask through eval first and keep keyword for older releases.
    const QString lua = QStringLiteral("hl.monitor({ output = \"%1\", mode = \"%2x%3@60\", position = \"auto\", scale = 1 })")
                            .arg(m_wantedName)
                            .arg(m_requestedWidth)
                            .arg(m_requestedHeight);
    const QString rule = QStringLiteral("%1,%2x%3@60,auto,1")
                             .arg(m_wantedName)
                             .arg(m_requestedWidth)
                             .arg(m_requestedHeight);
    const auto placed = [this](bool ok, const QByteArray &, const QByteArray &err) {
        if (!ok) {
            fail(tr("Could not place the spare monitor: %1").arg(QString::fromUtf8(err).trimmed()));
            return;
        }
        if (m_cancelled) {
            cancel();
            return;
        }
        run({"getoption", "input:kb_layout", "-j"}, [this](bool got, const QByteArray &json, const QByteArray &) {
            if (got) {
                const QString layout = QJsonDocument::fromJson(json).object().value("str").toString();
                if (!layout.isEmpty())
                    m_keyboardLayout = layout;
            }
            readMonitors();
        });
    };
    run({"eval", lua}, [this, rule, placed](bool ok, const QByteArray &out, const QByteArray &err) {
        if (ok)
            placed(true, out, err);
        else
            run({"keyword", "monitor", rule}, placed);
    });
}

void HeadlessMonitor::readMonitors() {
    run({"monitors", "-j"}, [this](bool ok, const QByteArray &json, const QByteArray &err) {
        if (!ok) {
            fail(tr("Could not read the monitors: %1").arg(QString::fromUtf8(err).trimmed()));
            return;
        }
        const QList<QJsonObject> monitors = monitorsFrom(json);
        bool found = false;
        m_layoutX = INT_MAX;
        m_layoutY = INT_MAX;
        int right = INT_MIN;
        int bottom = INT_MIN;
        for (const QJsonObject &monitor : monitors) {
            const double scale = monitor.value("scale").toDouble(1);
            const int width = qRound(monitor.value("width").toInt() / qMax(0.01, scale));
            const int height = qRound(monitor.value("height").toInt() / qMax(0.01, scale));
            const int x = monitor.value("x").toInt();
            const int y = monitor.value("y").toInt();
            m_layoutX = qMin(m_layoutX, x);
            m_layoutY = qMin(m_layoutY, y);
            right = qMax(right, x + width);
            bottom = qMax(bottom, y + height);
            if (monitor.value("name").toString() == m_wantedName) {
                m_name = m_wantedName;
                m_x = x;
                m_y = y;
                m_logicalWidth = width;
                m_logicalHeight = height;
                m_workspace = monitor.value("activeWorkspace").toObject().value("id").toInt();
                found = true;
            }
        }
        m_layoutWidth = qMax(1, right - m_layoutX);
        m_layoutHeight = qMax(1, bottom - m_layoutY);
        m_starting = false;
        if (!found) {
            m_name.clear();
            emit failed(tr("The spare monitor disappeared."));
            emit changed();
            return;
        }
        remember(m_name);
        emit started();
        emit changed();
    });
}

void HeadlessMonitor::stop() {
    if (m_starting) {
        m_cancelled = true;
        return;
    }
    if (!active())
        return;
    const QString name = m_name;
    m_name.clear();
    m_starting = false;
    run({"output", "remove", name}, [this](bool ok, const QByteArray &, const QByteArray &err) {
        if (ok) {
            remember({});
        } else {
            // Keep the name in the state file, so the next start can remove the
            // output that is still there.
            emit failed(tr("Could not remove the spare monitor: %1").arg(QString::fromUtf8(err).trimmed()));
        }
        emit stopped();
        emit changed();
    });
}

void HeadlessMonitor::stopNow() {
    if (!active())
        return;
    const QString name = m_name;
    m_name.clear();
    if (QProcess::execute(m_hyprctl, {"output", "remove", name}) == 0)
        remember({});
}

void HeadlessMonitor::moveFocusedWindowHere() {
    if (!active() || m_workspace <= 0)
        return;
    moveFocusedWindowTo(m_workspace);
}

void HeadlessMonitor::moveFocusedWindowToHost() {
    if (!active())
        return;
    run({"monitors", "-j"}, [this](bool ok, const QByteArray &json, const QByteArray &) {
        if (!ok)
            return;
        int workspace = 0;
        for (const QJsonObject &monitor : monitorsFrom(json)) {
            if (monitor.value("name").toString() == m_name)
                continue;
            workspace = monitor.value("activeWorkspace").toObject().value("id").toInt();
            if (workspace > 0)
                break;
        }
        if (workspace > 0)
            moveFocusedWindowTo(workspace);
    });
}

void HeadlessMonitor::moveFocusedWindowTo(int workspace) {
    // The user just pressed a key in Spare, so the window to move is the one
    // focused before it: the lowest focus history that isn't Spare itself.
    run({"clients", "-j"}, [this, workspace](bool ok, const QByteArray &json, const QByteArray &) {
        if (!ok)
            return;
        QString address;
        int best = INT_MAX;
        for (const QJsonValue &value : QJsonDocument::fromJson(json).array()) {
            const QJsonObject client = value.toObject();
            const int history = client.value("focusHistoryID").toInt(INT_MAX);
            if (client.value("class").toString() == QStringLiteral("spare") || history <= 0)
                continue;
            if (history < best) {
                best = history;
                address = client.value("address").toString();
            }
        }
        if (address.isEmpty())
            return;
        // Hyprland 0.57 dispatches Lua; older releases take the classic
        // argument. Try the current form first and fall back quietly.
        const QString lua = QStringLiteral("hl.dsp.window.move({ workspace = \"%1\", follow = false, window = \"address:%2\" })")
                                .arg(workspace)
                                .arg(address);
        run({"dispatch", lua}, [this, address, workspace](bool moved, const QByteArray &, const QByteArray &) {
            if (moved)
                return;
            const QString target = QString::number(workspace);
            run({"dispatch", "focuswindow", "address:" + address},
                [this, target](bool, const QByteArray &, const QByteArray &) {
                    run({"dispatch", "movetoworkspacesilent", target},
                        [](bool, const QByteArray &, const QByteArray &) {});
                });
        });
    });
}

void HeadlessMonitor::refresh() {
    if (!active() || m_starting)
        return;
    m_wantedName = m_name;
    readMonitors();
}

void HeadlessMonitor::recover() {
    const QString previous = QSettings(m_stateFile, QSettings::IniFormat).value("output").toString();
    if (previous.isEmpty())
        return;
    run({"monitors", "-j"}, [this, previous](bool ok, const QByteArray &json, const QByteArray &) {
        if (!ok)
            return;
        if (!namesFrom(monitorsFrom(json)).contains(previous)) {
            remember({});
            return;
        }
        run({"output", "remove", previous}, [this](bool ok, const QByteArray &, const QByteArray &) {
            if (ok)
                remember({});
        });
    });
}

void HeadlessMonitor::remember(const QString &name) {
    if (m_stateFile.isEmpty())
        return;
    QSettings settings(m_stateFile, QSettings::IniFormat);
    if (name.isEmpty())
        settings.remove("output");
    else
        settings.setValue("output", name);
}

void HeadlessMonitor::fail(const QString &message) {
    const bool wasStarting = m_starting;
    // A monitor may already exist even though the rest of the setup failed.
    const QString orphan = m_name.isEmpty() ? m_wantedName : m_name;
    m_starting = false;
    m_name.clear();
    m_wantedName.clear();
    emit failed(message);
    emit changed();
    if (wasStarting)
        emit stopped();
    // Forget the output only once it is really gone, so a failed removal is
    // retried at the next start.
    if (orphan.isEmpty() || QProcess::execute(m_hyprctl, {"output", "remove", orphan}) == 0)
        remember({});
}

void HeadlessMonitor::cancel() {
    m_starting = false;
    if (!m_wantedName.isEmpty())
        run({"output", "remove", m_wantedName}, [this](bool, const QByteArray &, const QByteArray &) {
            m_wantedName.clear();
            emit stopped();
            emit changed();
        });
    else {
        emit stopped();
        emit changed();
    }
}
