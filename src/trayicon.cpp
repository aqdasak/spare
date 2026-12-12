// The status bar icon: a StatusNotifierItem plus the D-Bus menu the bar shows
// when it is clicked. The bar (Quickshell on Omarchy) is the one that draws it;
// this file only publishes it.

#include "trayicon.h"

#include "backend.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusServiceWatcher>
#include <QHash>
#include <QIcon>
#include <QWindow>

namespace {

const QString kMenuPath = QStringLiteral("/MenuBar");
const QString kItemPath = QStringLiteral("/StatusNotifierItem");
const QString kWatcher = QStringLiteral("org.kde.StatusNotifierWatcher");

} // namespace

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuItem &item) {
    argument.beginStructure();
    argument << item.id << item.properties;
    argument.beginArray(qMetaTypeId<QDBusVariant>());
    for (const TrayMenuItem &child : item.children)
        argument << QDBusVariant(QVariant::fromValue(child));
    argument.endArray();
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuItem &item) {
    argument.beginStructure();
    argument >> item.id >> item.properties;
    argument.beginArray();
    while (!argument.atEnd()) {
        QDBusVariant child;
        argument >> child;
        item.children << child.variant().value<TrayMenuItem>();
    }
    argument.endArray();
    argument.endStructure();
    return argument;
}

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuProperties &entry) {
    argument.beginStructure();
    argument << entry.id << entry.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuProperties &entry) {
    argument.beginStructure();
    argument >> entry.id >> entry.properties;
    argument.endStructure();
    return argument;
}

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuPropertiesList &list) {
    argument.beginArray(qMetaTypeId<TrayMenuProperties>());
    for (const TrayMenuProperties &entry : list.entries)
        argument << entry;
    argument.endArray();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuPropertiesList &list) {
    argument.beginArray();
    while (!argument.atEnd()) {
        TrayMenuProperties entry;
        argument >> entry;
        list.entries.append(entry);
    }
    argument.endArray();
    return argument;
}

TrayMenu::TrayMenu(QObject *parent) : QObject(parent) {
    qDBusRegisterMetaType<TrayMenuItem>();
    qDBusRegisterMetaType<TrayMenuProperties>();
    qDBusRegisterMetaType<TrayMenuPropertiesList>();
    m_root.id = 0;
    m_root.properties.insert(QStringLiteral("children-display"), QStringLiteral("submenu"));
}

void TrayMenu::setActions(const QList<Action> &actions) {
    m_root = TrayMenuItem{};
    m_root.id = 0;
    m_root.properties.insert(QStringLiteral("children-display"), QStringLiteral("submenu"));
    m_runs.clear();
    int id = 1;
    for (const Action &action : actions) {
        TrayMenuItem item;
        item.id = id;
        if (action.separator) {
            item.properties.insert(QStringLiteral("type"), QStringLiteral("separator"));
        } else {
            item.properties.insert(QStringLiteral("label"), action.label);
            item.properties.insert(QStringLiteral("enabled"), action.enabled);
            item.properties.insert(QStringLiteral("visible"), true);
            if (action.enabled && action.run)
                m_runs.insert(id, action.run);
        }
        m_root.children.append(item);
        ++id;
    }
    ++m_revision;
    emit LayoutUpdated(m_revision, 0);
}

uint TrayMenu::GetLayout(uint parentId, int recursionDepth, const QStringList &propertyNames,
                        TrayMenuItem &layout) {
    return GetLayout(int(parentId), recursionDepth, propertyNames, layout);
}

uint TrayMenu::GetLayout(int parentId, int recursionDepth, const QStringList &propertyNames,
                        TrayMenuItem &layout) {
    Q_UNUSED(parentId);
    Q_UNUSED(propertyNames);
    layout = m_root;
    // The bar asks for as much of the tree as it wants to show at once.
    if (recursionDepth == 0) {
        layout.children.clear();
    } else if (recursionDepth > 0) {
        for (TrayMenuItem &child : layout.children)
            child.children.clear();
    }
    return m_revision;
}

TrayMenuPropertiesList TrayMenu::GetGroupProperties(const QList<int> &ids, const QStringList &propertyNames) {
    Q_UNUSED(propertyNames);
    TrayMenuPropertiesList entries;
    const auto add = [&entries](const TrayMenuItem &item) {
        entries.entries.append(TrayMenuProperties{item.id, item.properties});
    };
    if (ids.isEmpty() || ids.contains(m_root.id))
        add(m_root);
    for (const TrayMenuItem &child : std::as_const(m_root.children))
        if (ids.isEmpty() || ids.contains(child.id))
            add(child);
    return entries;
}

QDBusVariant TrayMenu::GetProperty(int id, const QString &name) {
    if (id == m_root.id)
        return QDBusVariant(m_root.properties.value(name));
    for (const TrayMenuItem &child : std::as_const(m_root.children))
        if (child.id == id)
            return QDBusVariant(child.properties.value(name));
    return QDBusVariant();
}

void TrayMenu::Event(int id, const QString &eventId, const QDBusVariant &data, uint timestamp) {
    Q_UNUSED(data);
    Q_UNUSED(timestamp);
    if (eventId == QStringLiteral("clicked")) {
        if (const auto run = m_runs.value(id))
            run();
    }
}

bool TrayMenu::AboutToShow(int id) {
    Q_UNUSED(id);
    return false;
}

QList<int> TrayMenu::AboutToShowGroup(const QList<int> &ids) {
    Q_UNUSED(ids);
    return {};
}

TrayIcon::TrayIcon(Backend *backend, QWindow *window, QObject *parent)
    : QObject(parent), m_backend(backend), m_window(window), m_menu(new TrayMenu(this)) {
    m_service = QStringLiteral("org.kde.StatusNotifierItem-%1-1").arg(QCoreApplication::applicationPid());
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.registerObject(kMenuPath, m_menu,
                           QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties
                               | QDBusConnection::ExportAllSignals);
        bus.registerObject(kItemPath, this,
                           QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties
                               | QDBusConnection::ExportAllSignals);
        if (bus.registerService(m_service)) {
            registerItem();
            // The bar may start after the app, so register again when its
            // watcher appears.
            auto *watcher = new QDBusServiceWatcher(kWatcher, bus, QDBusServiceWatcher::WatchForRegistration, this);
            connect(watcher, &QDBusServiceWatcher::serviceRegistered, this, &TrayIcon::registerItem);
        }
    }
    connect(m_backend, &Backend::runningChanged, this, &TrayIcon::rebuild);
    connect(m_backend, &Backend::startingChanged, this, &TrayIcon::rebuild);
    rebuild();
}

TrayIcon::~TrayIcon() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    bus.unregisterObject(kItemPath);
    bus.unregisterObject(kMenuPath);
    bus.unregisterService(m_service);
}

void TrayIcon::registerItem() {
    QDBusMessage call = QDBusMessage::createMethodCall(
        kWatcher, QStringLiteral("/StatusNotifierWatcher"), kWatcher, QStringLiteral("RegisterStatusNotifierItem"));
    call << m_service;
    QDBusConnection::sessionBus().call(call);
}

void TrayIcon::rebuild() {
    QList<TrayMenu::Action> actions;
    actions.append({tr("Show Spare"), true, false, [this] {
                        if (m_window) {
                            m_window->show();
                            m_window->requestActivate();
                        }
                    }});
    actions.append({QString(), true, true, {}});
    if (m_backend->running()) {
        actions.append({tr("Stop spare screen"), true, false, [this] { m_backend->stop(); }});
    } else {
        actions.append({tr("Start spare screen"), !m_backend->starting(), false,
                        [this] { m_backend->toggleScreen(); }});
    }
    actions.append({tr("Stop and quit"), true, false, [this] {
                        m_backend->stop();
                        // exit(), not quit(): quit() asks the window to close
                        // first, and Spare's close hides it instead.
                        QCoreApplication::exit(0);
                    }});
    actions.append({QString(), true, true, {}});
    actions.append({tr("Send last window to monitor 1"), m_backend->running(), false,
                    [this] { m_backend->sendFocusedWindowToHost(); }});
    actions.append({tr("Send last window to monitor 2"), m_backend->running(), false,
                    [this] { m_backend->sendFocusedWindow(); }});
    m_menu->setActions(actions);
}

void TrayIcon::Activate(int x, int y) {
    Q_UNUSED(x);
    Q_UNUSED(y);
    if (m_window) {
        m_window->show();
        m_window->requestActivate();
    }
}

void TrayIcon::SecondaryActivate(int x, int y) {
    Activate(x, y);
}

void TrayIcon::ContextMenu(int x, int y) {
    // The bar opens the Menu object's menu itself.
    Q_UNUSED(x);
    Q_UNUSED(y);
}

void TrayIcon::Scroll(int delta, const QString &orientation) {
    Q_UNUSED(delta);
    Q_UNUSED(orientation);
}
