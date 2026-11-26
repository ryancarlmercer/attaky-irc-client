# DeckIRC: an IRC client for the Attaky Cyber Deck

DeckIRC is a standalone firmware app for the Attaky Cyber Deck. That's a Core ESP32 1.0
with Expand Media I/O, Control Keyboard (Bottom) and Power Standard Cell. It is built as a
normal ESP32-S3 Arduino app, so the **Attaky Launcher (b_morcelli fork)** can install it
from the SD card like any other `.bin`.

## Features

- Connects over TLS (port 6697, certificates checked against Espressif's built-in CA bundle) or plain text (6667), with auto-reconnect and rejoin
- Touch menus: settings, saved servers, a window list, the people in a channel, and a channel browser
- Optional chat logs on the SD card (readable on the deck), hiding of join/part/quit lines, and screen dimming when idle
- A "new messages" line where you left off, an ignore list, quick replies, and alerts with an optional beep
- Battery warnings at 15% and 5%
- Separate windows for the status log, each channel, and each private message
- Nick colours, highlights when your nick is mentioned, and the RGB LED lights blue on a highlight or PM
- Tab completes nicks, Alt+I/K steps through input history, and you can edit at the cursor
- Scrollback per window (about 80 KB total in RAM), with mIRC colour codes stripped
- NickServ IDENTIFY, CTCP ACTION/VERSION/PING/TIME
- Timestamps from NTP, and the battery % from the MAX17048 fuel gauge
- An on-device setup wizard that scans for WiFi, or settings loaded from `irc.cfg` on the SD card

## Download

Get `DeckIRC.bin` from the [latest release](../../releases/latest). GitHub Actions also builds
it on every push: open the newest run under **Actions** and download the `DeckIRC` artifact.

## Build

You need [PlatformIO](https://platformio.org/) (`pip install platformio`, or the VS Code extension).

```
cd DeckIRC
pio run
```

The app image is written to `.pio/build/attaky_cyberdeck/firmware.bin`.

The board settings (pioarduino platform, qio flash, TFT_eSPI on HSPI, ST7789 pins, BGR
colour order, `setRotation(3)`) come from Attaky's hardware-validated example project in
`Attaky-Module/Attaky-Firmware-Builder`.

## Install with the Attaky Launcher

1. Copy `firmware.bin` to the SD card, for example as `DeckIRC.bin`.
2. Optional: copy `irc.cfg.example` to the SD root as `irc.cfg` and fill it in.
3. On the deck, open the Launcher, pick `DeckIRC.bin` from the SD card, then install and launch it.

Use the **app-only `firmware.bin`**, not a merged image. The Launcher README warns that
merged store images don't launch unless they are reworked.

`/exit` (or **Exit to Launcher** in the menu) sends QUIT, then tells the bootloader to
start the other app slot (the factory slot, or the lowest other OTA slot) and reboots.
If it can't find one, it stays in DeckIRC and lists the app partitions. `/parts` shows the
same list.

## Menu

Tap anywhere on the screen, press Fn+MIC, or type `/menu`. Every item also works with
the D-pad and SELECT (D-pad right also opens an item). To go back, tap the title bar or
the Back button at the bottom, or press D-pad left or LAG. If taps land in the wrong place,
run **Calibrate touchscreen** again and tap the exact centre of each cross.
Tap the **top bar** of the chat screen (or type `/windows`) for the window list instead,
and tap the **input line** (or type `/quick`) for quick replies.

- **Server**: pick a network (Undernet, Libera.Chat, OFTC, EFnet, DALnet, Rizon, IRCnet,
  QuakeNet) or type any hostname.
- **Encryption**: turns TLS on or off. It also switches the port between 6667 and 6697.
- **Check certs**: with TLS on, refuse servers whose certificate isn't signed by a known
  authority. Turn it off for servers with self-signed certificates.
- **Port**, **Nick**, **Channels**, **Brightness**.
- **Saved servers**: up to 8 entries (server, port, TLS, nick, channels, passwords).
  Connect to one, replace it with the current settings, rename or delete it.
- **Find channels**: searches channel names and topics (or lists channels with 3+ people
  if you leave the search empty), then tap a result to see its topic and join.
  Also `/list [text]`.
- **Windows and people**: switch windows, close one, or see who's in the channel. Tap a
  name to start a private chat, put the name in your message, or whois them.
- **Quick replies**: saved messages you can send with one tap. Up to 12; they can be
  commands too, e.g. `/away lunch`.
- **Join/part/quit lines**: show or hide them.
- **Ignored people**: hide messages, notices, invites and joins from chosen nicks. You can
  also ignore someone from the people list, or with `/ignore nick` and `/unignore nick`.
- **Alerts**: choose what wakes the screen, lights the blue LED and beeps: highlights and
  private messages (default), every message, or nothing.
- **Alert sound**: off, quiet or loud, through the Media I/O speaker. Ordinary messages beep
  at most every 15 seconds.
- **Log chats to SD card**: writes `/irclogs/<server>/<channel>_<date>.log`. Lines are
  saved every 15 seconds, and before `/exit` or `/reboot`.
- **Read saved logs**: pick a server and a day, and read it on the deck (newest lines first;
  tap the top half for older lines, the bottom half for newer). Also `/logs`.
- **Screen**: dim after a while and then switch the backlight off. Any key or tap wakes
  it (that key isn't typed); highlights and private messages wake it too.

When you come back to a window, a **new messages** line marks where you stopped reading.

The battery level shows in the top bar (`+` while charging). DeckIRC warns at 15% and 5%,
and below 15% the screen dims twice as soon.
- **Reconnect now**, **Disconnect**, **Calibrate touchscreen**, **Full setup**,
  **Exit to Launcher**.

Changes to server, encryption or port are saved and used (with a reconnect) when you
close the menu.

On first start DeckIRC asks you to tap three crosses so touch lines up with the screen.
You can skip it with SELECT and run it later from the menu or with `/touchcal`.

## First start

If no settings are saved, a six-step wizard runs: WiFi network (from a scan), WiFi
password, server/TLS/port, nickname plus an optional NickServ password, channels, and
timezone. Settings are stored in flash (NVS). Run `/setup` at any time to go through it again.

## Keyboard

| Keys | Action |
|---|---|
| Shift + letter | Capital letter |
| Shift + 1..0 | `! @ # $ % ^ & * ( )` |
| Shift + `,` / `.` / `#` | `;` / `:` / `/` |
| **Fn** + Q W E R T Y U I O P | `` ` ~ = + - _ [ ] { } `` |
| **Fn** + A S D F G H J K L | `' " \| \ / ? < > @` |
| **Fn** + Z X C V B N M | `! & * % $ ( )` |
| Fn + `#`, Fn + `.`, or the BOOT button | `/` |
| Fn + MIC (or tap the screen) | Open the menu |
| Fn + 1..0 (or Alt + 1..0) | Jump to window 1..10 |
| Fn + `,` | Page up |
| Fn + DEL | Clear the input line |
| Alt + J / L | Cursor left / right |
| Alt + U / O | Cursor to start / end |
| Alt + I / K | Previous / next line in history |
| Alt + DEL | Delete forward |
| Alt + `,` / `.` | Previous / next window |
| TAB | Complete a nick (press again to cycle) |
| MIC | Jump to the next window with new messages (highlights first) |
| LAG | Back to the bottom of scrollback / cancel in setup screens |

**Sticky modifiers:** tap Shift, Fn or Alt on its own and it applies to the next key only.
You can also hold it. The input prompt shows `S>`, `F>` or `A>` while a modifier is active.

Core buttons: **D-pad up/down** scroll, **D-pad left/right** switch to the previous/next
window, **SELECT** sends, and **L1/R2** page up/down. The POWER button is not used, because
the hardware turns the deck off on a long press.

The top bar shows the window number and name, the topic, the numbers of windows with
unread messages (yellow means a highlight), the battery, the clock and the connection state.

## Commands

```
/join #chan [key]      /part [#chan] [msg]    /close (leave + close window)
/msg nick text         /query nick [text]     /me action
/notice target text    /nick newnick          /topic [text]
/names                 /whois nick            /away [msg]
/raw LINE              /quit [msg]            /connect
/server host [port] [tls|plain]               /wifi (restart WiFi)
/win N  (no N = list)  /clear                 /set [key value]  /save
/setup                 /bright 10-255         /exit   /reboot   /help
```

Any other `/command` is sent to the server as is, so `/mode`, `/kick`, `/invite`, `/list`
and similar all work. Start a line with `//` to send text that begins with `/`.

`/set` keys: `ssid password server port tls nick user realname server_password
nickserv_password channels tz brightness`.

## Notes and limits

- **TLS doesn't verify the server certificate.** The device has no CA bundle, so the
  connection is encrypted but not authenticated.
- Only ASCII is shown. Common UTF-8 punctuation is converted, and other characters show as `?`.
- The client uses internal RAM only (PSRAM stays off, as in Attaky's validated config),
  which is why scrollback is limited.
- Pin and I2C facts: display ST7789 on IO11/13/45/12/10, backlight IO14. I2C runs on IO1
  (SCL) and IO2 (SDA). The keyboard is two AW9523 chips at 0x5A/0x5B, with rows on
  P10-P14 and columns on P00-P04. Buttons and the LED are on the AW9523 at 0x59, the fuel
  gauge is at 0x36, and the SD card uses SPI on IO5/6/7/8.

## License

Public domain ([The Unlicense](LICENSE)): do whatever you like with it.
