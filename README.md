# Spare

![Spare running, with its address, password, and QR code](docs/spare.png)

Spare turns another laptop into a second screen. It creates a virtual monitor
beside your own, streams it over the local network, and the other laptop opens
it in a browser. Nothing needs to be installed there: open the address, type the
password, and its trackpad and keyboard drive the spare screen like a real
display.

## Install

On Omarchy, install `spare` from the package installer once the package is
published.

To build it yourself:

```bash
bin/build
cmake --install build --prefix ~/.local
```

That puts `spare` in the launcher. Spare needs Hyprland, `grim`, Qt 6 (Quick,
Quick Controls 2, Network, DBus), and `libxkbcommon`. `qrencode` adds the QR
code, and `openssl` enables HTTPS; both are optional.

## Use

1. Open Spare here on the desktop. Pick a resolution and, if you like, a
   different password. Tick **Use HTTPS** to encrypt the stream and the input
   (see [Security](#security)).
2. Press **Start spare screen**. The address, the password, and a QR code
   appear.
3. On the other laptop, open the address in a browser (or scan the QR code) and
   enter the password.
4. The spare screen appears. The page takes over the pointer and keyboard; the
   bar at the top has a keyboard toggle, fullscreen, and a way out, and it hides
   when you stop moving the pointer. Untick **Allow input** in Spare to make the
   other browser watch-only, mid-session.
5. Put windows on the spare screen by dragging them there, or press **Send last
   window to second monitor** in Spare to move the window you were using before
   opening the app (the one most recently focused, not Spare itself).

**Stop** ends the spare screen and keeps Spare open; **Stop and Exit** ends it
and closes the app.

## The status bar

Closing the window doesn't stop anything: Spare keeps running in the status bar.
Its icon there has a menu to show the window again, start or stop the spare
screen, send the last window to either monitor, or quit.

## Shortcuts

| Key     | Action                                      |
| ------- | ------------------------------------------- |
| `Space` | Start or stop the spare screen              |
| `W`     | Send the focused window to the spare screen |
| `?`     | Show or hide the shortcuts                  |
| `Q`     | Quit                                        |

The single-key shortcuts pause while the password field has focus, so typing a
password can't start or stop the screen.

## Security

Spare is meant for a trusted local network. By default it speaks plain HTTP:
the picture and your keystrokes are not encrypted, so anyone who can watch the
network can see them. Do not forward the port or expose it to the internet.

Spare listens on TCP 8210–8230. If a firewall is running, allow those ports
(for ufw: `sudo ufw allow 8210:8230/tcp`).

**Use HTTPS** wraps the server in TLS with a certificate Spare makes itself (with
`openssl`) on first use, stored in `~/.config/spare/`. There is no public
certificate authority for a private address, so the certificate is self-signed:
each browser shows "not private" once, and you click through it (on Chrome,
*Advanced* → *Proceed*). After that, the stream and the input are encrypted. If
the machine's address changes, Spare makes a new certificate, since the address
is part of it.

The password is checked in constant time. Wrong attempts are rate-limited
(eight misses close the login for a minute), and a session cookie is issued only
after a correct one. Restarting the screen or changing the password ends old
sessions.

## Development

`bin/test` builds and runs the test suite offscreen. The source is laid out as:

```text
src/          C++ logic, Main.qml, the web pages, and the translation catalogs
tests/        the Qt test suite, run by bin/test
share/        the launcher entry and icon
third_party/  the wlroots protocol descriptions, turned into code at build time
```

Under the hood, Spare creates a Hyprland headless output, captures it with
`grim`, streams the frames as MJPEG, and injects the browser's input through
Hyprland's virtual pointer and keyboard protocols.
