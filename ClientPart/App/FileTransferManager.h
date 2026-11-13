#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include "AppState.h"
#include "DialogManager.h"
#include "FileCache.h"
#include "Handler.h"
#include "Router.h"

class FileTransferManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList uploads READ uploadsForQml NOTIFY uploadsChanged)
    Q_PROPERTY(bool online READ isOnline NOTIFY onlineChanged)

public:
    FileTransferManager(Router* router, Handler* handler, AppState* state, DialogManager* dialogs, FileCache* cache,
                        const QString& downloadDir = defaultDownloadDir(), const QString& mediaDir = defaultMediaDir(),
                        QObject* parent = nullptr);

    Q_INVOKABLE void sendFiles(qint64 dialogId, const QVariantList& urls, const QString& caption = {});
    Q_INVOKABLE int sendFile(qint64 dialogId, const QVariant& url, const QString& caption = {});
    Q_INVOKABLE int sendVoice(qint64 dialogId, const QString& path, int durationSec);
    Q_INVOKABLE void cancelUpload(int uploadId);
    Q_INVOKABLE void retryUpload(int uploadId);

    Q_INVOKABLE void download(qint64 fileId);
    Q_INVOKABLE QVariantMap fileState(qint64 fileId);
    Q_INVOKABLE bool openFile(qint64 fileId);
    Q_INVOKABLE bool saveFileAs(qint64 fileId, const QVariant& target);

    QVariantList uploadsForQml() const;
    bool isOnline() const;
    void setResponseTimeout(int ms);

    static QString defaultDownloadDir();
    static QString defaultMediaDir();
    static QString pathFromUrl(const QVariant& url);
    static QUrl urlForPath(const QString& path);
    static MessageType kindForMime(const QString& mime);

signals:
    void uploadsChanged();
    void onlineChanged();
    void fileStateChanged(qint64 fileId);
    void transferError(const QString& message);

private:
    enum class UploadState { Hashing, Queued, Initializing, AwaitingStatus, Uploading, Cancelling, Failed };

    struct Upload {
        int id = 0;
        qint64 dialogId = 0;
        QString path;
        QString name;
        QString mime;
        MessageType kind = MessageType::File;
        quint64 size = 0;
        QString sha256;
        QString caption;
        int durationSec = 0;
        qint64 fileId = 0;
        quint64 offset = 0;
        UploadState state = UploadState::Hashing;
        QString error;
    };

    struct Download {
        qint64 fileId = 0;
        QString filename;
        QString mime;
        int kind = 0;
        quint64 size = 0;
        QString sha256;
        QString localPath;
        quint64 offset = 0;
        bool active = false;
        QString error;
    };

    struct HashResult {
        bool ok = false;
        quint64 size = 0;
        QString sha256;
    };

    Router* router_;
    AppState* state_;
    DialogManager* dialogs_;
    FileCache* cache_;
    QString downloadDir_;
    QString mediaDir_;

    QList<Upload> uploads_;
    int activeUploadId_ = 0;
    int nextUploadId_ = 0;
    QHash<qint64, Download> downloads_;

    bool online_ = false;
    QTimer watchdog_;

    int enqueue(Upload upload);
    void onHashed(int uploadId, const HashResult& result);
    void pump();
    void startUpload(Upload& u);
    void sendNextChunk(Upload& u);
    void finishUpload(Upload& u);
    void failUpload(Upload& u, const QString& error);
    void removeUpload(int uploadId);
    Upload* findUpload(int uploadId);
    Upload* activeUpload();

    void onUploadInit(bool success, qint64 fileId, quint64 offset, const std::string& error);
    void onUploadStatus(bool success, qint64 fileId, quint64 offset, const std::string& status, const std::string& error);
    void onChunkAck(bool success, qint64 fileId, quint64 offset, bool completed, const std::string& error);
    void onDownloadChunk(bool success, const FileInfo& file, quint64 offset, const QByteArray& data, const std::string& error);

    void requestChunk(const Download& d);
    void failDownload(Download& d, const QString& error);
    bool finishDownload(Download& d);

    void setOnline(bool online);
    void onAuthenticated();
    void onDisconnected();
    void armWatchdog();
    void onWatchdog();

    QString targetDir(int kind) const;
    static QString partPath(const QString& path);
    static QString safeFileName(const QString& name, qint64 fileId);
    static QString uniquePath(const QString& dir, const QString& name);
    static HashResult hashFile(const QString& path);
    static QString humanError(const std::string& error);
    static QString kindName(MessageType kind);
};
