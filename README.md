# TV Remote

A remote control for Android TV (NVIDIA Shield, Sony Bravia, Chromecast with
Google TV, …) on the local network, for [Omarchy](https://omarchy.org). It
speaks the Android TV Remote protocol v2, the one the Google TV phone app
uses, so nothing has to be enabled on the TV: no developer mode, no ADB.

![TV Remote connected to a TV](docs/remote.png)

TVs on the network are found by themselves (through Avahi). Choosing one for
the first time puts a six-character code on its screen; typing it in pairs the
two, and from then on the app connects by itself. It follows the Omarchy
theme and language live.

| Pairing | Shortcuts (`?`) |
| --- | --- |
| ![The pairing dialog asking for the code on the TV](docs/pairing.png) | ![The shortcut overlay](docs/shortcuts.png) |

The pictures come from the tests, which drive the real window against a fake
TV: `TVREMOTE_TEST_SCREENSHOTS=docs bin/test` makes them again.

## Keys

| Key | Action |
| --- | --- |
| ↑ ↓ ← → | Move |
| Enter | OK |
| Backspace, Escape | Back |
| H | Home |
| M | Menu |
| Space | Play or pause |
| , and . | Rewind, fast forward |
| + and - | Volume |
| 0 | Mute |
| P | Power |
| T | Type text into the field that has the TV's keyboard |
| Tab, Shift+Tab | Next, previous paired TV |
| N | Add a TV by address |
| Delete | Forget this TV |
| R | Reconnect, or pair again |
| ? | Show the shortcuts |
| Q | Quit |

## From a script or a key binding

The same binary works without a window, on the TV used last or the one named
with `-d`:

```bash
tvremote devices                    # the paired TVs
tvremote key home                   # press a key
tvremote key down down ok           # or several, in order
tvremote text "the expanse"         # type into the focused field
tvremote launch https://www.netflix.com/title/80025172
tvremote pair 192.168.1.20          # pair without the window
tvremote session                    # stay connected: a key per line on stdin,
                                    # the TV's state as JSON lines on stdout
```

`tvremote --help` lists the key names. A Hyprland binding is one line:

```
bind = SUPER ALT, P, exec, tvremote key play
```

## In the Omarchy bar

`plugin/schotek.tvremote` is a bar widget: its icon opens a small card with
the remote's buttons, and a right click opens the app. It holds a connection
only while the card is open. With several TVs paired, the card lists them to
switch between.

![The bar widget's card of remote buttons](docs/widget.png)

```bash
ln -s "$PWD/plugin/schotek.tvremote" ~/.config/omarchy/plugins/schotek.tvremote
omarchy bar put schotek.tvremote --section right
```

It needs `tvremote` on the PATH and a TV paired in the app.

## Building

```bash
bin/build                                   # into build/
bin/test                                    # the tests, against a fake TV, offscreen
cmake --install build --prefix ~/.local     # binary, launcher entry and icon
```

It needs Qt 6 (base, declarative, svg, wayland) and OpenSSL. Pairings and this
computer's certificate are kept in `~/.config/tvremote`.

## How it is put together

- `src/proto.*`: the few protobuf messages the protocol uses, read and written by hand.
- `src/identity.*`: this computer's self-signed certificate, and the pairing secret.
- `src/pairing.*`, `src/remoteclient.*`: the two TLS connections, pairing (port 6467) and remote (6466).
- `src/discovery.*`: TVs announced over mDNS, from Avahi over D-Bus.
- `src/backend.*`: the app's state, shared by the window and `tvremote session`.
- `src/cli.*`: the commands that need no display.
- `tests/faketv.h`: an Android TV for the tests.

The protocol's field numbers were taken from the Apache-licensed
[androidtvremote2](https://github.com/tronikos/androidtvremote2).
