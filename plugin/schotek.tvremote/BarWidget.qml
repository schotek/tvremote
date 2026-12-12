import QtQuick
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// A remote control for Android TV in the bar. The icon opens a card of
// buttons; while the card is open, one `tvremote session` holds a connection
// to the TV used last, so a button's key goes out the moment it is pressed.
// Nothing runs while the card is closed. With several TVs paired, the card
// lists them to switch between. Pairing and the keyboard are the TV Remote
// app's, which a right click opens.
BarWidget {
  id: root
  moduleName: "schotek.tvremote"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  property bool popupOpen: false
  function close() { popupOpen = false }

  // What the session last said about the TV; empty until it has spoken.
  property var tv: ({})
  // The session ended by itself: tvremote is missing, or gave up.
  property bool sessionFailed: false
  readonly property bool connected: tv.state === "connected"
  readonly property bool waiting: !sessionFailed && (tv.state === undefined || tv.state === "connecting")

  readonly property string statusText: {
    if (sessionFailed) return strings.t("status.missing")
    if (waiting) return strings.t("status.connecting")
    if (connected) {
      var parts = [tv.powered ? (tv.app ? String(tv.app) : strings.t("status.on")) : strings.t("status.asleep")]
      if (tv.volumeMax > 0)
        parts.push(tv.muted ? strings.t("status.muted") : strings.t("status.volume").arg(Commons.I18n.formatNumber(tv.volume)))
      return parts.join("  ·  ")
    }
    if (tv.state === "none") return strings.t("status.none")
    if (tv.problem === "unreachable") return strings.t("status.unreachable")
    if (tv.problem === "lost") return strings.t("status.lost")
    return strings.t("status.unpaired")
  }

  // Five rows of three, as on a remote: left stays left in every language.
  readonly property var keys: [
    { key: "power", glyph: "\u{F0425}" }, { key: "up", glyph: "\u{F0143}" }, { key: "home", glyph: "\u{F06A1}" },
    { key: "left", glyph: "\u{F0141}" }, { key: "ok", glyph: "\u{F0766}" }, { key: "right", glyph: "\u{F0142}" },
    { key: "back", glyph: "\u{F004D}" }, { key: "down", glyph: "\u{F0140}" }, { key: "mute", glyph: "\u{F0581}" },
    { key: "rewind", glyph: "\u{F045F}" }, { key: "play", glyph: "\u{F040E}" }, { key: "forward", glyph: "\u{F0211}" },
    { key: "voldown", glyph: "\u{F075E}" }, { key: "", glyph: "" }, { key: "volup", glyph: "\u{F075D}" }
  ]

  // The paired TVs, when there is more than one to choose from.
  readonly property var devices: Array.isArray(tv.devices) && tv.devices.length > 1 ? tv.devices.slice(0, 8) : []

  // A TV names itself, and the kit's button draws its label as rich text,
  // so anything that could read as markup is taken out of a name first.
  function plain(text) {
    return String(text).replace(/[<>&\n\r]/g, " ").slice(0, 40)
  }

  function press(key) {
    if (root.connected) session.write(key + "\n")
  }

  // The session prints a line of JSON whenever the TV's state changes. It is
  // this plugin's own program, but what it relays (the TV's name, the app in
  // front) comes off the network, so it is only ever shown as plain text.
  function ingest(line) {
    if (line.length > 4096) return
    try {
      var parsed = JSON.parse(line)
      if (parsed && typeof parsed === "object") root.tv = parsed
    } catch (error) {}
  }

  onPopupOpenChanged: {
    if (popupOpen) {
      root.tv = ({})
      root.sessionFailed = false
    }
    session.running = popupOpen
  }

  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  Process {
    id: session
    command: ["tvremote", "session"]
    stdinEnabled: true
    stdout: SplitParser { onRead: data => root.ingest(data) }
    // Ending while the card is open wasn't asked for.
    onExited: if (root.popupOpen) root.sessionFailed = true
  }

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: "\u{F0EC5}"
    tooltipText: strings.t("tooltip")
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) {
        root.close()
        root.bar.run("tvremote")
      } else {
        root.popupOpen = !root.popupOpen
      }
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    // The card's width counts its padding and border, as its height does.
    contentWidth: popup.fittedContentWidth(Style.space(60) * 3 + column.gap * 2 + popup.verticalContentInset)
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(10)

      // Three across whatever width the card ends up giving, so a button
      // is never cut off at its edge.
      readonly property int cell: Math.floor((column.width - column.gap * 2) / 3)
      readonly property int gap: Style.space(6)

      Column {
        width: parent.width
        spacing: Style.space(2)

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.tv.device ? String(root.tv.device) : strings.t("title")
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.subtitle
          font.bold: true
          elide: Text.ElideRight
        }
        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.statusText
          color: Commons.Color.popups.text
          opacity: 0.7
          font.family: Style.font.family
          font.pixelSize: Style.font.caption
          wrapMode: Text.Wrap
          maximumLineCount: 3
          elide: Text.ElideRight
        }
      }

      Column {
        width: parent.width
        spacing: Style.space(4)
        visible: root.devices.length > 0

        Repeater {
          model: root.devices

          Button {
            required property var modelData
            required property int index
            width: parent.width
            text: root.plain(modelData)
            leftAlign: true
            foreground: Commons.Color.popups.text
            bordered: true
            selected: modelData === root.tv.device
            onClicked: session.write("device " + index + "\n")
          }
        }
      }

      Grid {
        columns: 3
        spacing: column.gap
        // A remote reads the same in every language.
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true
        opacity: root.connected ? 1 : 0.35

        Repeater {
          model: root.keys

          Item {
            id: slot
            required property var modelData
            width: column.cell
            height: Style.space(44)

            Button {
              anchors.fill: parent
              visible: slot.modelData.key !== ""
              iconText: slot.modelData.glyph
              iconSize: Style.space(20)
              foreground: Commons.Color.popups.text
              bordered: true
              tooltipText: slot.modelData.key !== "" ? strings.t("key." + slot.modelData.key) : ""
              onClicked: root.press(slot.modelData.key)
            }
          }
        }
      }

      Button {
        width: parent.width
        // Where another attempt can help it is offered; pairing and
        // everything else is the app's.
        readonly property bool retry: root.tv.problem === "unreachable" || root.tv.problem === "lost"
        text: retry ? strings.t("retry") : strings.t("open")
        iconText: retry ? "" : "\u{F03CC}"
        foreground: Commons.Color.popups.text
        bordered: true
        onClicked: {
          if (retry) {
            session.write("reconnect\n")
          } else {
            root.close()
            root.bar.run("tvremote")
          }
        }
      }
    }
  }
}
