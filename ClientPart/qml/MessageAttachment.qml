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
    readonly property bool previewBroken: kind === "image" && preview.status === Image.Error
    readonly property string shownKind: previewBroken ? "file" : kind

    signal imageClicked(string url, var fileId, string name)
    signal playToggled(var fileId, string url)
    signal menuRequested(real x, real y)

    function refresh() {
        fstate = fileTransfer.fileState(fileId);
    }

    function formatSize(bytes) {
        if (bytes < 1024)
            return Math.round(bytes) + " Б";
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
            if (shownKind === "image")
                imageClicked(fstate.url, fileId, fileName);
            else if (shownKind === "voice")
                playToggled(fileId, fstate.url);
            else
                fileTransfer.openFile(fileId);
        } else if (!downloading) {
            fileTransfer.download(fileId);
        }
    }

    function actionGlyph() {
        if (downloading)
            return "";
        if (failed)
            return "⟳";
        if (!ready)
            return "⬇";
        if (shownKind === "voice")
            return playing ? "⏸" : "▶";
        return "📄";
    }

    implicitWidth: shownKind === "image" ? imageBox.width : (shownKind === "voice" ? voiceRow.width : fileRow.width)
    implicitHeight: shownKind === "image" ? imageBox.height : (shownKind === "voice" ? voiceRow.height : fileRow.height)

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

    component ActionArea: MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: mouse => {
            if (mouse.button === Qt.RightButton) {
                const p = mapToItem(root, mouse.x, mouse.y);
                root.menuRequested(p.x, p.y);
            } else {
                root.activate();
            }
        }
        onPressAndHold: mouse => {
            const p = mapToItem(root, mouse.x, mouse.y);
            root.menuRequested(p.x, p.y);
        }
    }

    component RoundAction: Rectangle {
        property real diameter: 44

        Layout.preferredWidth: diameter
        Layout.preferredHeight: diameter
        radius: diameter / 2
        color: root.isMine ? "#1D4ED8" : "#3B82F6"

        Icon {
            visible: !root.downloading
            anchors.centerIn: parent
            glyph: root.actionGlyph()
            color: "#FFFFFF"
            size: parent.diameter * 0.45
        }

        Text {
            visible: root.downloading
            anchors.centerIn: parent
            text: Math.round(root.fstate.progress * 100) + "%"
            color: "#FFFFFF"
            font.pixelSize: 12
            font.bold: true
        }

        ActionArea {}
    }

    Rectangle {
        id: imageBox
        visible: root.shownKind === "image"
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

            Icon {
                visible: !root.downloading
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: root.failed ? "⟳" : "🖼"
                color: "#E4E4E7"
                size: 32
            }
            Text {
                visible: root.downloading
                anchors.horizontalCenter: parent.horizontalCenter
                text: Math.round(root.fstate.progress * 100) + "%"
                color: "#E4E4E7"
                font.pixelSize: 18
                font.bold: true
            }
            Text {
                visible: root.failed
                anchors.horizontalCenter: parent.horizontalCenter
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

        ActionArea {}
    }

    RowLayout {
        id: fileRow
        visible: root.shownKind === "file"
        width: Math.min(root.maxWidth, 280)
        spacing: 10

        RoundAction {}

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
                text: root.failed ? root.fstate.error : (root.downloading ? "Скачивание · " + root.formatSize(root.fileSize * root.fstate.progress) + " из " + root.formatSize(root.fileSize) : root.formatSize(root.fileSize) + (root.ready ? " · Открыть" : " · Скачать"))
                color: root.failed ? "#FCA5A5" : (root.isMine ? "#DBEAFE" : "#A1A1AA")
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }
    }

    RowLayout {
        id: voiceRow
        visible: root.shownKind === "voice"
        width: Math.min(root.maxWidth, 240)
        spacing: 10

        RoundAction {
            diameter: 40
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
