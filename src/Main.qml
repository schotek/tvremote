import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 800
    height: 660
    minimumWidth: 700
    minimumHeight: 440
    visible: true
    title: backend.deviceName !== "" ? backend.deviceName + " – TV Remote" : "TV Remote"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color mutedText: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.6)

    // A key went to the TV; the button for it lights up.
    signal pressed(string name)
    function press(name) {
        if (backend.key(name))
            win.pressed(name)
    }

    // Pairing again is what helps when the TV doesn't know this computer;
    // otherwise it is another attempt to connect.
    readonly property bool wantsPairing: ["unpaired", "impostor", "pairing"].indexOf(backend.problem) >= 0
    function retry() {
        if (win.wantsPairing)
            backend.pair()
        else
            backend.reconnect()
    }

    // The next paired TV in the list. TVs that aren't paired are skipped:
    // choosing one puts a code on its screen, which a Tab shouldn't do.
    function cycle(step) {
        const count = backend.devices.length
        for (let i = 1; i <= count; ++i) {
            const index = (((backend.current + step * i) % count) + count) % count
            if (backend.devices[index].paired) {
                backend.select(index)
                return
            }
        }
    }

    readonly property string statusText: {
        if (backend.state === "none")
            return backend.devices.length > 0 ? qsTr("Choose a TV from the list") : qsTr("Looking for TVs on the network…")
        if (backend.state === "connecting")
            return qsTr("Connecting…")
        if (backend.state === "code")
            return qsTr("Waiting for the code shown on the TV")
        if (backend.state === "connected") {
            const parts = [backend.powered ? (backend.app !== "" ? backend.app : qsTr("On")) : qsTr("Asleep")]
            if (backend.volumeMax > 0)
                parts.push(backend.muted ? qsTr("Muted") : qsTr("Volume %1").arg(backend.volume))
            return parts.join("  ·  ")
        }
        switch (backend.problem) {
        case "unreachable": return qsTr("The TV can't be reached. Is it on, and on this network?")
        case "unpaired": return qsTr("The TV doesn't know this computer yet.")
        case "impostor": return qsTr("This isn't the TV that was paired. Pair again if it was reset.")
        case "pairing": return qsTr("Pairing didn't finish.")
        case "identity": return qsTr("This computer's certificate can't be read or saved.")
        }
        return qsTr("The connection was lost.")
    }

    readonly property var navigationKeys: [
        { key: "back", icon: "back", hint: qsTr("Back (Backspace)") },
        { key: "home", icon: "home", hint: qsTr("Home (H)") },
        { key: "menu", icon: "menu", hint: qsTr("Menu (M)") }
    ]
    readonly property var mediaKeys: [
        { key: "rewind", icon: "rewind", hint: qsTr("Rewind (,)") },
        { key: "play", icon: "play", hint: qsTr("Play or pause (Space)") },
        { key: "forward", icon: "forward", hint: qsTr("Fast forward (.)") }
    ]
    readonly property var volumeKeys: [
        { key: "voldown", icon: "voldown", hint: qsTr("Volume down (-)") },
        { key: "mute", icon: "mute", hint: qsTr("Mute (0)") },
        { key: "volup", icon: "volup", hint: qsTr("Volume up (+)") }
    ]
    // The arrows around OK; the corners stay empty.
    readonly property var arrowKeys: [
        null, { key: "up", icon: "up" }, null,
        { key: "left", icon: "left" }, { key: "ok", icon: "ok" }, { key: "right", icon: "right" },
        null, { key: "down", icon: "down" }, null
    ]

    // Single keys are the remote. They are off while a dialog has the
    // keyboard, or typing a name would press buttons on the TV.
    readonly property bool typing: codeDialog.opened || addDialog.opened || textDialog.opened || forgetDialog.opened
                                   || help.opened
    Shortcut { sequence: "Up"; enabled: !win.typing; onActivated: win.press("up") }
    Shortcut { sequence: "Down"; enabled: !win.typing; onActivated: win.press("down") }
    Shortcut { sequence: "Left"; enabled: !win.typing; onActivated: win.press("left") }
    Shortcut { sequences: ["Right"]; enabled: !win.typing; onActivated: win.press("right") }
    Shortcut { sequences: ["Return", "Enter"]; enabled: !win.typing; onActivated: win.press("ok") }
    Shortcut { sequences: ["Backspace", "Escape"]; enabled: !win.typing; onActivated: win.press("back") }
    Shortcut { sequence: "H"; enabled: !win.typing; onActivated: win.press("home") }
    Shortcut { sequence: "M"; enabled: !win.typing; onActivated: win.press("menu") }
    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: win.press("play") }
    Shortcut { sequence: ","; enabled: !win.typing; onActivated: win.press("rewind") }
    Shortcut { sequence: "."; enabled: !win.typing; onActivated: win.press("forward") }
    Shortcut { sequences: ["+", "="]; enabled: !win.typing; onActivated: win.press("volup") }
    Shortcut { sequence: "-"; enabled: !win.typing; onActivated: win.press("voldown") }
    Shortcut { sequence: "0"; enabled: !win.typing; onActivated: win.press("mute") }
    Shortcut { sequence: "P"; enabled: !win.typing; onActivated: win.press("power") }
    Shortcut { sequence: "T"; enabled: !win.typing && backend.connected; onActivated: textDialog.open() }
    Shortcut { sequence: "R"; enabled: !win.typing && backend.state === "disconnected"; onActivated: win.retry() }
    Shortcut { sequence: "N"; enabled: !win.typing; onActivated: addDialog.open() }
    Shortcut { sequence: "Delete"; enabled: !win.typing && backend.current >= 0; onActivated: forgetDialog.open() }
    Shortcut { sequence: "Tab"; enabled: !win.typing; onActivated: win.cycle(1) }
    Shortcut { sequence: "Shift+Tab"; enabled: !win.typing; onActivated: win.cycle(-1) }
    Shortcut { sequence: "?"; enabled: !win.typing || help.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }

    // The TV shows its code: ask for it. Whatever ends that closes the dialog.
    Connections {
        target: backend
        function onStateChanged() {
            if (backend.state === "code")
                codeDialog.open()
            else if (codeDialog.opened)
                codeDialog.close()
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // The TVs: paired ones, and those the network announces.
            Rectangle {
                Layout.preferredWidth: 230
                Layout.fillHeight: true
                color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.05)

                ListView {
                    id: list
                    objectName: "devices"
                    anchors.fill: parent
                    anchors.margins: 8
                    clip: true
                    spacing: 2
                    model: backend.devices
                    currentIndex: backend.current
                    delegate: Rectangle {
                        id: row
                        required property int index
                        required property var modelData
                        width: ListView.view.width
                        height: 56
                        radius: Math.min(4, theme.radius)
                        color: row.index === backend.current ? theme.colors.selection : "transparent"

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 0

                            Item { Layout.fillHeight: true }
                            Label {
                                Layout.fillWidth: true
                                text: row.modelData.name
                                elide: Text.ElideRight
                                font.bold: row.index === backend.current
                            }
                            Label {
                                Layout.fillWidth: true
                                text: row.modelData.paired
                                      ? (row.modelData.online ? qsTr("Paired · on the network") : qsTr("Paired"))
                                      : qsTr("Not paired")
                                elide: Text.ElideRight
                                font.pixelSize: 11
                                color: win.mutedText
                            }
                            Item { Layout.fillHeight: true }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: backend.select(row.index)
                        }
                    }
                }

                Label {
                    anchors.fill: parent
                    anchors.margins: 20
                    visible: list.count === 0
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    text: qsTr("No TV found yet. Press N to add one by its address.")
                    color: win.mutedText
                }
            }

            // The remote for the chosen TV.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 24
                    spacing: 6

                    Label {
                        objectName: "deviceName"
                        Layout.fillWidth: true
                        text: backend.deviceName !== "" ? backend.deviceName : "TV Remote"
                        font.pixelSize: 24
                        elide: Text.ElideRight
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Label {
                            objectName: "status"
                            Layout.fillWidth: true
                            text: win.statusText
                            wrapMode: Text.Wrap
                            color: backend.state === "disconnected" ? theme.colors.red : win.mutedText
                        }
                        Button {
                            id: retryButton
                            objectName: "retry"
                            visible: backend.state === "disconnected"
                            text: win.wantsPairing ? qsTr("Pair") : qsTr("Reconnect")
                            highlighted: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: win.retry()
                            // A highlighted button colors its caption by
                            // Material's own rule, which can't read on every accent.
                            contentItem: Label {
                                text: retryButton.text
                                font: retryButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    Item {
                        id: stage
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        // The buttons stay as on a real remote in every
                        // language: left is left, and rewind points back.
                        GridLayout {
                            id: pad
                            objectName: "pad"
                            anchors.centerIn: parent
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            // Stacked when there is room, side by side when
                            // the window is low.
                            columns: stage.height < 470 ? 2 : 1
                            columnSpacing: 36
                            rowSpacing: 24
                            enabled: backend.connected
                            opacity: enabled ? 1 : 0.35

                            GridLayout {
                                Layout.alignment: Qt.AlignHCenter | Qt.AlignVCenter
                                columns: 3
                                columnSpacing: 8
                                rowSpacing: 8

                                Repeater {
                                    model: win.arrowKeys
                                    delegate: RemoteButton {
                                        id: arrow
                                        required property var modelData
                                        objectName: arrow.modelData ? "key-" + arrow.modelData.key : ""
                                        iconName: arrow.modelData ? arrow.modelData.icon : "ok"
                                        opacity: arrow.modelData ? 1 : 0
                                        enabled: arrow.modelData !== null
                                        autoRepeat: true
                                        onClicked: win.press(arrow.modelData.key)
                                        Connections {
                                            target: win
                                            function onPressed(name) {
                                                if (arrow.modelData && name === arrow.modelData.key)
                                                    arrow.flash()
                                            }
                                        }
                                    }
                                }
                            }

                            ColumnLayout {
                                Layout.alignment: Qt.AlignHCenter | Qt.AlignVCenter
                                spacing: 8

                                Repeater {
                                    model: [win.navigationKeys, win.mediaKeys, win.volumeKeys]
                                    delegate: RowLayout {
                                        id: keyRow
                                        required property var modelData
                                        spacing: 8

                                        Repeater {
                                            model: keyRow.modelData
                                            delegate: RemoteButton {
                                                id: keyButton
                                                required property var modelData
                                                objectName: "key-" + keyButton.modelData.key
                                                iconName: keyButton.modelData.icon
                                                hint: keyButton.modelData.hint
                                                autoRepeat: keyButton.modelData.key.startsWith("vol")
                                                onClicked: win.press(keyButton.modelData.key)
                                                Connections {
                                                    target: win
                                                    function onPressed(name) {
                                                        if (name === keyButton.modelData.key)
                                                            keyButton.flash()
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    spacing: 8

                                    RemoteButton {
                                        id: powerButton
                                        objectName: "key-power"
                                        iconName: "power"
                                        hint: qsTr("Power (P)")
                                        onClicked: win.press("power")
                                        Connections {
                                            target: win
                                            function onPressed(name) {
                                                if (name === "power")
                                                    powerButton.flash()
                                            }
                                        }
                                    }
                                    Item { Layout.preferredWidth: 64 }
                                    RemoteButton {
                                        objectName: "typeText"
                                        iconName: "keyboard"
                                        hint: qsTr("Type text (T)")
                                        onClicked: textDialog.open()
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // One look for every dialog: Material's own background leaves the content
    // see-through with a custom window color.
    component Sheet: Dialog {
        id: sheet
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
    }

    // A caption that reads on the accent, for the button that confirms.
    component Confirm: Button {
        id: confirm
        highlighted: true
        Material.roundedScale: theme.radius
        contentItem: Label {
            text: confirm.text
            font: confirm.font
            color: theme.accentForeground
            opacity: confirm.enabled ? 1 : 0.5
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Sheet {
        id: codeDialog
        objectName: "codeDialog"
        property bool mismatch: false
        // Escape, or the TV giving up, ends the pairing.
        onOpened: { codeField.text = ""; mismatch = false; codeField.forceActiveFocus() }
        onClosed: if (backend.state === "code") backend.cancelPairing()

        function submit() {
            mismatch = !backend.submitCode(codeField.text)
            if (mismatch)
                codeField.selectAll()
        }

        ColumnLayout {
            implicitWidth: 340
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Pair with %1").arg(backend.deviceName)
                font.pixelSize: 20
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("The TV is showing a six-character code. Type it here.")
                wrapMode: Text.Wrap
                color: win.mutedText
            }
            TextField {
                id: codeField
                objectName: "codeField"
                Layout.fillWidth: true
                placeholderText: qsTr("Code")
                maximumLength: 6
                font.pixelSize: 22
                font.letterSpacing: 6
                font.capitalization: Font.AllUppercase
                inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhPreferUppercase
                Material.roundedScale: theme.radius
                onTextEdited: codeDialog.mismatch = false
                onAccepted: if (text.length === 6) codeDialog.submit()
            }
            Label {
                objectName: "codeMismatch"
                Layout.fillWidth: true
                visible: codeDialog.mismatch
                text: qsTr("That isn't the code on the TV. Check it and try again.")
                wrapMode: Text.Wrap
                color: theme.colors.red
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: codeDialog.close()
                }
                Confirm {
                    text: qsTr("Pair")
                    enabled: codeField.text.length === 6
                    onClicked: codeDialog.submit()
                }
            }
        }
    }

    Sheet {
        id: addDialog
        objectName: "addDialog"
        onOpened: { addField.text = ""; addField.forceActiveFocus() }

        function submit() {
            if (backend.addDevice(addField.text))
                addDialog.close()
        }

        ColumnLayout {
            implicitWidth: 340
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Add a TV")
                font.pixelSize: 20
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Its address is under Settings, in the TV's network details. The TV will show a code to pair.")
                wrapMode: Text.Wrap
                color: win.mutedText
            }
            TextField {
                id: addField
                objectName: "addField"
                Layout.fillWidth: true
                placeholderText: qsTr("Address, such as 192.168.1.20")
                inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                Material.roundedScale: theme.radius
                onAccepted: addDialog.submit()
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: addDialog.close()
                }
                Confirm {
                    text: qsTr("Add")
                    enabled: addField.text.trim() !== ""
                    onClicked: addDialog.submit()
                }
            }
        }
    }

    Sheet {
        id: textDialog
        objectName: "textDialog"
        onOpened: { textField.text = ""; textField.forceActiveFocus() }

        function submit() {
            if (textField.text === "")
                return
            backend.sendText(textField.text)
            textDialog.close()
        }

        ColumnLayout {
            implicitWidth: 380
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Type on the TV")
                font.pixelSize: 20
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("The text goes into the field that has the keyboard on the TV, such as a search box.")
                wrapMode: Text.Wrap
                color: win.mutedText
            }
            TextField {
                id: textField
                objectName: "textField"
                Layout.fillWidth: true
                placeholderText: qsTr("Text")
                Material.roundedScale: theme.radius
                onAccepted: textDialog.submit()
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: textDialog.close()
                }
                Confirm {
                    text: qsTr("Send")
                    enabled: textField.text !== ""
                    onClicked: textDialog.submit()
                }
            }
        }
    }

    Sheet {
        id: forgetDialog
        objectName: "forgetDialog"

        ColumnLayout {
            implicitWidth: 340
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Forget %1?").arg(backend.deviceName)
                font.pixelSize: 20
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("It has to be paired again before this computer can control it.")
                wrapMode: Text.Wrap
                color: win.mutedText
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: forgetDialog.close()
                }
                Confirm {
                    objectName: "forgetConfirm"
                    text: qsTr("Forget")
                    onClicked: {
                        backend.forget(backend.current)
                        forgetDialog.close()
                    }
                }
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

        // Two columns of shortcuts, read down the first and then the second.
        GridLayout {
            id: shortcuts
            flow: GridLayout.TopToBottom
            rows: Math.ceil(shortcutList.length / 2)
            columnSpacing: 40
            rowSpacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            readonly property var shortcutList: [
                { keys: "↑ ↓ ← →", action: qsTr("Move") },
                { keys: "Enter", action: qsTr("OK") },
                { keys: "Backspace", action: qsTr("Back") },
                { keys: "H", action: qsTr("Home") },
                { keys: "M", action: qsTr("Menu") },
                { keys: "Space", action: qsTr("Play or pause") },
                { keys: ",  .", action: qsTr("Rewind, fast forward") },
                { keys: "+  -", action: qsTr("Volume") },
                { keys: "0", action: qsTr("Mute") },
                { keys: "P", action: qsTr("Power") },
                { keys: "T", action: qsTr("Type text") },
                { keys: "Tab", action: qsTr("Next TV") },
                { keys: "N", action: qsTr("Add a TV") },
                { keys: "Delete", action: qsTr("Forget this TV") },
                { keys: "R", action: qsTr("Reconnect or pair") },
                { keys: "?", action: qsTr("Show or hide the shortcuts") },
                { keys: "Q", action: qsTr("Quit") }
            ]

            Repeater {
                model: shortcuts.shortcutList
                delegate: RowLayout {
                    id: shortcutRow
                    required property var modelData
                    spacing: 16

                    Label {
                        Layout.preferredWidth: 88
                        text: shortcutRow.modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: shortcutRow.modelData.action }
                }
            }
        }
    }
}
