#include "VoiceRecorder.h"
#include "Logging.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QPermissions>
#include <QStandardPaths>
#include <QUrl>

VoiceRecorder::VoiceRecorder(const QString& dir, QObject* parent) : QObject(parent), dir_(dir) {
    connect(&recorder_, &QMediaRecorder::recorderStateChanged, this, [this](const QMediaRecorder::RecorderState state) {
        const bool recording = state == QMediaRecorder::RecordingState;
        if (recording != recording_) {
            recording_ = recording;
            emit recordingChanged();
        }
        if (state == QMediaRecorder::StoppedState)
            onStopped();
    });

    connect(&recorder_, &QMediaRecorder::durationChanged, this, &VoiceRecorder::durationChanged);

    connect(&recorder_, &QMediaRecorder::errorOccurred, this, [this](QMediaRecorder::Error, const QString& message) {
        qCWarning(logFiles) << "Ошибка записи голосового сообщения:" << message;
        cancelled_ = true;
        emit failed(QStringLiteral("Не удалось записать голосовое: ") + message);
    });
}

QString VoiceRecorder::defaultDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/voice");
}

bool VoiceRecorder::isRecording() const {
    return recording_;
}

int VoiceRecorder::durationMs() const {
    return static_cast<int>(recorder_.duration());
}

void VoiceRecorder::start() {
    if (recording_)
        return;

#if QT_CONFIG(permissions)
    const QMicrophonePermission permission;
    switch (qApp->checkPermission(permission)) {
    case Qt::PermissionStatus::Undetermined:
        qApp->requestPermission(permission, this, [this](const QPermission& result) {
            if (result.status() == Qt::PermissionStatus::Granted)
                startRecording();
            else
                emit failed(QStringLiteral("Нет доступа к микрофону"));
        });
        return;
    case Qt::PermissionStatus::Denied:
        emit failed(QStringLiteral("Нет доступа к микрофону"));
        return;
    case Qt::PermissionStatus::Granted:
        break;
    }
#endif

    startRecording();
}

void VoiceRecorder::startRecording() {
    if (QMediaDevices::audioInputs().isEmpty()) {
        emit failed(QStringLiteral("Микрофон не найден"));
        return;
    }

    if (!input_) {
        input_ = new QAudioInput(QMediaDevices::defaultAudioInput(), this);
        session_.setAudioInput(input_);
        session_.setRecorder(&recorder_);
    }

    QDir().mkpath(dir_);
    const QString path = QDir(dir_).filePath(QStringLiteral("voice_%1.m4a").arg(QDateTime::currentMSecsSinceEpoch()));

    QMediaFormat format(QMediaFormat::Mpeg4Audio);
    format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    recorder_.setMediaFormat(format);
    recorder_.setQuality(QMediaRecorder::NormalQuality);
    recorder_.setAudioChannelCount(1);
    recorder_.setOutputLocation(QUrl::fromLocalFile(path));

    cancelled_ = false;
    qCInfo(logFiles) << "Начата запись голосового сообщения:" << path;
    recorder_.record();
}

void VoiceRecorder::stop() {
    if (!recording_)
        return;
    cancelled_ = false;
    recorder_.stop();
}

void VoiceRecorder::cancel() {
    if (!recording_)
        return;
    qCInfo(logFiles) << "Запись голосового сообщения отменена";
    cancelled_ = true;
    recorder_.stop();
}

void VoiceRecorder::onStopped() {
    const QString path = recorder_.actualLocation().toLocalFile();
    const qint64 duration = recorder_.duration();

    if (path.isEmpty())
        return;

    if (cancelled_ || duration < MIN_DURATION_MS) {
        QFile::remove(path);
        if (!cancelled_)
            emit failed(QStringLiteral("Слишком короткое голосовое сообщение"));
        return;
    }

    const int seconds = static_cast<int>((duration + 500) / 1000);
    qCInfo(logFiles) << "Голосовое сообщение записано:" << path << "длительность:" << seconds << "сек";
    emit finished(path, seconds < 1 ? 1 : seconds);
}
