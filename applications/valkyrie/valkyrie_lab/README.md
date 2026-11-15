# ValkyrieLAB

A one-button remote switch for the ESP32's ValkyrieLAB WiFi portal.

## What it does

After the standard "is an ESP32 running Valkyrie ESP32 Firmware connected"
check every Valkyrie ESP32 app does (same UART probe/settings screen as
Valkyrie Portal, ValkyrieHub, etc.), ValkyrieLAB shows a single screen:

```
      ValkyrieLAB Launcher
    Connect PC to WiFi:
  ValkyrieLAB  (Pass: 88888888)
       192.168.4.1
        [OK] Start
```

(the IP line is drawn bold/large - it's the actual address to browse
to once connected, not a fixed literal; it'll track wherever the
ESP32's AP IP ends up.)

Pressing OK sends `[LAB/START]` (or `[LAB/STOP]` if it's already
running) to the ESP32 and flips the button's label once the ESP32
acknowledges it. On (re)connect, ValkyrieLAB asks the ESP32 with
`[LAB/STATUS]` so the button always reflects reality, including if the
portal was left running from a previous session.

This app is *only* the switch. Starting the portal stands up a WiFi AP
(`ValkyrieLAB`) and a web server entirely on the ESP32 - closing ValkyrieLAB (or
disconnecting the Flipper from the ESP32 altogether) does not stop it.
It keeps serving until ValkyrieLAB sends `[LAB/STOP]` or the ESP32 loses
power. Deliberately **not** persisted: a power cycle always comes back
to "off, waiting for a command", it never auto-resumes on boot even if
the portal was left running (same as `valkyrie_csi.cpp`'s web UI toggle).

If the connected ESP32 is an S2 board, ValkyrieLAB is compiled out there
(see "Not supported on S2" below) - `[LAB/STATUS]` comes back as an
error instead of a status, and ValkyrieLAB shows a short "not supported"
screen instead of the Launcher.

## ESP32 side

Implemented in `Valkyrie_ESP32_FW/valkyrie_lab.cpp` (`ValkyrieLab::begin/loop/
handleCommand`), wired into `Valkyrie_ESP32_FW.ino` alongside the other
subsystems. The page it serves is `Valkyrie_ESP32_FW/valkyrielab_page.h` - the
provided `valkyrie-lab.html` embedded verbatim as a PROGMEM string and
served at every path (`/` and 404s alike) via a plain `WebServer` on
port 80. See that file's header comment if the source page ever needs
regenerating.

**Known limitation:** `valkyrie-lab.html` references a local
`assets/js/flipper-rpc.js` and a `cdnjs.cloudflare.com` script, plus
links to sibling pages (`index.html`, `wallpaper-painter.html`, ...)
that live on VALKYRIE_WEB, not on the ESP32. None of those are bundled here
- only the one HTML file the app was asked to push. The page's static
layout renders fine over ValkyrieLAB; anything that depends on those other
files won't load unless the client also has real internet access.
(Replacing the page's WebSerial/USB transport with a WiFi path through
the ESP32 itself is tracked separately and is not part of this app.)

### Not supported on S2

`config.h`'s `VALKYRIE_HAS_LAB` gates the whole feature off on the
ESP32-S2 specifically - it doesn't have enough free RAM left over
(after WiFi + the rest of the firmware) to reliably run the AP + web
server + the ~100KB embedded page. On S2, `valkyrie_lab.cpp` compiles to a
stub: `[LAB/STATUS]`, `[LAB/START]` and `[LAB/STOP]` all just reply
`[LAB/<CMD>/ERROR]NOLAB` instead of doing anything.

This is a single, easily-reversible switch: flip `VALKYRIE_HAS_LAB` back to
`1` for S2 in `config.h` (matching the `#if defined
(CONFIG_IDF_TARGET_ESP32S2)` pattern already used there for
`VALKYRIE_HAS_BLE`) if a future change frees up enough RAM for it to fit.
Every other supported chip (classic/C3/C5/C6/S3) keeps full
functionality regardless of this flag.

## Flipper side

Standard Valkyrie ESP32 app skeleton (`app.h`/`main.c`/`esp_at.c`/
`valkyrie_splash.c`/`connect_settings.c`/`message_view.c`, all following the
same shape as Valkyrie Portal's), plus one new file: `launcher_view.c`, the
single-screen view described above. `message_view.c` also carries the
"ValkyrieLAB Unsupported" screen shown when `[LAB/STATUS]` comes back with
`NOLAB` (S2 boards - see above).
