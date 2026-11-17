#include "FileTransferManager.h"
#include "Logging.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QSet>
#include <QMimeDatabase>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {

constexpr int kDefaultResponseTimeoutMs = 30000;

int64_t nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

}

FileTransferManager::FileTransferManager(Router* router, Handler* handler, AppState* state, DialogManager* dialogs,
                                         FileCache* cache, const QString& downloadDir, const QString& mediaDir,
                                         QObject* parent)
    : QObject(parent), router_(router), state_(state), dialogs_(dialogs), cache_(cache),
      downloadDir_(downloadDir), mediaDir_(mediaDir) {
    qCDebug(logFiles) << "Инициализация FileTransferManager. Загрузки:" << downloadDir_ << "медиа:" << mediaDir_;

    watchdog_.setSingleShot(true);
    watchdog_.setInterval(kDefaultResponseTimeoutMs);
    connect(&watchdog_, &QTimer::timeout, this, &FileTransferManager::onWatchdog);

    connect(handler, &Handler::S_FileUploadInit, this, &FileTransferManager::onUploadInit);
    connect(handler, &Handler::S_FileUploadStatus, this, &FileTransferManager::onUploadStatus);
    connect(handler, &Handler::S_FileChunkAck, this, &FileTransferManager::onChunkAck);
    connect(handler, &Handler::S_FileDownloadChunk, this, &FileTransferManager::onDownloadChunk);

    connect(handler, &Handler::S_loginSuccess, this, [this] { onAuthenticated(); });
    connect(handler, &Handler::S_registerSuccess, this, [this] { onAuthenticated(); });
    connect(handler, &Handler::S_ResumeConnectionSuccess, this, [this] { onAuthenticated(); });
    connect(handler, &Handler::S_ResumeSessionResponse, this, [this](const bool success, const std::string&) {
        if (success)
            onAuthenticated();
    });

    connect(state_, &AppState::connectionStateChanged, this, [this](const ConnectionState status) {
        if (status != ConnectionState::Connected)
            onDisconnected();
    });
}

QString FileTransferManager::defaultDownloadDir() {
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (downloads.isEmpty())
        return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/downloads");
    return downloads + QStringLiteral("/Ivan Messenger");
}

QString FileTransferManager::defaultMediaDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/media");
}

QString FileTransferManager::pathFromUrl(const QVariant& url) {
    const QUrl u = url.metaType().id() == QMetaType::QUrl ? url.toUrl() : QUrl(url.toString());
    if (u.isLocalFile())
        return u.toLocalFile();
    if (u.scheme().isEmpty())
        return url.toString();
    return u.toString();
}

QUrl FileTransferManager::urlForPath(const QString& path) {
    if (path.startsWith(QStringLiteral("content:")))
        return QUrl(path);
    return QUrl::fromLocalFile(path);
}

MessageType FileTransferManager::kindForMime(const QString& mime) {
    static const QSet<QString> previewable = [] {
        QSet<QString> result;
        for (const auto& type : QImageReader::supportedMimeTypes()) {
            const QString name = QString::fromLatin1(type);
            if (name.startsWith(QStringLiteral("image/")) && name != QStringLiteral("image/svg+xml"))
                result.insert(name);
        }
        return result;
    }();
    return previewable.contains(mime) ? MessageType::Image : MessageType::File;
}

bool FileTransferManager::isOnline() const {
    return online_;
}

void FileTransferManager::setResponseTimeout(const int ms) {
    watchdog_.setInterval(ms);
}

void FileTransferManager::sendFiles(const qint64 dialogId, const QVariantList& urls, const QString& caption) {
    for (qsizetype i = 0; i < urls.size(); ++i)
        sendFile(dialogId, urls[i], i == 0 ? caption : QString());
}

int FileTransferManager::sendFile(const qint64 dialogId, const QVariant& url, const QString& caption) {
    const QString path = pathFromUrl(url);
    const QFileInfo info(path);

    Upload u;
    u.dialogId = dialogId;
    u.path = path;
    u.name = info.fileName();
    if (u.name.isEmpty())
        u.name = QStringLiteral("file");
    u.mime = QMimeDatabase().mimeTypeForFile(info).name();
    u.kind = kindForMime(u.mime);
    u.caption = caption.trimmed();
    u.size = static_cast<quint64>(std::max<qint64>(info.size(), 0));

    qCInfo(logFiles) << "Отправка файла в диалог" << dialogId << ":" << u.name << "MIME:" << u.mime << "размер:" << u.size;
    return enqueue(std::move(u));
}

int FileTransferManager::sendVoice(const qint64 dialogId, const QString& path, const int durationSec) {
    Upload u;
    u.dialogId = dialogId;
    u.path = path;
    u.name = QFileInfo(path).fileName();
    u.mime = QStringLiteral("audio/mp4");
    u.kind = MessageType::Voice;
    u.durationSec = std::max(durationSec, 1);
    u.size = static_cast<quint64>(std::max<qint64>(QFileInfo(path).size(), 0));

    qCInfo(logFiles) << "Отправка голосового сообщения в диалог" << dialogId << "длительность:" << u.durationSec << "сек";
    return enqueue(std::move(u));
}

int FileTransferManager::enqueue(Upload upload) {
    upload.id = ++nextUploadId_;
    upload.state = UploadState::Hashing;
    const int id = upload.id;
    const QString path = upload.path;
    const bool tooLarge = upload.size > protocol::FILE_MAX_SIZE;

    uploads_.append(std::move(upload));
    emit uploadsChanged();

    if (tooLarge) {
        failUpload(*findUpload(id), QStringLiteral("Файл больше 100 МБ"));
        return id;
    }

    auto* watcher = new QFutureWatcher<HashResult>(this);
    connect(watcher, &QFutureWatcher<HashResult>::finished, this, [this, watcher, id] {
        onHashed(id, watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([path] { return hashFile(path); }));
    return id;
}

FileTransferManager::HashResult FileTransferManager::hashFile(const QString& path) {
    HashResult result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return result;

    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer;
    while (!file.atEnd()) {
        buffer = file.read(1024 * 1024);
        if (buffer.isEmpty())
            break;
        hash.addData(buffer);
        result.size += static_cast<quint64>(buffer.size());
        if (result.size > protocol::FILE_MAX_SIZE)
            break;
    }

    result.ok = true;
    result.sha256 = QString::fromLatin1(hash.result().toHex());
    return result;
}

void FileTransferManager::onHashed(const int uploadId, const HashResult& result) {
    Upload* u = findUpload(uploadId);
    if (!u || u->state != UploadState::Hashing)
        return;

    if (!result.ok) {
        failUpload(*u, QStringLiteral("Не удалось прочитать файл"));
        return;
    }
    if (result.size == 0) {
        failUpload(*u, QStringLiteral("Файл пустой"));
        return;
    }
    if (result.size > protocol::FILE_MAX_SIZE) {
        failUpload(*u, QStringLiteral("Файл больше 100 МБ"));
        return;
    }

    u->size = result.size;
    u->sha256 = result.sha256;
    u->state = UploadState::Queued;
    qCDebug(logFiles) << "Хэш файла посчитан:" << u->name << u->sha256.left(12) << "...";
    emit uploadsChanged();
    pump();
}

FileTransferManager::Upload* FileTransferManager::findUpload(const int uploadId) {
    const auto it = std::find_if(uploads_.begin(), uploads_.end(), [uploadId](const Upload& u) { return u.id == uploadId; });
    return it == uploads_.end() ? nullptr : &*it;
}

FileTransferManager::Upload* FileTransferManager::activeUpload() {
    return activeUploadId_ == 0 ? nullptr : findUpload(activeUploadId_);
}

void FileTransferManager::pump() {
    if (!online_ || activeUploadId_ != 0)
        return;

    for (auto& u : uploads_) {
        if (u.state == UploadState::Queued) {
            activeUploadId_ = u.id;
            startUpload(u);
            return;
        }
    }

    if (downloads_.isEmpty())
        watchdog_.stop();
}

void FileTransferManager::startUpload(Upload& u) {
    if (u.fileId == 0) {
        u.state = UploadState::Initializing;
        router_->fileUploadInitRequest(u.dialogId, u.name.toStdString(), u.mime.toStdString(), u.kind, u.size,
                                       u.sha256.toStdString());
    } else {
        u.state = UploadState::AwaitingStatus;
        router_->fileUploadStatusRequest(u.fileId);
    }
    armWatchdog();
    emit uploadsChanged();
}

void FileTransferManager::sendNextChunk(Upload& u) {
    if (u.offset >= u.size) {
        u.state = UploadState::AwaitingStatus;
        router_->fileUploadStatusRequest(u.fileId);
        armWatchdog();
        return;
    }

    QFile file(u.path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(static_cast<qint64>(u.offset))) {
        failUpload(u, QStringLiteral("Не удалось прочитать файл"));
        return;
    }

    const quint64 length = std::min<quint64>(protocol::FILE_CHUNK_SIZE, u.size - u.offset);
    const QByteArray bytes = file.read(static_cast<qint64>(length));
    if (bytes.isEmpty()) {
        failUpload(u, QStringLiteral("Файл изменился во время отправки"));
        return;
    }

    u.state = UploadState::Uploading;
    router_->fileChunk(u.fileId, u.offset, std::string_view(bytes.constData(), static_cast<size_t>(bytes.size())));
    armWatchdog();
}

void FileTransferManager::onUploadInit(const bool success, const qint64 fileId, const quint64 offset, const std::string& error) {
    Upload* u = activeUpload();
    if (!u)
        return;

    if (u->state == UploadState::Cancelling) {
        removeUpload(u->id);
        return;
    }
    if (u->state != UploadState::Initializing)
        return;

    if (!success) {
        failUpload(*u, humanError(error));
        return;
    }

    u->fileId = fileId;
    u->offset = std::min(offset, u->size);
    qCInfo(logFiles) << "Загрузка начата. file_id:" << fileId << "offset:" << offset << "из" << u->size;
    emit uploadsChanged();
    sendNextChunk(*u);
}

void FileTransferManager::onUploadStatus(const bool success, const qint64 fileId, const quint64 offset,
                                         const std::string& status, const std::string& error) {
    Upload* u = activeUpload();
    if (!u || u->fileId != fileId)
        return;

    if (u->state == UploadState::Cancelling) {
        removeUpload(u->id);
        return;
    }
    if (u->state != UploadState::AwaitingStatus)
        return;

    if (!success || status == "failed") {
        qCWarning(logFiles) << "Загрузка" << fileId << "недоступна на сервере (" << QString::fromStdString(error)
                            << "). Начинаем заново";
        u->fileId = 0;
        u->offset = 0;
        startUpload(*u);
        return;
    }

    if (status == "complete") {
        finishUpload(*u);
        return;
    }

    qCInfo(logFiles) << "Продолжение загрузки. file_id:" << fileId << "offset:" << offset << "из" << u->size;
    u->offset = std::min(offset, u->size);
    emit uploadsChanged();
    sendNextChunk(*u);
}

void FileTransferManager::onChunkAck(const bool success, const qint64 fileId, const quint64 offset, const bool completed,
                                     const std::string& error) {
    Upload* u = activeUpload();
    if (!u || u->fileId != fileId)
        return;

    if (u->state == UploadState::Cancelling) {
        removeUpload(u->id);
        return;
    }
    if (u->state != UploadState::Uploading)
        return;

    if (success && completed) {
        u->offset = u->size;
        finishUpload(*u);
        return;
    }

    if (success || error == "Offset mismatch") {
        if (!success)
            qCInfo(logFiles) << "Сервер ожидает другой offset:" << offset << ". Продолжаем с него";
        u->offset = std::min(offset, u->size);
        emit uploadsChanged();
        sendNextChunk(*u);
        return;
    }

    if (error == "Upload already completed") {
        finishUpload(*u);
        return;
    }

    if (error == "Hash mismatch")
        u->fileId = 0;
    failUpload(*u, humanError(error));
}

void FileTransferManager::finishUpload(Upload& u) {
    Message msg;
    msg.dialog_id = static_cast<int>(u.dialogId);
    msg.sender_id = state_->getCurrentUserId();
    msg.type = u.kind;
    msg.created_at_ms = nowMs();

    if (u.kind == MessageType::Voice) {
        msg.payload = VoiceContent{.duration_sec = static_cast<uint32_t>(u.durationSec), .file_id = u.fileId, .size_bytes = u.size};
    } else {
        msg.payload = MediaContent{.caption = u.caption.toStdString(), .filename = u.name.toStdString(), .size_bytes = u.size,
                                   .file_id = u.fileId, .mime_type = u.mime.toStdString()};
    }

    qCInfo(logFiles) << "Файл загружен:" << u.name << "file_id:" << u.fileId << ". Отправка сообщения";

    CachedFile cached;
    cached.fileId = u.fileId;
    cached.filename = u.name;
    cached.mimeType = u.mime;
    cached.kind = static_cast<int>(u.kind);
    cached.sizeBytes = u.size;
    cached.sha256 = u.sha256;
    cached.localPath = u.path;
    cached.downloadedBytes = u.size;
    cached.completed = true;
    cache_->upsert(cached);

    const qint64 fileId = u.fileId;
    const qint64 dialogId = u.dialogId;
    const int uploadId = u.id;

    router_->sendMessage(msg);
    dialogs_->addMessage(dialogId, msg);
    removeUpload(uploadId);
    emit fileStateChanged(fileId);
}

void FileTransferManager::failUpload(Upload& u, const QString& error) {
    qCWarning(logFiles) << "Ошибка отправки файла" << u.name << ":" << error;
    u.state = UploadState::Failed;
    u.error = error;
    const QString name = u.name;
    if (activeUploadId_ == u.id)
        activeUploadId_ = 0;
    emit uploadsChanged();
    emit transferError(name + QStringLiteral(": ") + error);
    pump();
}

void FileTransferManager::removeUpload(const int uploadId) {
    uploads_.removeIf([uploadId](const Upload& u) { return u.id == uploadId; });
    if (activeUploadId_ == uploadId)
        activeUploadId_ = 0;
    emit uploadsChanged();
    pump();
}

void FileTransferManager::cancelUpload(const int uploadId) {
    Upload* u = findUpload(uploadId);
    if (!u)
        return;

    qCInfo(logFiles) << "Отмена отправки файла:" << u->name;

    const bool waitingForServer = online_ && activeUploadId_ == uploadId &&
        (u->state == UploadState::Initializing || u->state == UploadState::AwaitingStatus || u->state == UploadState::Uploading);
    if (waitingForServer) {
        u->state = UploadState::Cancelling;
        emit uploadsChanged();
        return;
    }
    removeUpload(uploadId);
}

void FileTransferManager::retryUpload(const int uploadId) {
    Upload* u = findUpload(uploadId);
    if (!u || u->state != UploadState::Failed)
        return;

    qCInfo(logFiles) << "Повторная отправка файла:" << u->name;
    u->error.clear();
    if (u->sha256.isEmpty()) {
        const Upload copy = *u;
        removeUpload(uploadId);
        Upload fresh = copy;
        fresh.fileId = 0;
        fresh.offset = 0;
        fresh.size = static_cast<quint64>(std::max<qint64>(QFileInfo(copy.path).size(), 0));
        enqueue(std::move(fresh));
        return;
    }
    u->state = UploadState::Queued;
    emit uploadsChanged();
    pump();
}

QString FileTransferManager::kindName(const MessageType kind) {
    switch (kind) {
    case MessageType::Image: return QStringLiteral("image");
    case MessageType::Voice: return QStringLiteral("voice");
    default: return QStringLiteral("file");
    }
}

QVariantList FileTransferManager::uploadsForQml() const {
    QVariantList result;
    for (const auto& u : uploads_) {
        QString state;
        switch (u.state) {
        case UploadState::Hashing: state = QStringLiteral("preparing"); break;
        case UploadState::Queued: state = QStringLiteral("queued"); break;
        case UploadState::Failed: state = QStringLiteral("failed"); break;
        case UploadState::Cancelling: state = QStringLiteral("cancelling"); break;
        default: state = QStringLiteral("uploading"); break;
        }

        QVariantMap m;
        m["uploadId"] = u.id;
        m["dialogId"] = u.dialogId;
        m["name"] = u.name;
        m["kind"] = kindName(u.kind);
        m["size"] = static_cast<double>(u.size);
        m["sent"] = static_cast<double>(u.offset);
        m["progress"] = u.size == 0 ? 0.0 : static_cast<double>(u.offset) / static_cast<double>(u.size);
        m["state"] = state;
        m["error"] = u.error;
        result.append(m);
    }
    return result;
}

void FileTransferManager::download(const qint64 fileId) {
    if (fileId <= 0)
        return;

    if (cache_->completedPath(fileId)) {
        emit fileStateChanged(fileId);
        return;
    }

    if (const auto it = downloads_.constFind(fileId); it != downloads_.constEnd() && it->active)
        return;

    Download d;
    d.fileId = fileId;
    d.active = true;

    if (const auto cached = cache_->get(fileId); cached && !cached->completed && !cached->localPath.isEmpty()) {
        const QFileInfo part(partPath(cached->localPath));
        if (part.exists() && static_cast<quint64>(part.size()) >= cached->downloadedBytes && cached->downloadedBytes < cached->sizeBytes) {
            d.filename = cached->filename;
            d.mime = cached->mimeType;
            d.kind = cached->kind;
            d.size = cached->sizeBytes;
            d.sha256 = cached->sha256;
            d.localPath = cached->localPath;
            d.offset = cached->downloadedBytes;
            qCInfo(logFiles) << "Докачка файла" << fileId << "с offset" << d.offset << "из" << d.size;
        }
    }

    qCInfo(logFiles) << "Скачивание файла" << fileId;
    downloads_.insert(fileId, d);
    emit fileStateChanged(fileId);

    if (online_)
        requestChunk(d);
}

void FileTransferManager::requestChunk(const Download& d) {
    router_->fileDownloadRequest(d.fileId, d.offset);
    armWatchdog();
}

QString FileTransferManager::targetDir(const int kind) const {
    return static_cast<MessageType>(kind) == MessageType::File ? downloadDir_ : mediaDir_;
}

QString FileTransferManager::partPath(const QString& path) {
    return path + QStringLiteral(".part");
}

QString FileTransferManager::safeFileName(const QString& name, const qint64 fileId) {
    QString result = QFileInfo(name).fileName();
    static const QString forbidden = QStringLiteral("<>:\"/\\|?*");
    for (auto& c : result) {
        if (c.unicode() < 0x20 || forbidden.contains(c))
            c = QLatin1Char('_');
    }
    result = result.trimmed();
    if (result.isEmpty() || result == QStringLiteral(".") || result == QStringLiteral(".."))
        result = QStringLiteral("file_%1").arg(fileId);
    return result;
}

QString FileTransferManager::uniquePath(const QString& dir, const QString& name) {
    const QFileInfo info(name);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QString() : QStringLiteral(".") + info.suffix();

    QString candidate = QDir(dir).filePath(name);
    for (int i = 1; QFileInfo::exists(candidate) || QFileInfo::exists(partPath(candidate)); ++i)
        candidate = QDir(dir).filePath(QStringLiteral("%1 (%2)%3").arg(base).arg(i).arg(suffix));
    return candidate;
}

void FileTransferManager::onDownloadChunk(const bool success, const FileInfo& file, const quint64 offset,
                                          const QByteArray& data, const std::string& error) {
    const auto it = downloads_.find(file.file_id);
    if (it == downloads_.end() || !it->active)
        return;
    Download& d = *it;

    if (!success) {
        failDownload(d, humanError(error));
        return;
    }
    if (offset != d.offset)
        return;

    const QString sha = QString::fromStdString(file.sha256);
    if (d.localPath.isEmpty() || d.size != file.size_bytes || d.sha256 != sha) {
        if (!d.localPath.isEmpty())
            QFile::remove(partPath(d.localPath));
        if (offset != 0) {
            qCInfo(logFiles) << "Файл" << d.fileId << "изменился на сервере. Скачивание с начала";
            d.localPath.clear();
            d.offset = 0;
            requestChunk(d);
            return;
        }

        d.filename = QString::fromStdString(file.filename);
        d.mime = QString::fromStdString(file.mime_type);
        d.kind = static_cast<int>(file.kind);
        d.size = file.size_bytes;
        d.sha256 = sha;

        const QString dir = targetDir(d.kind);
        QDir().mkpath(dir);
        d.localPath = uniquePath(dir, safeFileName(d.filename, d.fileId));

        CachedFile cached;
        cached.fileId = d.fileId;
        cached.filename = d.filename;
        cached.mimeType = d.mime;
        cached.kind = d.kind;
        cached.sizeBytes = d.size;
        cached.sha256 = d.sha256;
        cached.localPath = d.localPath;
        cache_->upsert(cached);
    }

    if (data.isEmpty() || d.offset + static_cast<quint64>(data.size()) > d.size) {
        failDownload(d, QStringLiteral("Сервер прислал некорректные данные"));
        return;
    }

    {
        QFile part(partPath(d.localPath));
        if (!part.open(QIODevice::ReadWrite) || !part.resize(static_cast<qint64>(d.offset)) ||
            !part.seek(static_cast<qint64>(d.offset)) || part.write(data) != data.size()) {
            failDownload(d, QStringLiteral("Не удалось записать файл на диск"));
            return;
        }
    }

    d.offset += static_cast<quint64>(data.size());
    cache_->updateProgress(d.fileId, d.offset);

    if (d.offset < d.size) {
        emit fileStateChanged(d.fileId);
        requestChunk(d);
        return;
    }

    const qint64 fileId = d.fileId;
    if (finishDownload(d)) {
        downloads_.remove(fileId);
        emit fileStateChanged(fileId);
    }
    if (downloads_.isEmpty() && activeUploadId_ == 0)
        watchdog_.stop();
}

bool FileTransferManager::finishDownload(Download& d) {
    const QString part = partPath(d.localPath);

    QFile file(part);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        failDownload(d, QStringLiteral("Не удалось прочитать скачанный файл"));
        return false;
    }
    file.close();

    if (QString::fromLatin1(hash.result().toHex()) != d.sha256) {
        qCWarning(logFiles) << "Хэш скачанного файла не совпал:" << d.fileId;
        QFile::remove(part);
        cache_->remove(d.fileId);
        d.localPath.clear();
        d.offset = 0;
        failDownload(d, QStringLiteral("Файл повреждён при передаче, скачайте заново"));
        return false;
    }

    if (QFileInfo::exists(d.localPath)) {
        d.localPath = uniquePath(QFileInfo(d.localPath).absolutePath(), QFileInfo(d.localPath).fileName());
    }
    if (!QFile::rename(part, d.localPath)) {
        failDownload(d, QStringLiteral("Не удалось сохранить файл"));
        return false;
    }

    CachedFile cached;
    cached.fileId = d.fileId;
    cached.filename = d.filename;
    cached.mimeType = d.mime;
    cached.kind = d.kind;
    cached.sizeBytes = d.size;
    cached.sha256 = d.sha256;
    cached.localPath = d.localPath;
    cached.downloadedBytes = d.size;
    cached.completed = true;
    cache_->upsert(cached);
    cache_->markCompleted(d.fileId);

    qCInfo(logFiles) << "Файл скачан и проверен:" << d.fileId << d.localPath;
    return true;
}

void FileTransferManager::failDownload(Download& d, const QString& error) {
    qCWarning(logFiles) << "Ошибка скачивания файла" << d.fileId << ":" << error;
    d.active = false;
    d.error = error;
    emit fileStateChanged(d.fileId);
    emit transferError(error);
}

QVariantMap FileTransferManager::fileState(const qint64 fileId) {
    QVariantMap m;
    m["state"] = QStringLiteral("none");
    m["progress"] = 0.0;
    m["url"] = QString();
    m["path"] = QString();
    m["error"] = QString();

    if (fileId <= 0)
        return m;

    if (const auto path = cache_->completedPath(fileId)) {
        m["state"] = QStringLiteral("ready");
        m["progress"] = 1.0;
        m["url"] = urlForPath(*path).toString();
        m["path"] = *path;
        return m;
    }

    if (const auto it = downloads_.constFind(fileId); it != downloads_.constEnd()) {
        if (it->active) {
            m["state"] = QStringLiteral("downloading");
            m["progress"] = it->size == 0 ? 0.0 : static_cast<double>(it->offset) / static_cast<double>(it->size);
        } else {
            m["state"] = QStringLiteral("error");
            m["error"] = it->error;
        }
        return m;
    }

    if (const auto cached = cache_->get(fileId); cached && cached->sizeBytes > 0)
        m["progress"] = static_cast<double>(cached->downloadedBytes) / static_cast<double>(cached->sizeBytes);
    return m;
}

bool FileTransferManager::openFile(const qint64 fileId) {
    const auto path = cache_->completedPath(fileId);
    if (!path) {
        download(fileId);
        return false;
    }
    qCInfo(logFiles) << "Открытие файла" << *path;
    return QDesktopServices::openUrl(urlForPath(*path));
}

bool FileTransferManager::saveFileAs(const qint64 fileId, const QVariant& target) {
    const auto path = cache_->completedPath(fileId);
    if (!path)
        return false;

    const QString targetPath = pathFromUrl(target);
    if (targetPath.isEmpty() || targetPath == *path)
        return false;

    QFile in(*path);
    QFile out(targetPath);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit transferError(QStringLiteral("Не удалось сохранить файл"));
        return false;
    }

    while (!in.atEnd()) {
        const QByteArray chunk = in.read(1024 * 1024);
        if (out.write(chunk) != chunk.size()) {
            emit transferError(QStringLiteral("Не удалось сохранить файл"));
            return false;
        }
    }

    qCInfo(logFiles) << "Файл" << fileId << "сохранён в" << targetPath;
    return true;
}

void FileTransferManager::setOnline(const bool online) {
    if (online_ == online)
        return;
    online_ = online;
    emit onlineChanged();
}

void FileTransferManager::onAuthenticated() {
    qCDebug(logFiles) << "Соединение авторизовано. Продолжение передачи файлов";
    setOnline(true);

    for (const auto& d : std::as_const(downloads_)) {
        if (d.active)
            requestChunk(d);
    }
    pump();
}

void FileTransferManager::onDisconnected() {
    if (!online_)
        return;

    qCInfo(logFiles) << "Соединение потеряно. Передача файлов приостановлена";
    setOnline(false);
    watchdog_.stop();

    if (Upload* u = activeUpload()) {
        activeUploadId_ = 0;
        if (u->state == UploadState::Cancelling)
            uploads_.removeIf([id = u->id](const Upload& x) { return x.id == id; });
        else
            u->state = UploadState::Queued;
    }
    emit uploadsChanged();
}

void FileTransferManager::armWatchdog() {
    watchdog_.start();
}

void FileTransferManager::onWatchdog() {
    if (!online_)
        return;

    qCWarning(logFiles) << "Сервер не ответил на запрос передачи файла вовремя. Повтор";

    if (Upload* u = activeUpload()) {
        if (u->state == UploadState::Cancelling) {
            removeUpload(u->id);
        } else if (u->fileId != 0) {
            u->state = UploadState::AwaitingStatus;
            router_->fileUploadStatusRequest(u->fileId);
            armWatchdog();
        } else {
            startUpload(*u);
        }
    }

    for (const auto& d : std::as_const(downloads_)) {
        if (d.active)
            requestChunk(d);
    }
}

QString FileTransferManager::humanError(const std::string& error) {
    static const QHash<QString, QString> messages = {
        {QStringLiteral("File too large (max 100MB)"), QStringLiteral("Файл больше 100 МБ")},
        {QStringLiteral("File is empty"), QStringLiteral("Файл пустой")},
        {QStringLiteral("Hash mismatch"), QStringLiteral("Файл повреждён при передаче")},
        {QStringLiteral("You are not a participant of this dialog"), QStringLiteral("Нет доступа к диалогу")},
        {QStringLiteral("File not found"), QStringLiteral("Файл не найден на сервере")},
        {QStringLiteral("Not authenticated"), QStringLiteral("Нет авторизации")},
        {QStringLiteral("Storage error"), QStringLiteral("Ошибка хранилища на сервере")},
        {QStringLiteral("Database error"), QStringLiteral("Ошибка базы данных на сервере")},
    };
    const QString key = QString::fromStdString(error);
    return messages.value(key, key.isEmpty() ? QStringLiteral("Неизвестная ошибка") : key);
}
