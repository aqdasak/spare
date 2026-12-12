#include "streamserver.h"

#include "keymap.h"
#include "webpage.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSslConfiguration>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

namespace {

constexpr int kMaxConnections = 64;
constexpr int kMaxHeader = 16 * 1024;
constexpr int kMaxBody = 64 * 1024;

bool same(const QByteArray &a, const QByteArray &b) {
    if (a.size() != b.size())
        return false;
    unsigned char difference = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        difference |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    return difference == 0;
}

QByteArray jsons(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

StreamServer::StreamServer(QObject *parent) : QObject(parent) {
    newToken();
}

StreamServer::~StreamServer() {
    close();
}

void StreamServer::newToken() {
    QByteArray token;
    for (int i = 0; i < 4; ++i)
        token += QByteArray::number(QRandomGenerator::system()->generate64(), 16).rightJustified(16, '0');
    m_token = token;
}

bool StreamServer::listen(quint16 port) {
    close();
    newToken();
    if (m_password.isEmpty())
        m_password = QStringLiteral("spare");
    // The socket type follows the mode, so a switch between HTTP and HTTPS
    // starts a fresh server.
    if (!m_server || m_serverSecure != m_secure) {
        if (m_server) {
            m_server->close();
            m_server->deleteLater();
        }
        if (m_secure) {
            auto *server = new QSslServer(this);
            QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
            configuration.setLocalCertificate(m_certificate);
            configuration.setPrivateKey(m_privateKey);
            // The viewer checks nothing either: the certificate is self-signed.
            configuration.setPeerVerifyMode(QSslSocket::VerifyNone);
            configuration.setProtocol(QSsl::TlsV1_2OrLater);
            server->setSslConfiguration(configuration);
            server->setHandshakeTimeout(5000);
            m_server = server;
        } else {
            m_server = new QTcpServer(this);
        }
        m_serverSecure = m_secure;
        // pendingConnectionAvailable, not newConnection: with TLS the socket is
        // only added to the queue once its handshake has finished, and
        // newConnection already fired for the raw TCP connection before that.
        connect(m_server, &QTcpServer::pendingConnectionAvailable, this, &StreamServer::accept);
    }
    return m_server->listen(QHostAddress::Any, port);
}

void StreamServer::close() {
    const bool hadViewers = !m_clients.isEmpty();
    for (QTcpSocket *socket : std::as_const(m_clients))
        socket->disconnectFromHost();
    m_clients.clear();
    for (QTcpSocket *socket : m_connections.keys()) {
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    m_connections.clear();
    if (m_server && m_server->isListening())
        m_server->close();
    m_lastFrame.clear();
    if (hadViewers)
        emit viewersChanged();
}

bool StreamServer::isListening() const {
    return m_server && m_server->isListening();
}

quint16 StreamServer::port() const {
    return m_server ? m_server->serverPort() : 0;
}

void StreamServer::setPassword(const QString &password) {
    m_password = password;
    newToken();
}

void StreamServer::setHostName(const QString &hostName) {
    m_hostName = hostName;
}

void StreamServer::setScreenSize(int width, int height) {
    m_width = qMax(1, width);
    m_height = qMax(1, height);
}

void StreamServer::setInputAllowed(bool allowed) {
    m_inputAllowed = allowed;
}

void StreamServer::setSecure(bool secure) {
    m_secure = secure;
}

void StreamServer::setCertificate(const QSslCertificate &certificate, const QSslKey &key) {
    m_certificate = certificate;
    m_privateKey = key;
}

void StreamServer::setTheme(const QColor &accent, const QColor &accentForeground, const QColor &background,
                            const QColor &foreground) {
    m_accent = accent;
    m_accentForeground = accentForeground;
    m_background = background;
    m_foreground = foreground;
}

void StreamServer::accept() {
    while (m_server->hasPendingConnections()) {
        QTcpSocket *socket = m_server->nextPendingConnection();
        if (m_connections.size() >= kMaxConnections) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        m_connections.insert(socket, Connection{});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { drop(socket); });
        // With TLS the handshake finishes and the first request can arrive
        // before this slot runs, so its readyRead is already past.
        if (socket->bytesAvailable() > 0)
            read(socket);
    }
}

void StreamServer::read(QTcpSocket *socket) {
    auto it = m_connections.find(socket);
    if (it == m_connections.end())
        return;
    Connection &connection = it.value();
    if (connection.streaming) {
        socket->readAll();
        return;
    }

    connection.buffer += socket->readAll();
    if (connection.buffer.size() > kMaxBody + kMaxHeader) {
        respond(socket, 413, "Payload Too Large", "text/plain", "Request too large\n");
        connection.buffer.clear();
        return;
    }

    while (true) {
        const int headerEnd = connection.buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        const QByteArray head = connection.buffer.left(headerEnd);
        QList<QByteArray> lines = head.split('\n');
        for (QByteArray &line : lines) {
            if (line.endsWith('\r'))
                line.chop(1);
        }
        const QList<QByteArray> requestLine = lines.takeFirst().split(' ');
        if (requestLine.size() < 2) {
            respond(socket, 400, "Bad Request", "text/plain", "Bad request\n");
            socket->disconnectFromHost();
            return;
        }
        QHash<QByteArray, QByteArray> headers;
        for (const QByteArray &line : std::as_const(lines)) {
            const int colon = line.indexOf(':');
            if (colon > 0)
                headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
        const int declared = headers.value("content-length").toInt();
        if (declared < 0 || declared > kMaxBody) {
            respond(socket, 413, "Payload Too Large", "text/plain", "Request too large\n");
            socket->disconnectFromHost();
            return;
        }
        if (connection.buffer.size() < headerEnd + 4 + declared)
            return;
        const QByteArray body = connection.buffer.mid(headerEnd + 4, declared);
        connection.buffer.remove(0, headerEnd + 4 + declared);

        handle(socket, requestLine.at(0), requestLine.at(1), headers, body);
        if (connection.streaming || connection.closeAfterWrite) {
            connection.buffer.clear();
            return;
        }
    }
}

void StreamServer::handle(QTcpSocket *socket, const QByteArray &method, const QByteArray &target,
                          const QHash<QByteArray, QByteArray> &headers, const QByteArray &body) {
    const QByteArray path = target.split('?').first();
    const WebPage::Theme theme{m_accent, m_accentForeground, m_background, m_foreground};

    if (method == "GET" && path == "/favicon.svg") {
        respond(socket, 200, "OK", "image/svg+xml", WebPage::icon());
        return;
    }
    if (method == "GET" && path == "/") {
        if (authed(headers))
            respond(socket, 303, "See Other", "text/plain", {}, {"Location: /view"});
        else
            respond(socket, 200, "OK", "text/html; charset=utf-8", WebPage::login(m_hostName, {}, theme));
        return;
    }
    if (method == "GET" && path == "/view") {
        if (!authed(headers)) {
            respond(socket, 303, "See Other", "text/plain", {}, {"Location: /"});
            return;
        }
        respond(socket, 200, "OK", "text/html; charset=utf-8",
                WebPage::viewer(m_hostName, m_width, m_height, theme));
        return;
    }
    if (method == "GET" && path == "/logout") {
        respond(socket, 303, "See Other", "text/plain", {},
                {"Location: /", "Set-Cookie: spare=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict"});
        return;
    }
    if (method == "POST" && path == "/login") {
        const QString ip = peer(socket);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        if (m_blockedUntil.value(ip, 0) > now) {
            respond(socket, 429, "Too Many Requests", "text/html; charset=utf-8",
                    WebPage::login(m_hostName, tr("Too many attempts. Wait a minute."), theme));
            return;
        }
        const QUrlQuery form(QString::fromUtf8(body));
        const QByteArray given = form.queryItemValue("password", QUrl::FullyDecoded).toUtf8();
        if (!m_password.isEmpty() && same(given, m_password.toUtf8())) {
            m_failures.remove(ip);
            respond(socket, 303, "See Other", "text/plain", {},
                    {"Location: /view",
                     "Set-Cookie: spare=" + m_token + "; Path=/; HttpOnly; SameSite=Strict"});
        } else {
            const int failures = m_failures.value(ip) + 1;
            if (failures >= 8) {
                m_failures.remove(ip);
                m_blockedUntil.insert(ip, now + 60);
            } else {
                m_failures.insert(ip, failures);
            }
            respond(socket, 401, "Unauthorized", "text/html; charset=utf-8",
                    WebPage::login(m_hostName, tr("Wrong password. Try again."), theme));
        }
        return;
    }
    if (path == "/api/info" || path == "/api/input" || path == "/stream") {
        if (!authed(headers)) {
            respond(socket, 401, "Unauthorized", "text/plain", "Password required\n");
            return;
        }
    }
    if (method == "GET" && path == "/api/info") {
        QJsonObject info;
        info["width"] = m_width;
        info["height"] = m_height;
        info["viewers"] = viewers();
        info["input"] = m_inputAllowed;
        respond(socket, 200, "OK", "application/json", jsons(info));
        return;
    }
    if (method == "POST" && path == "/api/input") {
        // The host can turn the browser's input off; the page hears the same
        // empty answer so it doesn't retry or complain.
        if (!m_inputAllowed) {
            respond(socket, 204, "No Content", "text/plain", {});
            return;
        }
        const QJsonObject event = QJsonDocument::fromJson(body).object();
        const QString type = event.value("t").toString();
        if (type == "m") {
            emit pointerMoved(qBound(0.0, event.value("x").toDouble(), 1.0),
                              qBound(0.0, event.value("y").toDouble(), 1.0));
        } else if (type == "b") {
            const int button = event.value("b").toInt();
            const int evdev = button == 0 ? 272 : button == 1 ? 274 : button == 2 ? 273 : 0;
            if (evdev != 0)
                emit pointerButton(evdev, event.value("p").toInt() != 0);
        } else if (type == "s") {
            emit pointerScrolled(event.value("d").toDouble());
        } else if (type == "k") {
            const quint32 code = KeyMap::evdev(event.value("c").toString());
            if (code != 0) {
                const QString typed = event.value("k").toString();
                emit keyEvent(code, typed.isEmpty() ? QChar() : typed.at(0), event.value("p").toInt() != 0,
                              static_cast<quint32>(event.value("m").toInt()));
            }
        }
        respond(socket, 204, "No Content", "text/plain", {});
        return;
    }
    if (method == "GET" && path == "/stream") {
        stream(socket);
        return;
    }
    if (path == "/" || path == "/view" || path == "/login" || path == "/api/info" || path == "/api/input"
        || path == "/stream" || path == "/logout") {
        respond(socket, 405, "Method Not Allowed", "text/plain", "Method not allowed\n");
        return;
    }
    respond(socket, 404, "Not Found", "text/plain", "Not found\n");
}

bool StreamServer::authed(const QHash<QByteArray, QByteArray> &headers) const {
    const QList<QByteArray> cookies = headers.value("cookie").split(';');
    for (const QByteArray &cookie : cookies) {
        const QByteArray trimmed = cookie.trimmed();
        if (trimmed.startsWith("spare="))
            return same(trimmed.mid(6), m_token);
    }
    return false;
}

void StreamServer::respond(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &type,
                           const QByteArray &body, const QList<QByteArray> &extraHeaders) {
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
    head += "Content-Type: " + type + "\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\n";
    head += "X-Content-Type-Options: nosniff\r\n";
    head += "Referrer-Policy: no-referrer\r\n";
    for (const QByteArray &header : extraHeaders)
        head += header + "\r\n";
    head += "Connection: keep-alive\r\n\r\n";
    socket->write(head);
    socket->write(body);
}

void StreamServer::stream(QTcpSocket *socket) {
    auto it = m_connections.find(socket);
    if (it == m_connections.end() || it.value().streaming)
        return;
    it.value().streaming = true;
    socket->write("HTTP/1.1 200 OK\r\n"
                  "Content-Type: multipart/x-mixed-replace; boundary=spareframe\r\n"
                  "Cache-Control: no-store\r\n"
                  "Connection: close\r\n"
                  "X-Content-Type-Options: nosniff\r\n\r\n");
    m_clients.insert(socket);
    emit viewersChanged();
    if (!m_lastFrame.isEmpty())
        writeFrame(socket, m_lastFrame);
}

void StreamServer::writeFrame(QTcpSocket *socket, const QByteArray &jpeg) {
    // A slow viewer loses frames instead of growing an unbounded backlog; one
    // that has stopped reading altogether is dropped.
    if (socket->bytesToWrite() > 32 * 1024 * 1024) {
        socket->abort();
        return;
    }
    if (socket->bytesToWrite() > 2 * 1024 * 1024)
        return;
    const QByteArray head = "--spareframe\r\nContent-Type: image/jpeg\r\nContent-Length: "
                            + QByteArray::number(jpeg.size()) + "\r\n\r\n";
    socket->write(head);
    socket->write(jpeg);
    socket->write("\r\n");
}

void StreamServer::broadcastFrame(const QByteArray &jpeg) {
    m_lastFrame = jpeg;
    for (QTcpSocket *socket : std::as_const(m_clients))
        writeFrame(socket, jpeg);
}

void StreamServer::drop(QTcpSocket *socket) {
    const bool wasViewer = m_clients.remove(socket) > 0;
    m_connections.remove(socket);
    socket->deleteLater();
    if (wasViewer)
        emit viewersChanged();
}

QString StreamServer::peer(QTcpSocket *socket) const {
    return socket->peerAddress().toString();
}
