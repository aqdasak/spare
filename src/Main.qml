import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 800
    height: 780
    minimumWidth: 640
    minimumHeight: 660
    visible: true
    title: qsTr("Spare")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property var resolutions: [
        { label: "1280 × 720", width: 1280, height: 720 },
        { label: "1920 × 1080", width: 1920, height: 1080 },
        { label: "2560 × 1440", width: 2560, height: 1440 }
    ]
    // The field keeps the keyboard while it is the only thing on screen; once
    // the spare screen starts, the single-key shortcuts have it again.
    readonly property bool typing: passwordField.activeFocus && !backend.running && !backend.starting
    property bool copiedUrl: false
    property bool copiedPassword: false

    // Closing hides instead of quitting: the tray icon keeps the app going.
    onClosing: close => {
        close.accepted = false
        win.hide()
    }

    function startOrStop() {
        if (backend.running)
            backend.stop()
        else if (!backend.starting)
            backend.start(resolutions[resolution.currentIndex].width,
                          resolutions[resolution.currentIndex].height)
    }

    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: win.startOrStop() }
    Shortcut { sequence: "W"; enabled: !win.typing && backend.running; onActivated: backend.sendFocusedWindow() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.exit(0) }
    Shortcut {
        sequence: "?"
        enabled: !win.typing
        onActivated: help.opened ? help.close() : help.open()
    }

    Connections {
        target: backend
        function onPasswordChanged() {
            if (!passwordField.activeFocus && passwordField.text !== backend.password)
                passwordField.text = backend.password;
        }
    }

    Timer { id: urlCopied; interval: 1400; onTriggered: win.copiedUrl = false }
    Timer { id: passwordCopied; interval: 1400; onTriggered: win.copiedPassword = false }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            width: Math.min(win.width - 72, 660)
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.verticalCenter: parent.verticalCenter
            spacing: 18

            RowLayout {
                Layout.fillWidth: true
                spacing: 14

                Rectangle {
                    implicitWidth: 46
                    implicitHeight: 46
                    radius: theme.radius
                    color: theme.accent

                    Label {
                        anchors.centerIn: parent
                        text: "S"
                        color: theme.accentForeground
                        font.pixelSize: 23
                        font.bold: true
                    }
                }

                ColumnLayout {
                    spacing: 1
                    Label {
                        text: qsTr("Spare")
                        font.pixelSize: 24
                        font.bold: true
                    }
                    Label {
                        text: qsTr("A second screen over Wi-Fi")
                        font.pixelSize: 13
                        opacity: 0.6
                    }
                }

                Item { Layout.fillWidth: true }

                Label {
                    visible: backend.running
                    text: qsTr("%1 × %2").arg(backend.screenWidth).arg(backend.screenHeight)
                    font.family: "monospace"
                    font.pixelSize: 12
                    opacity: 0.55
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: card.implicitHeight + 48
                color: theme.colors.lighter_background || theme.background
                border.width: 1
                border.color: theme.colors.selection || theme.foreground
                radius: theme.radius

                ColumnLayout {
                    id: card
                    anchors.fill: parent
                    anchors.margins: 24
                    spacing: 18

                    // Before starting: pick a size and a password.
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: !backend.running && !backend.starting
                        spacing: 16

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                text: qsTr("Resolution")
                                font.pixelSize: 13
                                opacity: 0.65
                            }
                            ComboBox {
                                id: resolution
                                Layout.fillWidth: true
                                model: win.resolutions
                                textRole: "label"
                                currentIndex: 1
                                Material.roundedScale: theme.radius
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                text: qsTr("Password")
                                font.pixelSize: 13
                                opacity: 0.65
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                TextField {
                                    id: passwordField
                                    Layout.fillWidth: true
                                    text: backend.password
                                    font.family: "monospace"
                                    font.pixelSize: 16
                                    selectByMouse: true
                                    onTextEdited: backend.password = text
                                    Material.roundedScale: theme.radius
                                }
                                Button {
                                    text: qsTr("New")
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.regeneratePassword()
                                }
                            }
                            Label {
                                text: qsTr("The browser asks for it once.")
                                font.pixelSize: 12
                                opacity: 0.5
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            CheckBox {
                                id: https
                                objectName: "useHttps"
                                text: qsTr("Use HTTPS")
                                checked: backend.secure
                                onToggled: backend.secure = checked
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: https.checked
                                text: qsTr("The browser warns once about the self-signed certificate.")
                                font.pixelSize: 12
                                opacity: 0.5
                                wrapMode: Text.Wrap
                            }
                        }

                        Button {
                            id: startButton
                            objectName: "startButton"
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            highlighted: true
                            text: qsTr("Start spare screen")
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: win.startOrStop()

                            contentItem: Label {
                                text: startButton.text
                                font: startButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    // While the monitor is being created.
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        Layout.bottomMargin: 8
                        visible: backend.starting
                        spacing: 16

                        BusyIndicator {
                            running: backend.starting
                            Layout.preferredWidth: 36
                            Layout.preferredHeight: 36
                        }
                        Label {
                            text: qsTr("Creating the spare screen…")
                            font.pixelSize: 15
                        }
                    }

                    // Running: the address, the password, and what to do.
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: backend.running
                        spacing: 16

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 20

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 14

                                RowLayout {
                                    spacing: 8
                                    Rectangle {
                                        implicitWidth: 9
                                        implicitHeight: 9
                                        radius: 4.5
                                        color: backend.viewers > 0
                                               ? (theme.colors.green || "#3ad07d")
                                               : (theme.colors.yellow || "#e5a13a")
                                    }
                                    Label {
                                        text: backend.viewers > 0
                                              ? qsTr("%Ln watching", "", backend.viewers)
                                              : qsTr("Waiting for a browser")
                                        font.pixelSize: 13
                                        opacity: 0.75
                                    }
                                    Item { Layout.fillWidth: true }
                                    CheckBox {
                                        objectName: "allowInput"
                                        text: qsTr("Allow input")
                                        checked: backend.inputAllowed
                                        onToggled: backend.inputAllowed = checked
                                        Material.roundedScale: theme.radius
                                        focusPolicy: Qt.NoFocus
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        text: qsTr("Open this address")
                                        font.pixelSize: 13
                                        opacity: 0.65
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        Label {
                                            Layout.fillWidth: true
                                            text: backend.url
                                            color: theme.accent
                                            font.family: "monospace"
                                            font.pixelSize: 21
                                            elide: Text.ElideMiddle
                                        }
                                        Button {
                                            text: win.copiedUrl ? qsTr("Copied") : qsTr("Copy")
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.copyToClipboard(backend.url);
                                                win.copiedUrl = true;
                                                urlCopied.restart();
                                            }
                                        }
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        text: qsTr("Password")
                                        font.pixelSize: 13
                                        opacity: 0.65
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        Label {
                                            Layout.fillWidth: true
                                            text: backend.password
                                            font.family: "monospace"
                                            font.pixelSize: 21
                                        }
                                        Button {
                                            text: win.copiedPassword ? qsTr("Copied") : qsTr("Copy")
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.copyToClipboard(backend.password);
                                                win.copiedPassword = true;
                                                passwordCopied.restart();
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                visible: backend.qrSource !== ""
                                Layout.alignment: Qt.AlignTop
                                implicitWidth: 128
                                implicitHeight: 128
                                radius: Math.min(4, theme.radius)
                                color: "white"

                                Image {
                                    anchors.fill: parent
                                    anchors.margins: 7
                                    source: backend.qrSource
                                    fillMode: Image.PreserveAspectFit
                                    smooth: false
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: theme.colors.selection || theme.foreground
                            opacity: 0.7
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Button {
                                text: qsTr("Send last window to second monitor")
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.sendFocusedWindow()
                            }
                            Button {
                                text: qsTr("Stop")
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.stop()
                            }
                            Button {
                                objectName: "stopAndExit"
                                text: qsTr("Stop and Exit")
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: {
                                    backend.stop()
                                    Qt.exit(0)
                                }
                            }
                            Item { Layout.fillWidth: true }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Send last window to second monitor moves the window you were using before Spare.")
                            font.pixelSize: 12
                            opacity: 0.5
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: backend.error !== ""
                text: backend.error
                color: theme.colors.red || "#ff5555"
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Open the address in any browser on the same network — nothing to install.")
                font.pixelSize: 12
                opacity: 0.5
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("? shows the shortcuts")
                font.pixelSize: 12
                opacity: 0.35
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Start or stop the spare screen") },
                    { keys: "W", action: qsTr("Send the focused window to the spare screen") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }

            Label {
                Layout.maximumWidth: 320
                Layout.topMargin: 6
                text: qsTr("Closing the window keeps Spare running in the status bar.")
                font.pixelSize: 12
                opacity: 0.6
                wrapMode: Text.Wrap
            }
        }
    }
}
