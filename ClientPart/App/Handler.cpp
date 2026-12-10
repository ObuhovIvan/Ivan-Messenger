#include "Handler.h"
#include "Logging.h"

Handler::Handler() {
    qCDebug(logHandler) << "Инициализация Handler. Регистрация обработчиков сообщений";

    handlers_["loginResponse"] = [this] (const nlohmann::json& j) {
        onLoginResponse(j.at("success"), j.at("user_id"), j.at("username"), j.at("connectToken"), j.at("sessionToken"), j.value("error", ""));
    };

    handlers_["registerResponse"] = [this] (const nlohmann::json& j) {
        onRegisterResponse(j.at("success"), j.at("user_id"), j.at("username"), j.at("connectToken"), j.at("sessionToken"), j.value("error", ""));
    };

    handlers_["sendMessage"] = [this] (const nlohmann::json& j) {
        onSendMessage(j.at("data"));
    };

    handlers_["searchUserResponse"] = [this] (const nlohmann::json& j) {
        onSearchUserResponse(j.at("result"));
    };

    handlers_["error"] = [this] (const nlohmann::json& j) {
        onErrorMessage(j.at("message"));
    };

    handlers_["historyResponse"] = [this] (const nlohmann::json& j) {
        onHistoryResponse(j.at("success"), j.at("dialog_id"), j.at("messages"), j.value("error", ""));
    };

    handlers_["getDialogsResponse"] = [this] (const nlohmann::json& j) {
        onGetDialogsResponse(j.at("success"), j.at("dialogs"), j.value("error", ""));
    };

    handlers_["resumeConnectionResponse"] = [this] (const nlohmann::json& j) {
        onResumeConnectionResponse(j.at("success"));
    };

    handlers_["resumeSessionResponse"] = [this] (const nlohmann::json& j) {
        onResumeSessionResponse(j.at("success"), j.value("token", ""));
    };

    handlers_["openDialogResponse"] = [this](const nlohmann::json& j) {
        if (!j.value("success", false)) {
            onOpenDialogResponse(false, 0, User{}, {}, j.value("error", "Unknown error"));
            return;
        }
        onOpenDialogResponse(true, j.at("dialog_id").get<int64_t>(), j.at("peer").get<User>(), j.at("messages").get<std::vector<Message>>(), "");
    };

    handlers_["fileUploadInitResponse"] = [this](const nlohmann::json& j) {
        const bool success = j.at("success").get<bool>();
        const std::string error = j.value("error", "");
        if (!success)
            qCWarning(logFiles) << "Сервер отклонил загрузку файла:" << QString::fromStdString(error);
        emit S_FileUploadInit(success, j.value("file_id", int64_t{0}), j.value("offset", uint64_t{0}), error);
    };

    handlers_["fileUploadStatusResponse"] = [this](const nlohmann::json& j) {
        emit S_FileUploadStatus(j.at("success").get<bool>(), j.value("file_id", int64_t{0}), j.value("offset", uint64_t{0}),
                                j.value("status", ""), j.value("error", ""));
    };

    handlers_["fileChunkAck"] = [this](const nlohmann::json& j) {
        emit S_FileChunkAck(j.at("success").get<bool>(), j.value("file_id", int64_t{0}), j.value("offset", uint64_t{0}),
                            j.value("completed", false), j.value("error", ""));
    };

    handlers_["fileDownloadResponse"] = [this](const nlohmann::json& j) {
        onFileDownloadResponse(j);
    };
}

void Handler::handleMessage(std::string_view msg) {
    qCDebug(logHandler) << "Получено сырое сообщение, размер:" << msg.size() << "байт";

    try {
        auto j = nlohmann::json::parse(msg);
        std::string type = j.value("type", "unknown");

        qCDebug(logHandler) << "Успешно распарсен JSON. Тип сообщения:" << QString::fromStdString(type);

        if (handlers_.contains(type)) {
            handlers_[type](j);
        } else {
            qCWarning(logHandler) << "Неизвестный тип сообщения:" << QString::fromStdString(type);
        }
    } catch (const std::exception& e) {
        qCCritical(logHandler) << "Критическая ошибка парсинга JSON:" << e.what();
    }
}

//=============================================================================================

void Handler::onLoginResponse(const bool success, const int user_id, const std::string& login, const std::string& connectionToken, const std::string& sessionToken, const std::string& reason) {
    if (success) {
        qCInfo(logAuth) << "Ответ сервера: Успешный вход. userId=" << user_id << "login=" << QString::fromStdString(login);
        emit S_loginSuccess(login, user_id, connectionToken, sessionToken);
    } else {
        qCWarning(logAuth) << "Ответ сервера: Ошибка входа. Причина:" << QString::fromStdString(reason);
        emit S_loginFailed(reason);
    }
}

void Handler::onRegisterResponse(const bool success, const int user_id, const std::string& login, const std::string& connectionToken, const std::string& sessionToken, const std::string& reason) {
    if (success) {
        qCInfo(logAuth) << "Ответ сервера: Успешная регистрация. userId=" << user_id << "login=" << QString::fromStdString(login);
        emit S_registerSuccess(login, user_id, connectionToken, sessionToken);
    } else {
        qCWarning(logAuth) << "Ответ сервера: Ошибка регистрации. Причина:" << QString::fromStdString(reason);
        emit S_registerFailed(reason);
    }
}

void Handler::onSendMessage(const Message& msg) {
    qCDebug(logHandler) << "Получено сообщение от сервера. dialog_id=" << msg.dialog_id << "msg_id=" << msg.id;
    emit S_Message(msg);
}

void Handler::onSearchUserResponse(const std::vector<User>& users) {
    qCInfo(logDialog) << "Ответ сервера: Результаты поиска пользователей. Найдено:" << users.size();
    emit S_UserSearch(users);
}

void Handler::onErrorMessage(const std::string& text) {
    qCWarning(logHandler) << "Получено сообщение об ошибке от сервера:" << QString::fromStdString(text);
}

void Handler::onHistoryResponse(const bool success, const int64_t dialog_id, const std::vector<Message>& messages, const std::string& reason) {
    if(success) {
        qCInfo(logDialog) << "Ответ сервера: История диалога загружена. dialog_id=" << dialog_id << "сообщений:" << messages.size();
        emit S_HistoryLoaded(dialog_id, messages);
    } else {
        qCWarning(logDialog) << "Ответ сервера: Ошибка загрузки истории. dialog_id=" << dialog_id << "Причина:" << QString::fromStdString(reason);
        onErrorMessage(reason);
    }
}

void Handler::onGetDialogsResponse(const bool success, const std::vector<MetaDialog_Client>& dialogs, const std::string& reason) {
    if(success) {
        qCInfo(logDialog) << "Ответ сервера: Список диалогов загружен. Количество:" << dialogs.size();
        emit S_DialogsLoaded(dialogs);
    } else {
        qCWarning(logDialog) << "Ответ сервера: Ошибка загрузки списка диалогов. Причина:" << QString::fromStdString(reason);
        onErrorMessage(reason);
    }
}

void Handler::onResumeConnectionResponse(const bool success) {
    if(success) {
        qCInfo(logAuth) << "Ответ сервера: Соединение успешно восстановлено";
        emit S_ResumeConnectionSuccess();
    } else {
        qCWarning(logAuth) << "Ответ сервера: Отклонен запрос на восстановление соединения";
        emit S_ResumeConnectionFailed();
    }
}

void Handler::onResumeSessionResponse(const bool success, const std::string& token) {
    if (success) {
        qCInfo(logAuth) << "Ответ сервера: Сессия успешно восстановлена";
    } else {
        qCWarning(logAuth) << "Ответ сервера: Ошибка восстановления сессии";
    }
    emit S_ResumeSessionResponse(success, token);
}

void Handler::onOpenDialogResponse(bool success, int64_t dialog_id, const User& peer, const std::vector<Message>& messages, const std::string& error) {
    if (success) {
        emit S_DialogOpened(true, dialog_id, peer, messages, "");
    } else {
        emit S_DialogOpened(false, 0, User{}, {}, error);
    }
}

void Handler::onFileDownloadResponse(const nlohmann::json& j) {
    FileInfo file;
    file.file_id = j.value("file_id", int64_t{0});
    file.filename = j.value("filename", "");
    file.mime_type = j.value("mime_type", "");
    file.kind = static_cast<MessageType>(j.value("kind", static_cast<uint8_t>(MessageType::File)));
    file.size_bytes = j.value("size_bytes", uint64_t{0});
    file.sha256 = j.value("sha256", "");

    const uint64_t offset = j.value("offset", uint64_t{0});

    if (!j.at("success").get<bool>()) {
        const std::string error = j.value("error", "");
        qCWarning(logFiles) << "Ошибка скачивания файла" << file.file_id << ":" << QString::fromStdString(error);
        emit S_FileDownloadChunk(false, file, offset, {}, error);
        return;
    }

    const auto data = base64::decode(j.value("data", ""));
    if (!data) {
        qCWarning(logFiles) << "Некорректный base64 в чанке файла" << file.file_id;
        emit S_FileDownloadChunk(false, file, offset, {}, "Invalid base64 data");
        return;
    }

    qCDebug(logFiles) << "Получен чанк файла" << file.file_id << "offset:" << offset << "размер:" << data->size();
    emit S_FileDownloadChunk(true, file, offset, QByteArray(data->data(), static_cast<qsizetype>(data->size())), "");
}
