#pragma once

#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QObject>
#include <QStringList>
#include <QVariantMap>

#include <functional>

class Backend;
class QWindow;

// One entry of a com.canonical.dbusmenu layout: (id, properties, children).
struct TrayMenuItem {
    int id = 0;
    QVariantMap properties;
    QList<TrayMenuItem> children;
};
Q_DECLARE_METATYPE(TrayMenuItem)

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuItem &item);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuItem &item);

// One entry of a GetGroupProperties reply: (id, properties).
struct TrayMenuProperties {
    int id = 0;
    QVariantMap properties;
};
Q_DECLARE_METATYPE(TrayMenuProperties)

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuProperties &entry);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuProperties &entry);

// A GetGroupProperties reply: an array of (id, properties).
struct TrayMenuPropertiesList {
    QList<TrayMenuProperties> entries;
};
Q_DECLARE_METATYPE(TrayMenuPropertiesList)

QDBusArgument &operator<<(QDBusArgument &argument, const TrayMenuPropertiesList &list);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayMenuPropertiesList &list);

// The menu the status bar shows for the tray icon, as com.canonical.dbusmenu:
// a tree of entries plus the Event call that runs the one clicked.
class TrayMenu : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "com.canonical.dbusmenu")
    Q_PROPERTY(uint Version READ version CONSTANT)
    Q_PROPERTY(QString TextDirection READ textDirection CONSTANT)
    Q_PROPERTY(QString Status READ status CONSTANT)
    Q_PROPERTY(QStringList IconThemePath READ iconThemePath CONSTANT)

public:
    struct Action {
        QString label;
        bool enabled = true;
        bool separator = false;
        std::function<void()> run;
    };

    explicit TrayMenu(QObject *parent = nullptr);

    void setActions(const QList<Action> &actions);

    uint version() const { return 3; }
    QString textDirection() const { return QStringLiteral("ltr"); }
    QString status() const { return QStringLiteral("normal"); }
    QStringList iconThemePath() const { return {}; }

public slots:
    // The spec says the parent id is a uint, but some clients (Quickshell's
    // DBusMenu, in the bar) send an int, and D-Bus matches the signature
    // exactly: both are exported.
    uint GetLayout(uint parentId, int recursionDepth, const QStringList &propertyNames, TrayMenuItem &layout);
    uint GetLayout(int parentId, int recursionDepth, const QStringList &propertyNames, TrayMenuItem &layout);
    TrayMenuPropertiesList GetGroupProperties(const QList<int> &ids, const QStringList &propertyNames);
    QDBusVariant GetProperty(int id, const QString &name);
    void Event(int id, const QString &eventId, const QDBusVariant &data, uint timestamp);
    bool AboutToShow(int id);
    QList<int> AboutToShowGroup(const QList<int> &ids);

signals:
    void LayoutUpdated(uint revision, int parent);

private:
    TrayMenuItem m_root;
    QHash<int, std::function<void()>> m_runs;
    uint m_revision = 1;
};

// The app's icon in the desktop's status bar, published as a
// StatusNotifierItem. Its actions mirror the window's: start or stop the
// spare screen, send a window to either monitor, or quit.
class TrayIcon : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Category READ category CONSTANT)
    Q_PROPERTY(QString Id READ id CONSTANT)
    Q_PROPERTY(QString Title READ title CONSTANT)
    Q_PROPERTY(QString Status READ status CONSTANT)
    Q_PROPERTY(QString IconName READ iconName CONSTANT)
    Q_PROPERTY(QDBusObjectPath Menu READ menuPath CONSTANT)
    Q_PROPERTY(bool ItemIsMenu READ itemIsMenu CONSTANT)

public:
    TrayIcon(Backend *backend, QWindow *window, QObject *parent = nullptr);
    ~TrayIcon() override;

    QString category() const { return QStringLiteral("ApplicationStatus"); }
    QString id() const { return QStringLiteral("spare"); }
    QString title() const { return QStringLiteral("Spare"); }
    QString status() const { return QStringLiteral("Active"); }
    QString iconName() const { return QStringLiteral("spare"); }
    QDBusObjectPath menuPath() const { return QDBusObjectPath(QStringLiteral("/MenuBar")); }
    bool itemIsMenu() const { return false; }

public slots:
    void Activate(int x, int y);
    void SecondaryActivate(int x, int y);
    void ContextMenu(int x, int y);
    void Scroll(int delta, const QString &orientation);

private:
    void registerItem();
    void rebuild();

    Backend *m_backend = nullptr;
    QWindow *m_window = nullptr;
    TrayMenu *m_menu = nullptr;
    QString m_service;
};
