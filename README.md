# Spare

![Spare running, with its address, password, and QR code](docs/spare.png)

A second screen in another laptop's browser. Spare asks Hyprland for a headless
output, places it beside your real monitor, and streams it over the local
network. The other laptop needs nothing installed: open the address, type the
password, and its trackpad and keyboard drive the spare screen like a real
display.

## Requirements

- Hyprland on Wayland (the spare screen is a Hyprland headless output, and the
  input goes through Hyprland's virtual pointer and keyboard)
- `grim` to capture the spare output
- Qt 6 with Qt Quick, Qt Network, and Qt DBus
- `qrencode` for the QR code (optional; the address is also shown and copyable)
- `openssl` for the self-signed certificate when HTTPS is on

On Arch, the packages are `hyprland`, `grim`, `qt6-base`, `qt6-declarative`,
`qt6-svg`, `qt6-wayland`, `wayland`, `libxkbcommon`, `openssl`, and optionally
`qrencode`.

## Build and try it

```bash
bin/build
cmake --install build --prefix ~/.local
```

The install puts `spare` in the launcher. `bin/test` builds and runs the tests
offscreen.

## Use

1. Open Spare here on the desktop. Pick a resolution and, if you like, a
   different password. Tick **Use HTTPS** to encrypt the stream and the input
   (see [Security](#security)).
2. Press **Start spare screen**. Hyprland creates the monitor and the app shows
   the address, the password, and a QR code.
3. On the other laptop, open the address in a browser (or scan the QR code) and
   enter the password.
4. The spare screen appears. The page takes over the pointer and keyboard; the
   bar at the top has a keyboard toggle, fullscreen, and a way out. The bar hides
   when you stop moving the pointer. Untick **Allow input** in Spare to make the
   other browser watch-only, mid-session.
5. Put windows on the spare screen by dragging them there, or press **Send last
   window to second monitor** in Spare to move the window you were using before
   opening the app (the one most recently focused, not Spare itself).

Closing the window doesn't stop anything: Spare keeps running in the status bar.
Its tray menu shows the window again, starts or stops the spare screen, sends the
last window to either monitor, or quits. **Stop and Exit** in the window stops
the screen and quits in one go.

Spare removes the headless output when it stops and when it quits. If the app
crashes, the next start cleans up the output it left behind.

### Shortcuts

| Key     | Action                                         |
| ------- | ---------------------------------------------- |
| `Space` | Start or stop the spare screen                 |
| `W`     | Send the focused window to the spare screen    |
| `?`     | Show or hide the shortcuts                     |
| `Q`     | Quit                                           |

The single-key shortcuts pause while the password field has focus, so typing a
password can't start or stop the screen.

## How it works

- `hyprctl output create headless` makes the virtual monitor. Hyprland 0.57
  configures monitors through its Lua API, so Spare uses `hyprctl eval` with
  `hl.monitor(...)` and falls back to the classic `keyword monitor` rule on older
  releases.
- `grim -o <output>` captures the screen as PPM. A worker thread turns the frame
  into a JPEG and the HTTP server streams them as
  `multipart/x-mixed-replace`, so a plain `<img>` shows the live screen without
  WebSockets or a browser extension.
- Pointer, buttons, wheel, and keys arrive as small JSON POSTs. Spare clamps
  pointer positions into the spare screen, throttles motion to about 30 Hz, and
  injects the events with `zwlr_virtual_pointer_v1` and
  `zwp_virtual_keyboard_v1`.
- Keys travel twice: the browser's physical `code` and, for printable keys, the
  character it typed. The character is looked up in the host's XKB layout, so a
  QWERTY viewer typing "z" gets a "z" on a Colemak host, while arrows, Enter,
  and shortcuts still go by position.
- The viewer page is generated with the current Omarchy colors and language, and
  the login is a generated eight-character password with the ambiguous characters
  (`0/o`, `1/l/i`) left out.
- The status bar icon is a StatusNotifierItem with a D-Bus menu, the standard a
  bar like Omarchy's shell tray understands; closing the window only hides it,
  and the app quits when the tray says so.

## Security

This is a screen-sharing tool for a trusted local network. By default it speaks
plain HTTP: the picture and your keystrokes are not encrypted, so anyone who can
watch the network can see them. Do not forward the port or expose it to the
internet.

**Use HTTPS** wraps the same server in TLS with a certificate Spare makes itself
(with `openssl`) on first use, stored in `~/.config/spare/`. There is no public
certificate authority for a private address, so the certificate is self-signed:
each browser shows "not private" once, and you click through it (on Chrome,
*Advanced* → *Proceed*). After that the stream and input are encrypted. If the
machine's address changes, Spare makes a new certificate, since the address is
part of it.

The password is checked in constant time. A wrong password is rate-limited
(eight misses close the login for a minute), and a session cookie is issued only
after a correct one; restarting the screen or changing the password invalidates
old sessions.

## Troubleshooting

- **The page opens on this laptop but times out on the other one, while ping
  works.** A firewall is dropping the connection. With ufw (whose default
  policy drops incoming connections but lets ICMP through), allow the ports:

  ```bash
  sudo ufw allow 8210:8230/tcp
  ```

- **The browser shows a security error.** Some browsers try `https://` first;
  type the address with `http://` explicitly. The page is plain HTTP by design.

## Layout

```text
src/          C++ logic, Main.qml, the web pages, and the translation catalogs
tests/        the Qt test suite, run by bin/test
share/        the launcher entry and icon
third_party/  the wlroots protocol descriptions, turned into code at build time
```
