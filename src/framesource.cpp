#include "framesource.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QImageWriter>
#include <QProcess>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

struct FrameSource::Private {
    FrameSource *q = nullptr;
    QString grim = "grim";
    QString output;
    int fps = 20;
    int quality = 75;
    int maxWidth = 0;

    std::thread thread;
    std::mutex mutex;
    std::condition_variable wake;
    std::atomic<bool> active{false};
    std::atomic<bool> stopping{false};
    std::atomic<bool> running{false};
    bool reported = false;

    QByteArray capture() {
        QProcess grimProcess;
        grimProcess.start(grim, {"-o", output, "-t", "ppm", "-"});
        if (!grimProcess.waitForStarted(2000))
            return {};
        if (!grimProcess.waitForFinished(3000)) {
            grimProcess.kill();
            grimProcess.waitForFinished(500);
            return {};
        }
        if (grimProcess.exitStatus() != QProcess::NormalExit || grimProcess.exitCode() != 0)
            return {};
        return grimProcess.readAllStandardOutput();
    }

    void run() {
        while (!stopping.load()) {
            if (!active.load()) {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait_for(lock, std::chrono::milliseconds(500),
                              [this] { return active.load() || stopping.load(); });
                continue;
            }

            QElapsedTimer clock;
            clock.start();

            const QByteArray ppm = capture();
            QImage frame;
            if (ppm.isEmpty() || !frame.loadFromData(ppm, "PPM")) {
                active.store(false);
                if (!reported) {
                    reported = true;
                    emit q->failed(FrameSource::tr("Could not capture the spare monitor with grim."));
                }
                continue;
            }
            if (maxWidth > 0 && frame.width() > maxWidth)
                frame = frame.scaledToWidth(maxWidth, Qt::SmoothTransformation);

            QByteArray jpeg;
            QBuffer buffer(&jpeg);
            buffer.open(QIODevice::WriteOnly);
            QImageWriter writer(&buffer, "jpeg");
            writer.setQuality(quality);
            if (writer.write(frame))
                emit q->frameReady(jpeg);

            const qint64 budget = 1000 / qMax(1, fps);
            const qint64 left = budget - clock.elapsed();
            if (left > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(left));
        }
    }
};

FrameSource::FrameSource(QObject *parent) : QObject(parent), d(new Private) {
    d->q = this;
}

FrameSource::~FrameSource() {
    stop();
}

void FrameSource::configure(const QString &grim, const QString &output, int fps, int quality, int maxWidth) {
    d->grim = grim;
    d->output = output;
    d->fps = qBound(1, fps, 60);
    d->quality = qBound(30, quality, 95);
    d->maxWidth = qMax(0, maxWidth);
}

void FrameSource::start() {
    if (d->running.exchange(true))
        return;
    d->stopping.store(false);
    d->thread = std::thread(&Private::run, d.get());
}

void FrameSource::stop() {
    if (!d->running.exchange(false))
        return;
    d->stopping.store(true);
    d->wake.notify_all();
    if (d->thread.joinable())
        d->thread.join();
}

void FrameSource::setActive(bool active) {
    d->active.store(active);
    d->wake.notify_all();
}

bool FrameSource::active() const {
    return d->active.load();
}
