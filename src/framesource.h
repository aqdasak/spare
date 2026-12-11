#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

// Grabs the spare monitor with grim and turns each frame into a JPEG, on a
// worker thread. Only runs while at least one browser is watching, so an idle
// spare screen costs nothing.
class FrameSource : public QObject {
    Q_OBJECT

public:
    explicit FrameSource(QObject *parent = nullptr);
    ~FrameSource() override;

    // grim and the output name; frames per second; JPEG quality (0 to 100);
    // largest width to send (0 keeps the monitor's own width).
    void configure(const QString &grim, const QString &output, int fps, int quality, int maxWidth);
    void start();
    void stop();
    void setActive(bool active);
    bool active() const;

signals:
    void frameReady(const QByteArray &jpeg);
    void failed(const QString &message);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
