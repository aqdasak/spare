#include "webpage.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>

namespace {

QByteArray resource(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray fill(QByteArray page, const QHash<QString, QString> &values) {
    for (auto it = values.begin(); it != values.end(); ++it)
        page.replace("{{" + it.key().toUtf8() + "}}", it.value().toUtf8());
    return page;
}

QString colour(const QColor &color) {
    return color.name(QColor::HexRgb);
}

// The browser page speaks the language Omarchy picked, and reads right to left
// when that language does.
QString pageLanguage() {
    return QLocale().name().replace('_', '-');
}

QString pageDirection() {
    return QLocale().textDirection() == Qt::RightToLeft ? QStringLiteral("rtl") : QStringLiteral("ltr");
}

} // namespace

QByteArray WebPage::login(const QString &hostName, const QString &error, const Theme &theme) {
    QHash<QString, QString> values;
    values["title"] = tr("Spare");
    values["lang"] = pageLanguage();
    values["dir"] = pageDirection();
    values["hostname"] = hostName.toHtmlEscaped();
    values["password"] = tr("Password");
    values["connect"] = tr("Connect");
    values["hint"] = tr("Enter the password shown in Spare on the host.");
    values["error"] = error.isEmpty() ? QString()
                                      : QStringLiteral("<p class=\"error\">%1</p>").arg(error.toHtmlEscaped());
    values["accent"] = colour(theme.accent);
    values["accentForeground"] = colour(theme.accentForeground);
    values["background"] = colour(theme.background);
    values["foreground"] = colour(theme.foreground);
    return fill(resource(":/web/login.html"), values);
}

QByteArray WebPage::viewer(const QString &hostName, int width, int height, const Theme &theme) {
    QJsonObject text;
    text["live"] = tr("Live");
    text["waiting"] = tr("Waiting for the spare screen");
    text["keyboard"] = tr("Keyboard");
    text["fullscreen"] = tr("Fullscreen");
    text["stop"] = tr("Stop");

    // The page needs its size and labels before the stream connects, so they
    // travel as one JSON object rather than as separate placeholders.
    QJsonObject config;
    config["width"] = qMax(1, width);
    config["height"] = qMax(1, height);
    config["title"] = tr("Spare — %1").arg(hostName);
    config["text"] = text;

    QHash<QString, QString> values;
    values["title"] = tr("Spare — %1").arg(hostName).toHtmlEscaped();
    values["lang"] = pageLanguage();
    values["dir"] = pageDirection();
    values["config"] = QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact));
    values["accent"] = colour(theme.accent);
    values["accentForeground"] = colour(theme.accentForeground);
    return fill(resource(":/web/view.html"), values);
}

QByteArray WebPage::icon() {
    return resource(":/spare.svg");
}
