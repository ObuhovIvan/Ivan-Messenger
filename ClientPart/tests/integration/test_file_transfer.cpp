#include <gtest/gtest.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "Appcontroller.h"
#include "FakeServer.h"
#include "FileTransferManager.h"

using nlohmann::json;

namespace {

constexpr int64_t kFileId = 5;
constexpr int64_t kDialogId = 15;
constexpr uint64_t kChunk = protocol::FILE_CHUNK_SIZE;

QByteArray randomBytes(const qsizetype size) {
    QByteArray bytes(size, Qt::Uninitialized);
    auto* gen = QRandomGenerator::global();
    for (auto& b : bytes)
        b = static_cast<char>(gen->bounded(256));
    return bytes;
}

std::string sha256(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
}

QByteArray decode(const json& packet) {
    const auto data = base64::decode(packet.at("data").get<std::string>());
    return data ? QByteArray(data->data(), static_cast<qsizetype>(data->size())) : QByteArray();
}

}

class FileTransferTest : public testing::Test {
protected:
    void SetUp() override {
        QSettings settings("IvanMessenger", "ClientConfig");
        settings.clear();
        settings.sync();

        ASSERT_TRUE(dir_.isValid());
        state_ = std::make_unique<AppState>();
        client_ = std::make_unique<TCPClient>("127.0.0.1", server_.port(), &router_);
        client_->setTrustedCertificates({FakeServer::certificate()});
        dialogs_ = std::make_unique<DialogManager>(&handler_, state_.get());
        controller_ = std::make_unique<AppController>(&router_, state_.get(), &handler_, client_.get(), dialogs_.get());
        cache_ = std::make_unique<FileCache>(dir_.filePath("cache.sqlite"));
        createManager();

        client_->onMessage = [this](const std::string& packet) { handler_.handleMessage(packet); };
        dialogs_->start();
    }

    void createManager() {
        files_.reset();
        files_ = std::make_unique<FileTransferManager>(&router_, &handler_, state_.get(), dialogs_.get(), cache_.get(),
                                                       downloadDir(), mediaDir());
    }

    QString downloadDir() const { return dir_.filePath("downloads"); }
    QString mediaDir() const { return dir_.filePath("media"); }

    void connectAndLogin() {
        client_->start();
        ASSERT_TRUE(server_.waitForClient());
        ASSERT_TRUE(QTest::qWaitFor([&] { return state_->getConnectionStatus() == ConnectionState::Connected; }, 5000));
        controller_->loginRequest("ivan", "secret1");
        ASSERT_TRUE(server_.waitForPacket("loginRequest"));
        server_.send(protocol::loginResponse(true, 7, "ivan", "conn-1", "sess-1"));
        ASSERT_TRUE(server_.waitForPacket("getDialogsRequest"));
        ASSERT_TRUE(QTest::qWaitFor([&] { return files_->isOnline(); }, 5000));
    }

    void reconnect() {
        server_.dropClient();
        ASSERT_TRUE(QTest::qWaitFor([&] { return !files_->isOnline(); }, 5000));
        ASSERT_TRUE(server_.waitForClient(10000));
        ASSERT_TRUE(server_.waitForPacket("resumeConnectionRequest", 5000));
        server_.send(protocol::resumeConnectionResponse(true));
    }

    QString writeFile(const QString& name, const QByteArray& bytes) {
        const QString path = dir_.filePath(name);
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(bytes);
        return path;
    }

    QByteArray uploadChunks(const uint64_t from, const uint64_t total, const bool lastCompletes = true) {
        QByteArray received;
        uint64_t offset = from;
        while (offset < total) {
            const auto chunk = server_.waitForPacket("fileChunk");
            EXPECT_TRUE(chunk.has_value());
            if (!chunk)
                break;
            EXPECT_EQ((*chunk)["file_id"], kFileId);
            EXPECT_EQ((*chunk)["offset"].get<uint64_t>(), offset);
            const QByteArray data = decode(*chunk);
            received += data;
            offset += static_cast<uint64_t>(data.size());
            server_.send(protocol::fileChunkAck(true, kFileId, offset, lastCompletes && offset == total));
        }
        return received;
    }

    void serveDownload(const FileInfo& info, const QByteArray& bytes, const uint64_t from = 0, const uint64_t until = UINT64_MAX) {
        uint64_t offset = from;
        while (offset < static_cast<uint64_t>(bytes.size()) && offset < until) {
            const auto request = server_.waitForPacket("fileDownloadRequest");
            ASSERT_TRUE(request.has_value());
            ASSERT_EQ((*request)["file_id"], info.file_id);
            ASSERT_EQ((*request)["offset"].get<uint64_t>(), offset);
            const QByteArray part = bytes.mid(static_cast<qsizetype>(offset), static_cast<qsizetype>(kChunk));
            server_.send(protocol::fileDownloadResponse(true, info, offset, std::string_view(part.constData(), part.size())));
            offset += static_cast<uint64_t>(part.size());
        }
    }

    QString stateOf(const int64_t fileId) {
        return files_->fileState(fileId)["state"].toString();
    }

    QTemporaryDir dir_;
    FakeServer server_;
    Router router_;
    Handler handler_;
    std::unique_ptr<AppState> state_;
    std::unique_ptr<TCPClient> client_;
    std::unique_ptr<DialogManager> dialogs_;
    std::unique_ptr<AppController> controller_;
    std::unique_ptr<FileCache> cache_;
    std::unique_ptr<FileTransferManager> files_;
};

TEST_F(FileTransferTest, UploadSendsFileInChunksThenMessage) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk * 2 + 1000);
    const QString path = writeFile("report.bin", bytes);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path), "  отчёт  ");

    const auto init = server_.waitForPacket("fileUploadInitRequest");
    ASSERT_TRUE(init.has_value());
    EXPECT_EQ((*init)["dialog_id"], kDialogId);
    EXPECT_EQ((*init)["filename"], "report.bin");
    EXPECT_EQ((*init)["size_bytes"].get<uint64_t>(), static_cast<uint64_t>(bytes.size()));
    EXPECT_EQ((*init)["sha256"], sha256(bytes));
    EXPECT_EQ((*init)["kind"].get<int>(), static_cast<int>(MessageType::File));

    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));
    EXPECT_EQ(uploadChunks(0, bytes.size()), bytes);

    const auto message = server_.waitForPacket("sendMessage");
    ASSERT_TRUE(message.has_value());
    const auto msg = (*message)["data"].get<Message>();
    EXPECT_EQ(msg.type, MessageType::File);
    EXPECT_EQ(msg.dialog_id, kDialogId);
    const auto& media = std::get<MediaContent>(msg.payload);
    EXPECT_EQ(media.file_id, kFileId);
    EXPECT_EQ(media.caption, "отчёт");
    EXPECT_EQ(media.filename, "report.bin");

    ASSERT_TRUE(QTest::qWaitFor([&] { return files_->uploadsForQml().isEmpty(); }, 5000));
    ASSERT_NE(dialogs_->getMessages(kDialogId), nullptr);
    EXPECT_EQ(dialogs_->getMessages(kDialogId)->size(), 1u);
    EXPECT_EQ(stateOf(kFileId), "ready");
}

TEST_F(FileTransferTest, ImagesAreSentAsImageKind) {
    connectAndLogin();
    QByteArray png = QByteArray::fromHex("89504e470d0a1a0a0000000d49484452");
    png += randomBytes(100);
    const QString path = writeFile("photo.png", png);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));

    const auto init = server_.waitForPacket("fileUploadInitRequest");
    ASSERT_TRUE(init.has_value());
    EXPECT_EQ((*init)["kind"].get<int>(), static_cast<int>(MessageType::Image));
    EXPECT_EQ((*init)["mime_type"], "image/png");
}

TEST_F(FileTransferTest, VoiceIsSentWithDuration) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(5000);
    const QString path = writeFile("voice.m4a", bytes);

    files_->sendVoice(kDialogId, path, 4);

    const auto init = server_.waitForPacket("fileUploadInitRequest");
    ASSERT_TRUE(init.has_value());
    EXPECT_EQ((*init)["kind"].get<int>(), static_cast<int>(MessageType::Voice));
    EXPECT_EQ((*init)["mime_type"], "audio/mp4");

    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));
    uploadChunks(0, bytes.size());

    const auto message = server_.waitForPacket("sendMessage");
    ASSERT_TRUE(message.has_value());
    const auto msg = (*message)["data"].get<Message>();
    EXPECT_EQ(msg.type, MessageType::Voice);
    EXPECT_EQ(std::get<VoiceContent>(msg.payload).duration_sec, 4u);
    EXPECT_EQ(std::get<VoiceContent>(msg.payload).file_id, kFileId);
}

TEST_F(FileTransferTest, UploadWaitsForAuthorization) {
    const QString path = writeFile("a.txt", "hello");
    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(QTest::qWaitFor([&] { return files_->uploadsForQml().value(0).toMap()["state"] == "queued"; }, 5000));

    connectAndLogin();

    EXPECT_TRUE(server_.waitForPacket("fileUploadInitRequest").has_value());
}

TEST_F(FileTransferTest, UploadResumesAfterReconnect) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk * 3);
    const QString path = writeFile("big.bin", bytes);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));

    const auto first = server_.waitForPacket("fileChunk");
    ASSERT_TRUE(first.has_value());
    server_.send(protocol::fileChunkAck(true, kFileId, kChunk, false));
    ASSERT_TRUE(server_.waitForPacket("fileChunk"));

    reconnect();

    const auto status = server_.waitForPacket("fileUploadStatusRequest");
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ((*status)["file_id"], kFileId);
    server_.send(protocol::fileUploadStatusResponse(true, kFileId, kChunk, "uploading"));

    const QByteArray rest = uploadChunks(kChunk, bytes.size());
    EXPECT_EQ(decode(*first) + rest, bytes);
    EXPECT_TRUE(server_.waitForPacket("sendMessage").has_value());
}

TEST_F(FileTransferTest, UploadRestartsWhenServerLostIt) {
    connectAndLogin();
    const QString path = writeFile("a.bin", randomBytes(1000));

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));
    ASSERT_TRUE(server_.waitForPacket("fileChunk"));

    reconnect();

    ASSERT_TRUE(server_.waitForPacket("fileUploadStatusRequest"));
    server_.send(protocol::fileUploadStatusResponse(false, kFileId, 0, "", "File not found"));
    EXPECT_TRUE(server_.waitForPacket("fileUploadInitRequest").has_value());
}

TEST_F(FileTransferTest, OffsetMismatchContinuesFromServerOffset) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk + 10);
    const QString path = writeFile("a.bin", bytes);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));
    ASSERT_TRUE(server_.waitForPacket("fileChunk"));

    server_.send(protocol::fileChunkAck(false, kFileId, kChunk, false, "Offset mismatch"));

    const auto chunk = server_.waitForPacket("fileChunk");
    ASSERT_TRUE(chunk.has_value());
    EXPECT_EQ((*chunk)["offset"].get<uint64_t>(), kChunk);
    EXPECT_EQ(decode(*chunk), bytes.mid(kChunk));
}

TEST_F(FileTransferTest, InitAlreadyUploadedPartSkipsIt) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk * 2);
    const QString path = writeFile("a.bin", bytes);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(true, kFileId, kChunk));

    EXPECT_EQ(uploadChunks(kChunk, bytes.size()), bytes.mid(kChunk));
}

TEST_F(FileTransferTest, RejectedUploadIsReportedAndCanBeRetried) {
    connectAndLogin();
    QSignalSpy errors(files_.get(), &FileTransferManager::transferError);
    const QString path = writeFile("a.bin", randomBytes(100));

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(false, 0, 0, "You are not a participant of this dialog"));

    ASSERT_TRUE(QTest::qWaitFor([&] { return errors.count() == 1; }, 5000));
    const auto upload = files_->uploadsForQml().value(0).toMap();
    EXPECT_EQ(upload["state"], "failed");
    EXPECT_EQ(upload["error"], "Нет доступа к диалогу");

    files_->retryUpload(upload["uploadId"].toInt());
    EXPECT_TRUE(server_.waitForPacket("fileUploadInitRequest").has_value());
}

TEST_F(FileTransferTest, HashMismatchFailsUpload) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(100);
    const QString path = writeFile("a.bin", bytes);

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));
    ASSERT_TRUE(server_.waitForPacket("fileChunk"));
    server_.send(protocol::fileChunkAck(false, kFileId, 100, false, "Hash mismatch"));

    ASSERT_TRUE(QTest::qWaitFor([&] { return files_->uploadsForQml().value(0).toMap()["state"] == "failed"; }, 5000));
    EXPECT_EQ(server_.takeTypes(0, 200), std::vector<std::string>{});
}

TEST_F(FileTransferTest, EmptyFileIsNotUploaded) {
    connectAndLogin();
    const QString path = writeFile("empty.txt", {});

    files_->sendFile(kDialogId, QUrl::fromLocalFile(path));

    ASSERT_TRUE(QTest::qWaitFor([&] { return files_->uploadsForQml().value(0).toMap()["state"] == "failed"; }, 5000));
    EXPECT_EQ(files_->uploadsForQml().value(0).toMap()["error"], "Файл пустой");
}

TEST_F(FileTransferTest, CancelledUploadIsDroppedAfterServerAnswers) {
    connectAndLogin();
    const QString first = writeFile("a.bin", randomBytes(100));
    const QString second = writeFile("b.bin", randomBytes(200));

    const int id = files_->sendFile(kDialogId, QUrl::fromLocalFile(first));
    ASSERT_TRUE(server_.waitForPacket("fileUploadInitRequest"));
    files_->sendFile(kDialogId, QUrl::fromLocalFile(second));
    ASSERT_TRUE(QTest::qWaitFor([&] { return files_->uploadsForQml().size() == 2 &&
                                             files_->uploadsForQml()[1].toMap()["state"] == "queued"; }, 5000));

    files_->cancelUpload(id);
    EXPECT_EQ(server_.takeTypes(0, 200), std::vector<std::string>{});

    server_.send(protocol::fileUploadInitResponse(true, kFileId, 0));

    const auto init = server_.waitForPacket("fileUploadInitRequest");
    ASSERT_TRUE(init.has_value());
    EXPECT_EQ((*init)["filename"], "b.bin");
    EXPECT_EQ(files_->uploadsForQml().size(), 1);
}

TEST_F(FileTransferTest, DownloadSavesVerifiedFile) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk + 500);
    const FileInfo info{.file_id = 42, .filename = "doc.pdf", .mime_type = "application/pdf", .kind = MessageType::File,
                        .size_bytes = static_cast<uint64_t>(bytes.size()), .sha256 = sha256(bytes)};

    files_->download(42);
    EXPECT_EQ(stateOf(42), "downloading");
    serveDownload(info, bytes);

    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "ready"; }, 5000));
    const QString path = files_->fileState(42)["path"].toString();
    EXPECT_EQ(path, QDir(downloadDir()).filePath("doc.pdf"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), bytes);
    EXPECT_FALSE(QFile::exists(path + ".part"));
    EXPECT_TRUE(cache_->get(42)->completed);
}

TEST_F(FileTransferTest, ImagesAreDownloadedToMediaDir) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(300);
    const FileInfo info{.file_id = 43, .filename = "../../photo.jpg", .mime_type = "image/jpeg", .kind = MessageType::Image,
                        .size_bytes = 300, .sha256 = sha256(bytes)};

    files_->download(43);
    serveDownload(info, bytes);

    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(43) == "ready"; }, 5000));
    EXPECT_EQ(files_->fileState(43)["path"].toString(), QDir(mediaDir()).filePath("photo.jpg"));
}

TEST_F(FileTransferTest, SameNameDoesNotOverwriteExistingFile) {
    connectAndLogin();
    QDir().mkpath(downloadDir());
    QFile existing(QDir(downloadDir()).filePath("doc.pdf"));
    ASSERT_TRUE(existing.open(QIODevice::WriteOnly));
    existing.write("old");
    existing.close();

    const QByteArray bytes = randomBytes(10);
    files_->download(44);
    serveDownload({.file_id = 44, .filename = "doc.pdf", .mime_type = "application/pdf", .kind = MessageType::File,
                   .size_bytes = 10, .sha256 = sha256(bytes)}, bytes);

    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(44) == "ready"; }, 5000));
    EXPECT_EQ(files_->fileState(44)["path"].toString(), QDir(downloadDir()).filePath("doc (1).pdf"));
}

TEST_F(FileTransferTest, DownloadWithWrongHashIsRejected) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(1000);
    files_->download(42);
    serveDownload({.file_id = 42, .filename = "doc.pdf", .mime_type = "application/pdf", .kind = MessageType::File,
                   .size_bytes = 1000, .sha256 = std::string(64, '0')}, bytes);

    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "error"; }, 5000));
    EXPECT_FALSE(QFile::exists(QDir(downloadDir()).filePath("doc.pdf")));
    EXPECT_FALSE(QFile::exists(QDir(downloadDir()).filePath("doc.pdf.part")));
    EXPECT_FALSE(cache_->get(42).has_value());
}

TEST_F(FileTransferTest, DownloadOfForeignFileReportsError) {
    connectAndLogin();
    QSignalSpy errors(files_.get(), &FileTransferManager::transferError);

    files_->download(42);
    ASSERT_TRUE(server_.waitForPacket("fileDownloadRequest"));
    server_.send(protocol::fileDownloadResponse(false, FileInfo{.file_id = 42}, 0, "", "File not found"));

    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "error"; }, 5000));
    EXPECT_EQ(files_->fileState(42)["error"], "Файл не найден на сервере");
    EXPECT_EQ(errors.count(), 1);
}

TEST_F(FileTransferTest, DownloadResumesAfterReconnect) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk * 2 + 7);
    const FileInfo info{.file_id = 42, .filename = "video.mp4", .mime_type = "video/mp4", .kind = MessageType::File,
                        .size_bytes = static_cast<uint64_t>(bytes.size()), .sha256 = sha256(bytes)};

    files_->download(42);
    serveDownload(info, bytes, 0, kChunk);
    ASSERT_TRUE(server_.waitForPacket("fileDownloadRequest"));

    reconnect();

    serveDownload(info, bytes, kChunk);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "ready"; }, 5000));
    QFile file(files_->fileState(42)["path"].toString());
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), bytes);
}

TEST_F(FileTransferTest, DownloadResumesAfterRestart) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(kChunk * 2);
    const FileInfo info{.file_id = 42, .filename = "a.zip", .mime_type = "application/zip", .kind = MessageType::File,
                        .size_bytes = static_cast<uint64_t>(bytes.size()), .sha256 = sha256(bytes)};

    files_->download(42);
    serveDownload(info, bytes, 0, kChunk);
    ASSERT_TRUE(server_.waitForPacket("fileDownloadRequest"));
    ASSERT_TRUE(QTest::qWaitFor([&] { return cache_->get(42) && cache_->get(42)->downloadedBytes == kChunk; }, 5000));

    createManager();
    reconnect();
    files_->download(42);

    serveDownload(info, bytes, kChunk);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "ready"; }, 5000));
    QFile file(files_->fileState(42)["path"].toString());
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), bytes);
}

TEST_F(FileTransferTest, SaveAsCopiesDownloadedFile) {
    connectAndLogin();
    const QByteArray bytes = randomBytes(100);
    files_->download(42);
    serveDownload({.file_id = 42, .filename = "a.txt", .mime_type = "text/plain", .kind = MessageType::File,
                   .size_bytes = 100, .sha256 = sha256(bytes)}, bytes);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stateOf(42) == "ready"; }, 5000));

    const QString target = dir_.filePath("copy.txt");
    ASSERT_TRUE(files_->saveFileAs(42, QUrl::fromLocalFile(target)));

    QFile file(target);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), bytes);
}

TEST(FileKindTest, OnlyDecodableImagesGetPreview) {
    EXPECT_EQ(FileTransferManager::kindForMime("image/png"), MessageType::Image);
    EXPECT_EQ(FileTransferManager::kindForMime("image/jpeg"), MessageType::Image);
    EXPECT_EQ(FileTransferManager::kindForMime("image/svg+xml"), MessageType::File);
    EXPECT_EQ(FileTransferManager::kindForMime("image/x-made-up"), MessageType::File);
    EXPECT_EQ(FileTransferManager::kindForMime("application/pdf"), MessageType::File);

    const bool webp = QImageReader::supportedMimeTypes().contains("image/webp");
    EXPECT_EQ(FileTransferManager::kindForMime("image/webp"), webp ? MessageType::Image : MessageType::File);
}
