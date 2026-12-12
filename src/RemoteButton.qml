import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// One button of the remote: an icon on a quiet surface, which lights up in
// the accent while it is held, and for a moment when its key is pressed on
// the keyboard instead.
Button {
    id: button

    property string iconName
    property string hint
    // 1 right after a press from the keyboard, fading back to 0.
    property real glow: 0

    function flash() { glowFade.restart() }

    function mix(from, to, amount) {
        return Qt.rgba(from.r + (to.r - from.r) * amount, from.g + (to.g - from.g) * amount,
                       from.b + (to.b - from.b) * amount, 1)
    }

    readonly property real lit: button.down ? 1 : button.glow

    implicitWidth: 64
    implicitHeight: 56
    padding: 0
    topInset: 0
    bottomInset: 0
    focusPolicy: Qt.NoFocus
    display: AbstractButton.IconOnly
    icon.source: "qrc:/icons/" + button.iconName + ".svg"
    icon.width: 24
    icon.height: 24
    icon.color: button.mix(theme.foreground, theme.accentForeground, button.lit)

    ToolTip.visible: button.hovered && button.hint !== ""
    ToolTip.delay: 700
    ToolTip.text: button.hint

    NumberAnimation {
        id: glowFade
        target: button
        property: "glow"
        from: 1
        to: 0
        duration: 280
    }

    // The surface is the window's own colors mixed, so it reads on a light
    // theme as well as a dark one whatever the palette calls its grays.
    background: Rectangle {
        radius: theme.radius
        color: button.mix(button.mix(theme.background, theme.foreground, button.hovered ? 0.16 : 0.09), theme.accent,
                          button.lit)
    }
}
