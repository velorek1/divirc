# DivIRC

A desktop IRC client in C and SDL2 using Divseed's indexed graphics, bitmap
fonts, floating windows, and nearest-neighbor display scaling. See [NOTICE](NOTICE)
for attribution.

![DivIRC desktop showing the floating quit dialog](docs/divirc-desktop.png)

## Build and run

Requires C11, Make, pkg-config, SDL2 2.0.18+, GLib/GIO, a GIO TLS backend,
and system CA certificates. On Debian or Ubuntu, install
`build-essential pkg-config libsdl2-dev libglib2.0-dev glib-networking ca-certificates`.

```sh
make
./divirc
```

Run `make check` for the headless desktop smoke test.

## Connect and join

1. Open **Servers** (**F2**), select a network, and enter a nickname.
   Click **Connect**. The server console shows the confirmed nickname and
   any registration replies. To use another network, select **Custom** and
   enter the server hostname or IP address and its TLS port (default 6697).
   DivIRC remembers the custom address and port when you click Connect.
2. Open **Channels** (**F4**) to load the server's published channel list.
   Filter by name and scroll with the wheel or Page Up and Page Down.
   Select a row and click **Join**, or double-click the row. For an unlisted
   channel, enter its full name in the field and press Enter.
3. The channel window opens after the server confirms the join. Type a
   message and press Enter to send it. The nick list on the right shows who
   is in the channel and highlights your nickname. Scroll over the list to
   browse it independently of the transcript. Close the window or type `/part`
   to leave. Minimize to keep the channel open in the dock.

| Network | TLS endpoint |
| --- | --- |
| DALnet | `irc.dal.net:6697` |
| IRC-Hispano (ChatHispano) | `irc.chathispano.com:6697` |
| Libera.Chat | `irc.libera.chat:6697` |
| OFTC | `irc.oftc.net:6697` |

DivIRC verifies the server certificate and hostname using the system trust
store. One network and up to six conversation windows can be active at a
time. The directory shows up to 20,000 published entries. Nickname, window
layout, and transcripts are kept for the current run.

## Private messages

Double-click a nickname in a channel's nick list, or enter `/query Nick`
in the server console. Use `/msg Nick message` to open a private window
and send the first message. Incoming messages from other people appear
under their nickname in the dock with an unread marker.

Click a nickname to select and highlight it. Right-click a nickname for **WHOIS** or **Private chat**. WHOIS replies
appear in the server console.

## Desktop controls

The floating Desktop menu is open at launch. **Options** contains switches for sound alerts, message timestamps and clock visibility. Double-click the clock to cycle through seven colors. **Reset layout** restores the original blue. Click **Desktop** in the dock
to hide or reopen it.

- In text fields, use **Left** and **Right** to move the caret, or **Home**
  and **End** to jump to either end. Backspace deletes before the caret
  and Delete removes the character after it. Hold Shift while moving to
  select text, or press Ctrl+A to select the entire field. Ctrl+C copies,
  Ctrl+X cuts, and Ctrl+V pastes from the system clipboard.
- **Ctrl+Plus** and **Ctrl+Minus** zoom text in the active conversation, server console, Channel List, or Help window. Conversation zoom also scales its nick list and input.
- **F3** opens the server console. Use Up and Down to recall submitted commands from the current run. Down past the newest command restores your draft. Commands include `/list [#channel]`,
  `/join #channel`, `/nick [nickname]`, `/whois nickname`, and `/help`.
- **F8** opens Display. Choose from 800×600, 960×600, 1024×768, 1280×720,
  1280×800, 1600×900, or 1920×1080.
- Drag windows by their title bars. Resize the console and channel windows
  from their lower-right corners, or double-click a title to maximize or
  restore. Use the dock to raise or reopen a window.
- **F1** opens controls, **F9** resets the window arrangement,
  **Alt+Enter** toggles fullscreen, and **Escape** opens the quit dialog.
  Press Tab or Shift+Tab to switch between Yes and No, and Enter to confirm.
  Drag its title bar to move it. Escape closes the dialog.


A short chime plays for incoming messages in an unfocused channel or
private chat, including when DivIRC is in the background. **Sound alerts**
under Desktop > Options is on by default and remembers your choice. The
menu’s **Exit DivIRC** item opens the quit confirmation.

Drag across received or sent text in any conversation or Status to select it. Press Ctrl+C, or right-click and choose Copy.

Click in an editable text field to place the caret, drag across text to select it, or double-click to select the entire field. Right-click for Cut, Copy, Paste and Select all.

Click the **USERS** heading in the Channel List to sort by participant count. Click again to reverse the order. The Options window can also show or hide grey local-time timestamps at the end of channel and private messages. Timestamps are enabled by default and the setting is remembered.
