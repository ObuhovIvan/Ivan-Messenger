import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Popup {
    id: viewer

    property string source: ""
    property var fileId: 0
    property string fileName: ""
    property bool isMobile: false

    function show(url, id, name) {
        source = url;
        fileId = id;
        fileName = name;
        open();
    }

    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape

    background: Rectangle {
        color: "#F2000000"
    }

    onClosed: source = ""

    Image {
        anchors.fill: parent
        anchors.topMargin: 64
        anchors.margins: 16
        source: viewer.source
        fillMode: Image.PreserveAspectFit
        asynchronous: true

        MouseArea {
            anchors.fill: parent
            onClicked: viewer.close()
        }
    }

    RowLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 8
        height: 48
        spacing: 4

        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            text: viewer.fileName
            textFormat: Text.PlainText
            color: "#F4F4F5"
            font.pixelSize: 15
            elide: Text.ElideMiddle
        }

        IconButton {
            visible: !viewer.isMobile
            glyph: "💾"
            tip: "Сохранить как…"
            onClicked: saveDialog.open()
        }

        IconButton {
            glyph: "↗"
            glyphColor: "#F4F4F5"
            tip: "Открыть в приложении"
            onClicked: fileTransfer.openFile(viewer.fileId)
        }

        IconButton {
            glyph: "✕"
            glyphColor: "#F4F4F5"
            tip: "Закрыть"
            onClicked: viewer.close()
        }
    }

    FileDialog {
        id: saveDialog
        title: "Сохранить изображение"
        fileMode: FileDialog.SaveFile
        currentFile: viewer.fileName
        onAccepted: {
            if (fileTransfer.saveFileAs(viewer.fileId, selectedFile))
                ApplicationWindow.window.showToast("Файл сохранён");
        }
    }
}
