import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root

    property string kind: "file"
    property var fileId: 0
    property string fileName: ""
    property real fileSize: 0
    property int durationSec: 0
    property bool isMine: false
    property real maxWidth: 320
    property bool playing: false
    property real playProgress: 0

    property var fstate: ({
            state: "none",
            progress: 0,
            url: "",
            path: "",
            error: ""
        })

    readonly property bool ready: fstate.state === "ready"
    readonly property bool downloading: fstate.state === "downloading"
    readonly property bool failed: fstate.state === "error"

    signal imageClicked(string url, var fileId, string name)
    signal playToggled(var fileId, string url)

    function refresh() {
        fstate = fileTransfer.fileState(fileId);
    }

    function formatSize(bytes) {
        if (bytes < 1024)
            return bytes + " Б";
        if (bytes < 1024 * 1024)
            return (bytes / 1024).toFixed(1) + " КБ";
        return (bytes / 1024 / 1024).toFixed(1) + " МБ";
    }

    function formatDuration(sec) {
        const s = Math.max(0, Math.round(sec));
        return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0");
    }

    function activate() {
        if (ready) {
            if (kind === "image")
                imageClicked(fstate.url, fileId, fileName);
            else if (kind === "voice")
                playToggled(fileId, fstate.url);
            else
                fileTransfer.openFile(fileId);
        } else if (!downloading) {
            fileTransfer.download(fileId);
        }
    }

    implicitWidth: kind === "image" ? imageBox.width : (kind === "voice" ? voiceRow.width : fileRow.width)
    implicitHeight: kind === "image" ? imageBox.height : (kind === "voice" ? voiceRow.height : fileRow.height)

    Component.onCompleted: {
        refresh();
        if ((kind === "image" || kind === "voice") && fstate.state === "none")
            fileTransfer.download(fileId);
    }

    Connections {
        target: fileTransfer
        function onFileStateChanged(id) {
            if (id === root.fileId)
                root.refresh();
        }
    }

    Rectangle {
        id: imageBox
        visible: root.kind === "image"
        width: Math.min(root.maxWidth, 300)
        height: preview.status === Image.Ready && preview.implicitWidth > 0 ? Math.min(width * preview.implicitHeight / preview.implicitWidth, 360) : 180
        radius: 10
        color: "#3F3F46"
        clip: true

        Image {
            id: preview
            anchors.fill: parent
            source: root.ready && root.kind === "image" ? root.fstate.url : ""
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            sourceSize.width: 600
        }

        Column {
            visible: preview.status !== Image.Ready
            anchors.centerIn: parent
            spacing: 6

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: root.failed ? "⟳" : (root.downloading ? Math.round(root.fstate.progress * 100) + "%" : "🖼")
                color: "#E4E4E7"
                font.pixelSize: 26
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: root.failed
                text: "Нажмите, чтобы повторить"
                color: "#E4E4E7"
                font.pixelSize: 12
            }
        }

        Rectangle {
            visible: root.downloading
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            height: 3
            width: parent.width * root.fstate.progress
            color: "#3B82F6"
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.activate()
        }
    }

    RowLayout {
        id: fileRow
        visible: root.kind === "file"
        width: Math.min(root.maxWidth, 280)
        spacing: 10

        Rectangle {
            Layout.preferredWidth: 44
            Layout.preferredHeight: 44
            radius: 22
            color: root.isMine ? "#1D4ED8" : "#3F3F46"

            Text {
                anchors.centerIn: parent
                text: root.ready ? "📄" : (root.downloading ? Math.round(root.fstate.progress * 100) + "%" : (root.failed ? "⟳" : "⬇"))
                color: "#F4F4F5"
                font.pixelSize: root.downloading ? 12 : 20
                font.bold: root.downloading
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.activate()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Text {
                Layout.fillWidth: true
                text: root.fileName
                textFormat: Text.PlainText
                color: "#F4F4F5"
                font.pixelSize: 14
                font.bold: true
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                text: root.failed ? root.fstate.error : (root.downloading ? "Скачивание · " + root.formatSize(root.fileSize * root.fstate.progress) + " из " + root.formatSize(root.fileSize) : root.formatSize(root.fileSize) + (root.ready ? " · Открыть" : ""))
                color: root.failed ? "#FCA5A5" : (root.isMine ? "#DBEAFE" : "#A1A1AA")
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }
    }

    RowLayout {
        id: voiceRow
        visible: root.kind === "voice"
        width: Math.min(root.maxWidth, 240)
        spacing: 10

        Rectangle {
            Layout.preferredWidth: 40
            Layout.preferredHeight: 40
            radius: 20
            color: root.isMine ? "#1D4ED8" : "#3B82F6"

            Text {
                anchors.centerIn: parent
                text: root.ready ? (root.playing ? "⏸" : "▶") : (root.failed ? "⟳" : (root.downloading ? "…" : "⬇"))
                color: "#FFFFFF"
                font.pixelSize: 16
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.activate()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 4
                radius: 2
                color: root.isMine ? "#93C5FD" : "#52525B"

                Rectangle {
                    width: parent.width * (root.downloading ? root.fstate.progress : root.playProgress)
                    height: parent.height
                    radius: 2
                    color: "#FFFFFF"
                }
            }

            Text {
                text: root.failed ? root.fstate.error : root.formatDuration(root.durationSec)
                color: root.failed ? "#FCA5A5" : (root.isMine ? "#DBEAFE" : "#A1A1AA")
                font.pixelSize: 12
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }
}
