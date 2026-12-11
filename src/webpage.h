#pragma once

#include <QByteArray>
#include <QColor>
#include <QObject>
#include <QString>

// The two pages a browser sees: the password door, and the screen itself.
// Their labels are translated like the window's, and the host's Omarchy
// colors are woven into the CSS so the pages look like the desktop.
class WebPage : public QObject {
    Q_OBJECT

public:
    struct Theme {
        QColor accent;
        QColor accentForeground;
        QColor background;
        QColor foreground;
    };

    static QByteArray login(const QString &hostName, const QString &error, const Theme &theme);
    static QByteArray viewer(const QString &hostName, int width, int height, const Theme &theme);
    static QByteArray icon();
};
