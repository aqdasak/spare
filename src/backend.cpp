#include "backend.h"

#include "framesource.h"
#include "headlessmonitor.h"
#include "remoteinput.h"
#include "streamserver.h"
#include "theme.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QClipboard>
#include <QNetworkInterface>
#include <QProcess>
#include <QRandomGenerator>
#include <QSettings>
#include <QSslCertificate>
#include <QSslKey>
#include <QStandardPaths>
#include <QSysInfo>

namespace {

QString randomPassword() {
    // No 0/o, 1/l/i: the password is read off one screen and typed on another.
    static const QString alphabet = QStringLiteral("abcdefghjkmnpqrstuvwxyz23456789");
    QString password;
    for (int i = 0; i < 8; ++i) {
        if (i == 4)
            password += '-';
        password += alphabet.at(QRandomGenerator::system()->bounded(alphabet.size()));
    }
    return password;
}

} // namespace

Backend::Backend(QObject *parent, Theme *theme, const QString &hyprctl, const QString &grim,
                 const QString &stateDirectory)
    : QObject(parent), m_theme(theme), m_hyprctl(hyprctl.isEmpty() ? QStringLiteral("hyprctl") : hyprctl),
      m_grim(grim.isEmpty() ? QStringLiteral("grim") : grim), m_password(randomPassword()) {
    m_hostName = QSysInfo::machineHostName();
    if (m_hostName.isEmpty())
        m_hostName = QStringLiteral("spare");
    m_address = findAddress();

    QString directory = stateDirectory;
    if (directory.isEmpty())
        directory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(directory);
    m_stateDirectory = directory;
    m_secure = QSettings(directory + "/state.ini", QSettings::IniFormat).value("https").toBool();

    m_server = new StreamServer(this);
    connect(m_server, &StreamServer::viewersChanged, this,
            [this] { updateViewers(m_server->viewers()); });
    connect(m_server, &StreamServer::pointerMoved, this, [this](double u, double v) {
        if (m_input)
            m_input->move(u, v);
    });
    connect(m_server, &StreamServer::pointerButton, this, [this](int button, bool pressed) {
        if (m_input)
            m_input->button(button, pressed);
    });
    connect(m_server, &StreamServer::pointerScrolled, this, [this](double steps) {
        if (m_input)
            m_input->scroll(steps);
    });
    connect(m_server, &StreamServer::keyEvent, this,
            [this](quint32 code, QChar character, bool pressed, quint32 modifiers) {
                if (m_input)
                    m_input->key(code, character, pressed, modifiers);
            });

    m_frames = new FrameSource(this);
    connect(m_frames, &FrameSource::frameReady, m_server, &StreamServer::broadcastFrame);
    connect(m_frames, &FrameSource::failed, this, [this](const QString &message) {
        setError(message);
        stop();
    });

    m_monitor = new HeadlessMonitor(m_hyprctl, directory + "/state.ini", this);
    connect(m_monitor, &HeadlessMonitor::started, this, &Backend::sessionStarted);
    connect(m_monitor, &HeadlessMonitor::failed, this, [this](const QString &message) {
        m_starting = false;
        m_running = false;
        emit startingChanged();
        emit runningChanged();
        resetSession();
        setError(message);
    });
    connect(m_monitor, &HeadlessMonitor::changed, this, [this] {});
    connect(m_monitor, &HeadlessMonitor::stopped, this, [this] {
        if (!m_running && !m_starting)
            emit runningChanged();
    });

    if (m_theme) {
        const auto applyTheme = [this] {
            if (!m_server || !m_theme)
                return;
            m_server->setTheme(m_theme->accent(), m_theme->accentForeground(), m_theme->background(),
                               m_theme->foreground());
        };
        connect(m_theme, &Theme::changed, this, applyTheme);
        applyTheme();
    }

    // An output left over from a crash is removed before the window opens.
    m_monitor->recover();
}

Backend::~Backend() {
    shutdown();
}

void Backend::shutdown() {
    if (m_shutdown)
        return;
    m_shutdown = true;
    m_running = false;
    m_starting = false;
    if (m_input) {
        m_input->stop();
        m_input = nullptr;
    }
    if (m_frames)
        m_frames->stop();
    if (m_server)
        m_server->close();
    if (m_monitor)
        m_monitor->stopNow();
}

QString Backend::findAddress() {
    QString best;
    int bestScore = -1;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &interface : interfaces) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack))
            continue;
        int score = interface.type() == QNetworkInterface::Wifi        ? 50
                    : interface.type() == QNetworkInterface::Ethernet  ? 40
                                                                       : 10;
        const QString name = interface.name().toLower();
        if (name.contains("wlan") || name.contains("wifi") || name.startsWith("wl"))
            score += 10;
        if (name.contains("docker") || name.contains("veth") || name.contains("virbr")
            || name.contains("br-") || name.contains("tun") || name.contains("wg"))
            score -= 30;
        for (const QNetworkAddressEntry &entry : interface.addressEntries()) {
            const QHostAddress address = entry.ip();
            if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback()
                || address.isLinkLocal())
                continue;
            if (score > bestScore) {
                bestScore = score;
                best = address.toString();
            }
        }
    }
    return best;
}

void Backend::setupServer() {
    m_server->setPassword(m_password);
    m_server->setHostName(m_hostName);
    for (quint16 port = 8210; port <= 8230; ++port) {
        if (m_server->listen(port)) {
            m_port = port;
            break;
        }
    }
    if (!m_server->isListening() && m_server->listen(0))
        m_port = m_server->port();
}

void Backend::start(int width, int height) {
    if (m_running || m_starting)
        return;
    setError({});
    m_starting = true;
    emit startingChanged();
    m_screenWidth = qMax(640, width);
    m_screenHeight = qMax(360, height);
    m_lastWidth = m_screenWidth;
    m_lastHeight = m_screenHeight;
    emit screenChanged();

    m_address = findAddress();
    emit addressChanged();
    // HTTPS needs a certificate first, and making one runs openssl: that must
    // not block the window, so the session continues from its callback.
    if (m_secure) {
        ensureCertificate([this](bool ok) {
            if (!m_starting)
                return;
            if (!ok) {
                m_starting = false;
                emit startingChanged();
                setError(tr("Could not create the certificate."));
                return;
            }
            beginSession(m_screenWidth, m_screenHeight);
        });
    } else {
        beginSession(m_screenWidth, m_screenHeight);
    }
}

void Backend::beginSession(int width, int height) {
    if (m_secure) {
        if (!loadCertificate()) {
            m_starting = false;
            emit startingChanged();
            setError(tr("Could not read the certificate."));
            return;
        }
        m_server->setSecure(true);
    } else {
        m_server->setSecure(false);
    }
    setupServer();
    if (!m_server->isListening()) {
        m_starting = false;
        emit startingChanged();
        setError(tr("Could not open a port for the browser."));
        return;
    }

    const QString host = m_address.isEmpty() ? QStringLiteral("localhost") : m_address;
    m_url = QStringLiteral("%1://%2:%3").arg(m_secure ? "https" : "http", host).arg(m_port);
    emit urlChanged();
    makeQr();
    m_server->setScreenSize(width, height);
    m_frames->configure(m_grim, {}, 24, 75, 0);
    m_monitor->start(width, height);
}

void Backend::ensureCertificate(const std::function<void(bool)> &done) {
    const QString certificate = m_stateDirectory + "/cert.pem";
    const QString key = m_stateDirectory + "/key.pem";
    const QString marker = m_stateDirectory + "/cert-address";
    QFile remembered(marker);
    if (QFile::exists(certificate) && QFile::exists(key) && remembered.open(QIODevice::ReadOnly)
        && QString::fromUtf8(remembered.readAll()).trimmed() == m_address) {
        done(true);
        return;
    }

    // The address is part of the certificate, so an address change starts over:
    // otherwise the browser warns about a name mismatch on top of the
    // self-signed warning.
    const QString ip = m_address.isEmpty() ? QStringLiteral("127.0.0.1") : m_address;
    const QStringList names{"IP:" + ip, "IP:127.0.0.1", "DNS:localhost", "DNS:" + m_hostName};
    auto *process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, certificate, key, marker, done](int code, QProcess::ExitStatus status) {
                process->deleteLater();
                if (code != 0 || status != QProcess::NormalExit) {
                    done(false);
                    return;
                }
                QFile::setPermissions(key, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                QFile file(marker);
                if (file.open(QIODevice::WriteOnly))
                    file.write(m_address.toUtf8());
                done(true);
            });
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError) {
        process->deleteLater();
        done(false);
    });
    process->start(QStringLiteral("openssl"),
                   {"req", "-x509", "-newkey", "rsa:2048", "-sha256", "-days", "3650", "-nodes",
                    "-subj", "/CN=spare", "-addext", "subjectAltName=" + names.join(','),
                    "-keyout", key, "-out", certificate});
}

bool Backend::loadCertificate() {
    QFile certificateFile(m_stateDirectory + "/cert.pem");
    QFile keyFile(m_stateDirectory + "/key.pem");
    if (!certificateFile.open(QIODevice::ReadOnly) || !keyFile.open(QIODevice::ReadOnly))
        return false;
    const QSslCertificate certificate(certificateFile.readAll(), QSsl::Pem);
    const QSslKey key(keyFile.readAll(), QSsl::Rsa, QSsl::Pem);
    if (certificate.isNull() || key.isNull())
        return false;
    m_server->setCertificate(certificate, key);
    return true;
}

void Backend::sessionStarted() {
    if (!m_starting) {
        m_monitor->stop();
        return;
    }
    m_starting = false;
    m_running = true;
    m_screenWidth = m_monitor->width();
    m_screenHeight = m_monitor->height();
    emit startingChanged();
    emit runningChanged();
    emit screenChanged();

    m_server->setScreenSize(m_screenWidth, m_screenHeight);
    if (m_theme)
        m_server->setTheme(m_theme->accent(), m_theme->accentForeground(), m_theme->background(),
                           m_theme->foreground());

    m_frames->configure(m_grim, m_monitor->name(), 24, 75, 0);
    m_frames->start();
    m_frames->setActive(m_viewers > 0);

    m_input = new RemoteInput(this);
    m_input->setGeometry(m_monitor->x(), m_monitor->y(), m_monitor->width(), m_monitor->height(),
                         m_monitor->layoutX(), m_monitor->layoutY(), m_monitor->layoutWidth(),
                         m_monitor->layoutHeight());
    m_input->setLayout(m_monitor->keyboardLayout());
    connect(m_input, &RemoteInput::failed, this, [this](const QString &message) { setError(message); });
    m_input->start();
}

void Backend::resetSession() {
    if (m_input) {
        m_input->stop();
        m_input->deleteLater();
        m_input = nullptr;
    }
    if (m_frames) {
        m_frames->setActive(false);
        m_frames->stop();
    }
    if (m_server)
        m_server->close();
    m_url.clear();
    m_qrSource.clear();
    emit urlChanged();
    emit qrSourceChanged();
    updateViewers(0);
}

void Backend::stop() {
    if (!m_running && !m_starting)
        return;
    m_running = false;
    m_starting = false;
    emit runningChanged();
    emit startingChanged();
    resetSession();
    m_monitor->stop();
}

void Backend::setPassword(const QString &password) {
    const QString trimmed = password.trimmed().left(64);
    if (trimmed.isEmpty() || trimmed == m_password)
        return;
    m_password = trimmed;
    emit passwordChanged();
    if (m_server)
        m_server->setPassword(trimmed);
}

void Backend::regeneratePassword() {
    setPassword(randomPassword());
}

void Backend::toggleScreen() {
    if (m_running)
        stop();
    else if (!m_starting)
        start(m_lastWidth, m_lastHeight);
}

void Backend::setInputAllowed(bool allowed) {
    if (m_inputAllowed == allowed)
        return;
    m_inputAllowed = allowed;
    if (m_server)
        m_server->setInputAllowed(allowed);
    emit inputAllowedChanged();
}

void Backend::setSecure(bool secure) {
    if (m_secure == secure)
        return;
    m_secure = secure;
    QSettings(m_stateDirectory + "/state.ini", QSettings::IniFormat).setValue("https", secure);
    emit secureChanged();
}

void Backend::sendFocusedWindow() {
    if (m_running)
        m_monitor->moveFocusedWindowHere();
}

void Backend::sendFocusedWindowToHost() {
    if (m_running)
        m_monitor->moveFocusedWindowToHost();
}

void Backend::copyToClipboard(const QString &text) const {
    if (auto *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void Backend::updateViewers(int viewers) {
    if (m_viewers == viewers)
        return;
    m_viewers = viewers;
    emit viewersChanged();
    if (m_frames && m_running)
        m_frames->setActive(viewers > 0);
}

void Backend::setError(const QString &error) {
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

void Backend::makeQr() {
    if (m_url.isEmpty()) {
        m_qrSource.clear();
        emit qrSourceChanged();
        return;
    }
    auto *process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process](int, QProcess::ExitStatus) {
                const QByteArray png = process->readAllStandardOutput();
                process->deleteLater();
                if (!png.isEmpty()) {
                    m_qrSource = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
                    emit qrSourceChanged();
                }
            });
    connect(process, &QProcess::errorOccurred, this, [process](QProcess::ProcessError) { process->deleteLater(); });
    process->start(QStringLiteral("qrencode"),
                   {"-t", "PNG", "-s", "6", "-m", "2", "-o", "-", m_url});
}
