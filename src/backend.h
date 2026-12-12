#pragma once

#include <QObject>
#include <QString>

#include <functional>

class Theme;
class HeadlessMonitor;
class StreamServer;
class FrameSource;
class RemoteInput;

// The window's state: start a spare monitor, serve it, stop it, and hand the
// browser's input to the compositor. QML only shows this object and calls it.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool starting READ starting NOTIFY startingChanged)
    Q_PROPERTY(QString url READ url NOTIFY urlChanged)
    Q_PROPERTY(QString password READ password WRITE setPassword NOTIFY passwordChanged)
    Q_PROPERTY(int viewers READ viewers NOTIFY viewersChanged)
    Q_PROPERTY(int screenWidth READ screenWidth NOTIFY screenChanged)
    Q_PROPERTY(int screenHeight READ screenHeight NOTIFY screenChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString qrSource READ qrSource NOTIFY qrSourceChanged)
    Q_PROPERTY(QString hostName READ hostName CONSTANT)
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    Q_PROPERTY(bool inputAllowed READ inputAllowed WRITE setInputAllowed NOTIFY inputAllowedChanged)
    Q_PROPERTY(bool secure READ secure WRITE setSecure NOTIFY secureChanged)

public:
    explicit Backend(QObject *parent = nullptr, Theme *theme = nullptr, const QString &hyprctl = {},
                     const QString &grim = {}, const QString &stateDirectory = {});
    ~Backend() override;

    bool running() const { return m_running; }
    bool starting() const { return m_starting; }
    QString url() const { return m_url; }
    QString password() const { return m_password; }
    void setPassword(const QString &password);
    int viewers() const { return m_viewers; }
    int screenWidth() const { return m_screenWidth; }
    int screenHeight() const { return m_screenHeight; }
    QString error() const { return m_error; }
    QString qrSource() const { return m_qrSource; }
    QString hostName() const { return m_hostName; }
    QString address() const { return m_address; }
    bool inputAllowed() const { return m_inputAllowed; }
    void setInputAllowed(bool allowed);
    // HTTPS with a self-signed certificate, made on first use.
    bool secure() const { return m_secure; }
    void setSecure(bool secure);

    Q_INVOKABLE void start(int width, int height);
    Q_INVOKABLE void stop();
    // Starts at the last resolution, or stops what is running: what the tray
    // and the Space key do.
    Q_INVOKABLE void toggleScreen();
    Q_INVOKABLE void regeneratePassword();
    Q_INVOKABLE void sendFocusedWindow();
    Q_INVOKABLE void sendFocusedWindowToHost();
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    // Called once when the app quits, and by the destructor: no output or port
    // stays behind.
    void shutdown();

signals:
    void runningChanged();
    void startingChanged();
    void urlChanged();
    void passwordChanged();
    void viewersChanged();
    void screenChanged();
    void errorChanged();
    void qrSourceChanged();
    void addressChanged();
    void inputAllowedChanged();
    void secureChanged();

private:
    static QString findAddress();
    void beginSession(int width, int height);
    void ensureCertificate(const std::function<void(bool)> &done);
    bool loadCertificate();
    void setupServer();
    void sessionStarted();
    void resetSession();
    void setError(const QString &error);
    void makeQr();
    void updateViewers(int viewers);

    Theme *m_theme = nullptr;
    HeadlessMonitor *m_monitor = nullptr;
    StreamServer *m_server = nullptr;
    FrameSource *m_frames = nullptr;
    RemoteInput *m_input = nullptr;
    QString m_hyprctl;
    QString m_grim;
    QString m_stateDirectory;
    QString m_password;
    QString m_url;
    QString m_error;
    QString m_qrSource;
    QString m_hostName;
    QString m_address;
    int m_port = 0;
    int m_viewers = 0;
    int m_screenWidth = 1920;
    int m_screenHeight = 1080;
    int m_lastWidth = 1920;
    int m_lastHeight = 1080;
    bool m_running = false;
    bool m_starting = false;
    bool m_inputAllowed = true;
    bool m_secure = false;
    bool m_shutdown = false;
};
