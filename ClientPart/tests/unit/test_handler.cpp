#include <gtest/gtest.h>

#include <QSignalSpy>

#include "Handler.h"

namespace {

constexpr int64_t kTimestampMs = 1760968800123;

Message text(const int64_t id, const std::string& body) {
    Message m;
    m.id = id;
    m.dialog_id = 15;
    m.sender_id = 3;
    m.created_at_ms = kTimestampMs;
    m.payload = TextContent{.text = body};
    return m;
}

template <typename T>
T arg(const QSignalSpy& spy, const int index) {
    return spy.at(0).at(index).value<T>();
}

}

class ClientHandlerTest : public testing::Test {
protected:
    void receive(const std::string& packet) { handler_.handleMessage(packet); }

    Handler handler_;
};

TEST_F(ClientHandlerTest, LoginSuccess) {
    QSignalSpy ok(&handler_, &Handler::S_loginSuccess);
    QSignalSpy fail(&handler_, &Handler::S_loginFailed);

    receive(protocol::loginResponse(true, 7, "ivan", "conn", "sess"));

    ASSERT_EQ(ok.count(), 1);
    EXPECT_EQ(fail.count(), 0);
    EXPECT_EQ(arg<std::string>(ok, 0), "ivan");
    EXPECT_EQ(arg<int>(ok, 1), 7);
    EXPECT_EQ(arg<std::string>(ok, 2), "conn");
    EXPECT_EQ(arg<std::string>(ok, 3), "sess");
}

TEST_F(ClientHandlerTest, LoginFailureCarriesReason) {
    QSignalSpy ok(&handler_, &Handler::S_loginSuccess);
    QSignalSpy fail(&handler_, &Handler::S_loginFailed);

    receive(protocol::loginResponse(false, -1, "", "", "", "Invalid password"));

    EXPECT_EQ(ok.count(), 0);
    ASSERT_EQ(fail.count(), 1);
    EXPECT_EQ(arg<std::string>(fail, 0), "Invalid password");
}

TEST_F(ClientHandlerTest, RegisterSuccessAndFailure) {
    QSignalSpy ok(&handler_, &Handler::S_registerSuccess);
    QSignalSpy fail(&handler_, &Handler::S_registerFailed);

    receive(protocol::registerResponse(true, 8, "masha", "c", "s"));
    receive(protocol::registerResponse(false, -1, "", "", "", "Username is already taken"));

    ASSERT_EQ(ok.count(), 1);
    EXPECT_EQ(arg<int>(ok, 1), 8);
    ASSERT_EQ(fail.count(), 1);
    EXPECT_EQ(arg<std::string>(fail, 0), "Username is already taken");
}

TEST_F(ClientHandlerTest, IncomingMessage) {
    QSignalSpy spy(&handler_, &Handler::S_Message);

    receive(protocol::sendMessage(text(5'000'000'000, "Привет")));

    ASSERT_EQ(spy.count(), 1);
    const auto msg = arg<Message>(spy, 0);
    EXPECT_EQ(msg.id, 5'000'000'000);
    EXPECT_EQ(msg.dialog_id, 15);
    EXPECT_EQ(msg.sender_id, 3);
    EXPECT_EQ(msg.created_at_ms, kTimestampMs);
    EXPECT_EQ(std::get<TextContent>(msg.payload).text, "Привет");
}

TEST_F(ClientHandlerTest, SearchResults) {
    QSignalSpy spy(&handler_, &Handler::S_UserSearch);

    receive(protocol::searchUserResponse({{.username = "ivan", .user_id = 1}, {.username = "ivanova", .user_id = 2}}));

    ASSERT_EQ(spy.count(), 1);
    const auto users = arg<std::vector<User>>(spy, 0);
    ASSERT_EQ(users.size(), 2u);
    EXPECT_EQ(users[1].username, "ivanova");
    EXPECT_EQ(users[1].user_id, 2);
}

TEST_F(ClientHandlerTest, HistoryLoadedForDialog) {
    QSignalSpy spy(&handler_, &Handler::S_HistoryLoaded);

    receive(protocol::historyResponse(true, 15, {text(2, "b"), text(1, "a")}));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_EQ(arg<int64_t>(spy, 0), 15);
    const auto messages = arg<std::vector<Message>>(spy, 1);
    ASSERT_EQ(messages.size(), 2u);
    EXPECT_EQ(messages[0].id, 2);
}

TEST_F(ClientHandlerTest, FailedHistoryEmitsNothing) {
    QSignalSpy spy(&handler_, &Handler::S_HistoryLoaded);

    receive(protocol::historyResponse(false, 15, {}, "boom"));

    EXPECT_EQ(spy.count(), 0);
}

TEST_F(ClientHandlerTest, DialogsLoaded) {
    QSignalSpy spy(&handler_, &Handler::S_DialogsLoaded);
    MetaDialog_Client md;
    md.dialog_id = 15;
    md.peer_id = 3;
    md.username = "masha";
    md.last_msg_preview = "hi";
    md.last_msg_timestamp = kTimestampMs;

    receive(protocol::getDialogsResponse(true, {md}));

    ASSERT_EQ(spy.count(), 1);
    const auto dialogs = arg<std::vector<MetaDialog_Client>>(spy, 0);
    ASSERT_EQ(dialogs.size(), 1u);
    EXPECT_EQ(dialogs[0].dialog_id, 15);
    EXPECT_EQ(dialogs[0].username, "masha");
    EXPECT_EQ(dialogs[0].last_msg_timestamp, kTimestampMs);
}

TEST_F(ClientHandlerTest, EmptyDialogListIsReportedAsFailureByServer) {
    QSignalSpy spy(&handler_, &Handler::S_DialogsLoaded);

    receive(protocol::getDialogsResponse(false, {}));

    EXPECT_EQ(spy.count(), 0);
}

TEST_F(ClientHandlerTest, DialogOpened) {
    QSignalSpy spy(&handler_, &Handler::S_DialogOpened);

    receive(protocol::openDialogResponse(true, 15, {.username = "masha", .user_id = 3}, {text(1, "a")}));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<int64_t>(spy, 1), 15);
    EXPECT_EQ(arg<User>(spy, 2).username, "masha");
    EXPECT_EQ(arg<std::vector<Message>>(spy, 3).size(), 1u);
    EXPECT_EQ(arg<std::string>(spy, 4), "");
}

TEST_F(ClientHandlerTest, DialogOpenFailed) {
    QSignalSpy spy(&handler_, &Handler::S_DialogOpened);

    receive(protocol::openDialogResponse(false, 0, User{}, {}, "User not found"));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_FALSE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<std::string>(spy, 4), "User not found");
}

TEST_F(ClientHandlerTest, ResumeSessionReportsBothOutcomes) {
    QSignalSpy spy(&handler_, &Handler::S_ResumeSessionResponse);

    receive(protocol::resumeSessionResponse(true, "new-conn"));
    receive(protocol::resumeSessionResponse(false));

    ASSERT_EQ(spy.count(), 2);
    EXPECT_TRUE(spy.at(0).at(0).toBool());
    EXPECT_EQ(spy.at(0).at(1).value<std::string>(), "new-conn");
    EXPECT_FALSE(spy.at(1).at(0).toBool());
}

TEST_F(ClientHandlerTest, ResumeConnectionSignalsSuccessAndFailureSeparately) {
    QSignalSpy ok(&handler_, &Handler::S_ResumeConnectionSuccess);
    QSignalSpy failed(&handler_, &Handler::S_ResumeConnectionFailed);

    receive(protocol::resumeConnectionResponse(false));
    EXPECT_EQ(ok.count(), 0);
    EXPECT_EQ(failed.count(), 1);

    receive(protocol::resumeConnectionResponse(true));
    EXPECT_EQ(ok.count(), 1);
    EXPECT_EQ(failed.count(), 1);
}

TEST_F(ClientHandlerTest, ServerErrorDoesNotEmitBusinessSignals) {
    QSignalSpy login(&handler_, &Handler::S_loginFailed);
    QSignalSpy message(&handler_, &Handler::S_Message);

    receive(protocol::errorMessage("Not authenticated"));

    EXPECT_EQ(login.count(), 0);
    EXPECT_EQ(message.count(), 0);
}

TEST_F(ClientHandlerTest, MalformedPacketsAreIgnored) {
    QSignalSpy message(&handler_, &Handler::S_Message);

    for (const std::string packet : {"", "garbage", "{", "[]", R"({"type": "unknown"})",
                                     R"({"type": "sendMessage"})",
                                     R"({"type": "sendMessage", "data": {"type": 99, "payload": {}}})",
                                     R"({"type": "loginResponse", "success": "yes"})"})
        receive(packet);

    EXPECT_EQ(message.count(), 0);
}

TEST_F(ClientHandlerTest, FileUploadInitResponse) {
    QSignalSpy spy(&handler_, &Handler::S_FileUploadInit);

    receive(protocol::fileUploadInitResponse(true, 42, 262144));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<qint64>(spy, 1), 42);
    EXPECT_EQ(arg<quint64>(spy, 2), 262144u);
}

TEST_F(ClientHandlerTest, FileUploadInitFailureCarriesReason) {
    QSignalSpy spy(&handler_, &Handler::S_FileUploadInit);

    receive(protocol::fileUploadInitResponse(false, 0, 0, "File too large (max 100MB)"));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_FALSE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<std::string>(spy, 3), "File too large (max 100MB)");
}

TEST_F(ClientHandlerTest, FileUploadStatusResponse) {
    QSignalSpy spy(&handler_, &Handler::S_FileUploadStatus);

    receive(protocol::fileUploadStatusResponse(true, 42, 1000, "uploading"));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<qint64>(spy, 1), 42);
    EXPECT_EQ(arg<quint64>(spy, 2), 1000u);
    EXPECT_EQ(arg<std::string>(spy, 3), "uploading");
}

TEST_F(ClientHandlerTest, FileChunkAck) {
    QSignalSpy spy(&handler_, &Handler::S_FileChunkAck);

    receive(protocol::fileChunkAck(true, 42, 500, true));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<qint64>(spy, 1), 42);
    EXPECT_EQ(arg<quint64>(spy, 2), 500u);
    EXPECT_TRUE(arg<bool>(spy, 3));
}

TEST_F(ClientHandlerTest, FileChunkAckOffsetMismatch) {
    QSignalSpy spy(&handler_, &Handler::S_FileChunkAck);

    receive(protocol::fileChunkAck(false, 42, 300, false, "Offset mismatch"));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_FALSE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<quint64>(spy, 2), 300u);
    EXPECT_EQ(arg<std::string>(spy, 4), "Offset mismatch");
}

TEST_F(ClientHandlerTest, FileDownloadChunkIsDecoded) {
    QSignalSpy spy(&handler_, &Handler::S_FileDownloadChunk);
    const FileInfo info{.file_id = 42, .filename = "a.bin", .mime_type = "application/octet-stream",
                        .kind = MessageType::File, .size_bytes = 6, .sha256 = std::string(64, 'a')};

    receive(protocol::fileDownloadResponse(true, info, 2, std::string("\x00\x01\xFF", 3)));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(arg<bool>(spy, 0));
    const auto file = arg<FileInfo>(spy, 1);
    EXPECT_EQ(file.file_id, 42);
    EXPECT_EQ(file.filename, "a.bin");
    EXPECT_EQ(file.size_bytes, 6u);
    EXPECT_EQ(file.sha256, std::string(64, 'a'));
    EXPECT_EQ(arg<quint64>(spy, 2), 2u);
    EXPECT_EQ(arg<QByteArray>(spy, 3), QByteArray("\x00\x01\xFF", 3));
}

TEST_F(ClientHandlerTest, FileDownloadWithBrokenBase64IsReportedAsError) {
    QSignalSpy spy(&handler_, &Handler::S_FileDownloadChunk);

    receive(R"({"type":"fileDownloadResponse","success":true,"file_id":42,"offset":0,"data":"@@@"})");

    ASSERT_EQ(spy.count(), 1);
    EXPECT_FALSE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<std::string>(spy, 4), "Invalid base64 data");
}

TEST_F(ClientHandlerTest, FileDownloadFailure) {
    QSignalSpy spy(&handler_, &Handler::S_FileDownloadChunk);

    receive(protocol::fileDownloadResponse(false, FileInfo{.file_id = 9}, 0, "", "File not found"));

    ASSERT_EQ(spy.count(), 1);
    EXPECT_FALSE(arg<bool>(spy, 0));
    EXPECT_EQ(arg<FileInfo>(spy, 1).file_id, 9);
    EXPECT_EQ(arg<std::string>(spy, 4), "File not found");
}
