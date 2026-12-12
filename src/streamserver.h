#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>

class QTcpServer;
class QTcpSocket;

// The password door and the MJPEG stream, on plain HTTP so any browser can
// watch with nothing installed. It also carries the browser's mouse and
// keyboard to the window, which hands them to the virtual input device.
class StreamServer : public QObject {
    Q_OBJECT
    Q_PROPERTY(int viewers READ viewers NOTIFY viewersChanged)

public:
    explicit StreamServer(QObject *parent = nullptr);
    ~StreamServer() override;

    bool listen(quint16 port = 0);
    void close();
    bool isListening() const;
    quint16 port() const;
    int viewers() const { return m_clients.size(); }

    void setPassword(const QString &password);
    void setHostName(const QString &hostName);
    void setScreenSize(int width, int height);
    // Whether the browser's mouse and keyboard reach the host at all.
    void setInputAllowed(bool allowed);
    bool inputAllowed() const { return m_inputAllowed; }
    // TLS, with the certificate the host generated. A secure server needs a
    // certificate before listen().
    void setSecure(bool secure);
    bool secure() const { return m_secure; }
    void setCertificate(const QSslCertificate &certificate, const QSslKey &key);
    void setTheme(const QColor &accent, const QColor &accentForeground, const QColor &background,
                  const QColor &foreground);

public slots:
    void broadcastFrame(const QByteArray &jpeg);

signals:
    void pointerMoved(double u, double v);
    void pointerButton(int button, bool pressed);
    void pointerScrolled(double steps);
    void keyEvent(quint32 code, QChar character, bool pressed, quint32 modifiers);

    void viewersChanged();
    void failed(const QString &message);

private:
    struct Connection {
        QByteArray buffer;
        bool streaming = false;
        bool closeAfterWrite = false;
    };

    void accept();
    void read(QTcpSocket *socket);
    void handle(QTcpSocket *socket, const QByteArray &method, const QByteArray &target,
                const QHash<QByteArray, QByteArray> &headers, const QByteArray &body);
    void respond(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &type,
                 const QByteArray &body, const QList<QByteArray> &extraHeaders = {});
    void stream(QTcpSocket *socket);
    void writeFrame(QTcpSocket *socket, const QByteArray &jpeg);
    void drop(QTcpSocket *socket);
    bool authed(const QHash<QByteArray, QByteArray> &headers) const;
    void newToken();
    QString peer(QTcpSocket *socket) const;

    QTcpServer *m_server = nullptr;
    bool m_serverSecure = false;
    QHash<QTcpSocket *, Connection> m_connections;
    QSet<QTcpSocket *> m_clients;
    QByteArray m_lastFrame;
    QString m_password;
    QByteArray m_token;
    QString m_hostName;
    int m_width = 1920;
    int m_height = 1080;
    QColor m_accent = QColor("#FFD60A");
    QColor m_accentForeground = QColor("black");
    QColor m_background = QColor("#1d2021");
    QColor m_foreground = QColor("#ebdbb2");
    QHash<QString, int> m_failures;
    QHash<QString, qint64> m_blockedUntil;
    bool m_inputAllowed = true;
    bool m_secure = false;
    QSslCertificate m_certificate;
    QSslKey m_privateKey;
};
