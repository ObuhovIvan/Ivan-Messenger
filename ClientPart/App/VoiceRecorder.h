#pragma once

#include <QAudioDevice>
#include <QAudioInput>
#include <QMediaCaptureSession>
#include <QMediaRecorder>
#include <QObject>
#include <QString>

class VoiceRecorder : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool recording READ isRecording NOTIFY recordingChanged)
    Q_PROPERTY(int durationMs READ durationMs NOTIFY durationChanged)

public:
    explicit VoiceRecorder(const QString& dir = defaultDir(), QObject* parent = nullptr);

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void cancel();

    bool isRecording() const;
    int durationMs() const;

    static QString defaultDir();

    static constexpr int MIN_DURATION_MS = 700;

signals:
    void recordingChanged();
    void durationChanged();
    void finished(const QString& path, int durationSec);
    void failed(const QString& message);

private:
    QString dir_;
    QMediaCaptureSession session_;
    QAudioInput* input_ = nullptr;
    QMediaRecorder recorder_;
    bool cancelled_ = false;
    bool recording_ = false;

    void startRecording();
    void onStopped();
};
