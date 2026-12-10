import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: panel

    property var dialogId: 0
    readonly property var items: fileTransfer.uploads.filter(u => u.dialogId === panel.dialogId)

    function formatSize(bytes) {
        if (bytes < 1024)
            return bytes + " Б";
        if (bytes < 1024 * 1024)
            return (bytes / 1024).toFixed(1) + " КБ";
        return (bytes / 1024 / 1024).toFixed(1) + " МБ";
    }

    function statusText(u) {
        switch (u.state) {
        case "preparing":
            return "Подготовка…";
        case "queued":
            return fileTransfer.online ? "В очереди" : "Ожидание сети…";
        case "failed":
            return u.error;
        case "cancelling":
            return "Отмена…";
        default:
            return formatSize(u.sent) + " из " + formatSize(u.size) + " · " + Math.round(u.progress * 100) + "%";
        }
    }

    visible: items.length > 0
    implicitHeight: column.implicitHeight + 12
    color: "#202023"

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 6
        anchors.leftMargin: 12
        anchors.rightMargin: 8
        spacing: 4

        Repeater {
            model: panel.items

            delegate: RowLayout {
                id: row
                required property var modelData

                Layout.fillWidth: true
                spacing: 10

                Icon {
                    glyph: row.modelData.kind === "image" ? "🖼" : (row.modelData.kind === "voice" ? "🎤" : "📄")
                    color: "#A1A1AA"
                    size: 20
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Text {
                            Layout.fillWidth: true
                            text: row.modelData.name
                            textFormat: Text.PlainText
                            color: "#E4E4E7"
                            font.pixelSize: 13
                            elide: Text.ElideMiddle
                        }
                        Text {
                            text: panel.statusText(row.modelData)
                            color: row.modelData.state === "failed" ? "#FCA5A5" : "#A1A1AA"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            Layout.maximumWidth: 220
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 3
                        radius: 2
                        color: "#3F3F46"

                        Rectangle {
                            width: parent.width * row.modelData.progress
                            height: parent.height
                            radius: 2
                            color: row.modelData.state === "failed" ? "#EF4444" : "#3B82F6"
                        }
                    }
                }

                IconButton {
                    visible: row.modelData.state === "failed"
                    glyph: "⟳"
                    glyphSize: 16
                    implicitWidth: 32
                    implicitHeight: 32
                    tip: "Повторить"
                    onClicked: fileTransfer.retryUpload(row.modelData.uploadId)
                }

                IconButton {
                    glyph: "✕"
                    glyphSize: 14
                    implicitWidth: 32
                    implicitHeight: 32
                    tip: "Отменить"
                    onClicked: fileTransfer.cancelUpload(row.modelData.uploadId)
                }
            }
        }
    }
}
