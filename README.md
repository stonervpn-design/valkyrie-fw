<div align="center">
  <h1> Valkyrie v2.0</h1>
  <p><em>A custom Flipper Zero firmware built for automotive research and advanced ESP32 manipulation.</em></p>
  <p>
    <a href="https://valkyrie.github.io/valkyrie-web/">Full User Guide</a>
    &nbsp;·&nbsp;
    <a href="https://valkyrie.github.io/valkyrie-web/screenshots/screenshots.html">SCREENSHOTS!</a>
    &nbsp;·&nbsp;
    <a href="https://valkyrie.github.io/valkyrie-web/fap-compiler.html">FAP Compiler</a>
    &nbsp;·&nbsp;
    <a href="mailto:valkyriecustomfirmware@gmail.com">Support</a>
    &nbsp;·&nbsp;
    <a href="https://www.github.com/SamMichaelINC/Valkyrie">View Legacy v1.0</a>
  </p>
</div>

---

## What is Valkyrie?

Valkyrie is a fully custom Flipper Zero firmware that extends the official release
with deeper security tools, a smarter file browser, enhanced Sub-GHz analysis,
a full suite of ESP32 companion apps, and a polished system-wide experience.
It is designed around three goals: **security**, **usability**, and **deeper
RF tooling**. I've used a fresh push for this version because you dont need to
know that it took me 126 tries (and 56 versions) to get the Web Flasher to work.

---

## Highlights

| Feature | Description |
|---|---|
| **Sub-GHz** | Completely overhauled Sub-GHz app with all new features like Modulation Analyzer, RF Jammer and Garage Door Remote all included! |
| **Valkyrie ESP32 App Suite** | A full suite of companion apps that turn a wired ESP32 into a WiFi/BLE/HTTP extension of your Flipper — see below |
| **PIN Lock System** | Configurable attempt limits, auto-lock timer, and an On Exceed lock action |
| **Disconnect on Lock** | Individually toggle BLE, GPIO, and USB disconnection when the screen locks |
| **Valkyrie File Browser** | SD card browser with Favorites, firmware install, and app launch — replaces the stock Archive |
| **Modulation Analyzer** | Valkyrie-exclusive: find what modulation an unknown device uses, then open the Receiver pre-configured for it |
| **Waterfall Display** | Scrolling signal history alongside the live RSSI view — great for spotting intermittent bursts |
| **RAW Waveform Editor** | Trim Sub-GHz RAW captures in-app without leaving the device |
| **Protocol Filters** | Enable/disable individual Sub-GHz protocols — fewer active protocols = faster, more accurate decoding |
| **Bounce-Scroll Text** | System-wide: labels too long to fit bounce left and right rather than truncating — works in every menu |
| **Custom Wallpaper** | Multiple 128×64 XBM wallpapers stored in `/ext/wallpapers/`, switchable from Valkyrie Settings; a default is auto-generated if none exist |
| **First-Boot Wizard** | Guided setup for device name and PIN on every fresh install |

---

## Valkyrie ESP32 App Suite

Wire a cheap ESP32 dev board to your Flipper's GPIO header (four jumper
wires — no special adapter) and these apps turn it into a WiFi, Bluetooth,
and internet extension of your Flipper. All of it runs on top of a separate
companion firmware, **Valkyrie ESP32 Firmware**, flashed once to the ESP32 itself.

| App | What it does |
|---|---|
| **ValkyrieHub** | The main control hub — WiFi recon and attacks, BLE scanning and tag detection, an HTTP/WebSocket bridge, the ValkyrieScript engine, and a raw Terminal |
| **ValkyrieLAB** | Opens a full browser control page hosted directly on the ESP32 — no USB, no PC. See below. |
| **Valkyrie ESP32 Detector** | Diagnostic tool — scans every GPIO pin pair and baud rate to identify a connected ESP32 and confirm your wiring |
| **Valkyrie ESP32 Flasher** | Flash Valkyrie ESP32 Firmware onto a connected board directly from the Flipper — no PC, no browser, no files to download |
| **Valkyrie Update Downloader** | Checks GitHub for newer Valkyrie and Valkyrie ESP32 Firmware releases, downloads them over the ESP32 bridge, and hands off to install |
| **Valkyrie File Downloader** | App Catalog browsing/installs, GitHub repo installs, and resumable URL/file downloads — all over the ESP32 bridge |
| **Valkyrie ESP32 Terminal** | A focused live-terminal companion — streaming console, quick command send, and per-session logs saved to your SD card |
| **Valkyrie Portal** | A configurable, consent-based lead-capture WiFi captive portal with QR join and auto-detected field logging |
| **Valkyrie Chameleon** | BLE bridge between the Flipper and a Chameleon Ultra, relayed over the ESP32's BLE stack |

> **Legal notice:** WiFi/BLE reconnaissance and attack commands are gated
> behind a single Attacks toggle intended for authorized security testing and
> research only. Know your local telecommunications regulations before
> transmitting anything.

Source code, releases, and full board wiring for the ESP32 side live in a
separate repository: **[github.com/Valkyrie/Valkyrie_ESP32_FW](https://github.com/Valkyrie/Valkyrie_ESP32_FW)**.
The complete walkthrough for every app above — menus, commands, and board
compatibility — is in `ValkyrieESP32_Help.html`, also linked from the
[Full User Guide](https://valkyrie.github.io/valkyrie-web/).

### ValkyrieLAB — browser control, entirely over WiFi

**ValkyrieLAB** works differently from the rest of the suite above: instead of an
on-device menu, opening it starts a `ValkyrieLAB` WiFi hotspot (password
`88888888`) that any phone, tablet, or laptop can join, then serves its
control page from the ESP32 itself at `http://192.168.4.1/` (most devices
can also reach it at `http://valkyrielab.local/` — handy, but the IP is the one
that always works, so use it if the name doesn't resolve). No PC, no USB
cable, no separate app to install — join the hotspot, open that address in
a browser, and it's a two-tab control panel:

- **ESP32 tab** — the same WiFi/BLE/GPS/IR/SubGHz/AI command console as
  ValkyrieHub above, now driven over WiFi (HTTP + WebSocket) instead of a menu.
- **Flipper tab** — dashboard, file browser, a live screen mirror with
  remote D-pad input, NFC tools, a Paint canvas, a community showcase, a
  remote FAP compiler, a pulse plotter, a Sub-GHz signal viewer, and
  settings (clock sync, reboot) — all tunneled over WiFi through the ESP32
  to a small companion service that ValkyrieLAB itself runs (the Valkyrie Remote
  protocol, "FLPR" — not stock Flipper RPC). That means the **ValkyrieLAB app
  has to stay open on the Flipper** for this tab to work, not closed —
  closing it, or the Flipper losing power or its UART connection to the
  ESP32, disconnects the page, which says so clearly if it happens. There's
  no CLI terminal on this tab.

Both tabs reconnect automatically if the WiFi link drops. Every browser on
the `ValkyrieLAB` network reaches the same page, so this also works as a way to
hand a teammate control without handing over the physical devices.

---

## Automotive & RF Research

Valkyrie is primarily intended for **automotive security research**, including key fob
analysis, signal capture, tyre-pressure sensor monitoring, and remote-access
system investigation. The Sub-GHz app ships with protocol decoders and encoders
for the following manufacturers and systems — all within the 315 MHz, 433 MHz,
and 868 MHz bands commonly used in automotive applications.

> **Legal notice:** This functionality is intended for research on systems you
> own or have explicit authorisation to test. Always comply with your local
> radio and telecommunications regulations.

### Automotive Protocols

| Manufacturer | Protocol | Frequency | Mod | Encoder | Decoder | CRC |
|---|---|---|---|:---:|:---:|:---:|
| VAG (VW / Audi / Skoda / Seat) | VAG GROUP | 433 MHz | AM | ✓ | ✓ | — |
| Porsche | Porsche AG | 433 / 868 MHz | AM | ✓ | ✓ | — |
| PSA (Peugeot / Citroën / DS) | PSA GROUP | 433 MHz | AM/FM | ✓ | ✓ | ✓ |
| Ford | Ford V0 | 315 / 433 MHz | AM | ✓ | ✓ | ✓ |
| Ford | Ford V1 | 315 / 433 MHz | FM | ✓ | ✓ | ✓ |
| Ford | Ford V2 | 315 / 433 MHz | FM | ✓ | ✓ | — |
| Ford | Ford V3 | 315 / 433 MHz | AM/FM | ✓ | ✓ | — |
| Fiat | Fiat SpA | 433 MHz | AM | ✓ | ✓ | ✓ |
| Fiat | Fiat V0 (type 0) | 315 / 433 MHz | AM | ✓ | ✓ | ✓ |
| Fiat | Fiat V1 (Hitag2 BCM) | 315 / 433 MHz | AM | ✓ | ✓ | — |
| Fiat | Fiat V2 (Hitag2) | 315 / 433 MHz | AM | ✓ | ✓ | — |
| Fiat | Marelli / Delphi | 433 MHz | AM | ✓ | ✓ | ✓ |
| Renault (older models) | Marelli | 433 MHz | AM | ✓ | ✓ | — |
| Renault | Renault V1 | 315 / 433 / 868 MHz | AM | ✓ | ✓ | — |
| Mazda | Siemens 5WK49365D | 315 / 433 MHz | AM/FM | ✓ | ✓ | ✓ |
| Mazda | Mazda V0 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V0 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V1 | 315 / 433 MHz | AM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V2 | 315 / 433 MHz | AM/FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V3 / V4 | 315 / 433 MHz | AM/FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V5 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA/HYU V6 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Kia / Hyundai | KIA V7 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Subaru | Subaru | 433 MHz | AM | ✓ | ✓ | — |
| Suzuki | Suzuki | 433 MHz | FM | ✓ | ✓ | ✓ |
| Mitsubishi | Mitsubishi V0 | 868 MHz | FM | ✓ | ✓ | — |
| Mitsubishi | Mitsubishi V0-a | 433 MHz | FM | ✓ | ✓ | ✓ |
| Honda | Honda Type A / B | 433 MHz | FM (custom) | ✓ | ✓ | — |
| Honda | Honda Static | 433 MHz | AM | ✓ | ✓ | — |
| Chrysler / Dodge / Jeep | FOBIK GQ43VT | 315 / 433 MHz | AM | ✓ | ✓ | — |
| Starline | Star Line | 433 MHz | AM | ✓ | ✓ | — |
| Scher-Khan | Scher-Khan | 433 MHz | FM | ✓ | ✓ | — |
| Scher-Khan | Magic Code PRO1 / PRO2 | 433 MHz | FM | ✓ | ✓ | ✓ |
| Sheriff | Sheriff CFM ZX750 / ZX930 | 433 MHz | AM | ✓ | ✓ | — |
| GM / Chevrolet | GM | 315 / 433 MHz | AM | ✓ | ✓ | — |
| Toyota | Toyota | 315 / 433 MHz | AM | ✓ | ✓ | — |

### Gate & Access Control Protocols

| Protocol | Frequency | Mod | Encoder | Decoder | CRC |
|---|---|---|:---:|:---:|:---:|
| Keeloq | 315 / 433 / 868 MHz | AM | ✓ | ✓ | — |
| Nice FLO | 433 MHz | AM | ✓ | ✓ | — |
| Nice FloR-S | 433 MHz | AM | ✓ | ✓ | ✓ |
| CAME | 315 / 433 MHz | AM | ✓ | ✓ | — |
| CAME TWEE | 433 MHz | AM | ✓ | ✓ | — |
| CAME Atomo | 433 MHz | AM | ✓ | ✓ | — |
| Faac SLH | 433 / 868 MHz | AM | ✓ | ✓ | — |
| Genius (Faac SLH family) | 433 / 868 MHz | AM | ✓ | ✓ | — |
| Holtek | 433 MHz | AM | ✓ | ✓ | — |
| Holtek HT12x | 433 MHz | AM | ✓ | ✓ | — |
| Somfy Telis | 433 MHz | AM | ✓ | ✓ | ✓ |
| Somfy Keytis | 433 MHz | AM | ✓ | ✓ | ✓ |
| Alutech AT-4N | 433 MHz | AM | ✓ | ✓ | ✓ |
| Keyfinder | 433 MHz | AM | ✓ | ✓ | — |
| KingGates Stylo4k | 433 MHz | AM | ✓ | ✓ | — |
| Beninca ARC | 433 MHz | AM | ✓ | ✓ | — |
| Hormann HSM | 433 / 868 MHz | AM | ✓ | ✓ | — |
| Marantec | 433 MHz | AM | ✓ | ✓ | ✓ |
| Marantec24 | 433 MHz | AM | ✓ | ✓ | ✓ |
| Nord ICE | 433 MHz | AM | — | ✓ | — |
| Allstar / Firefly | 315 MHz | AM | — | ✓ | — |
| Ditec GOL4 | 433 MHz | AM | — | ✓ | — |
| Prastel | 315 / 433 MHz | AM | — | ✓ | — |

### General RF Protocols

| Protocol | Frequency | Mod | Encoder | Decoder | CRC |
|---|---|---|:---:|:---:|:---:|
| Princeton | 315 / 433 MHz | AM | ✓ | ✓ | — |
| Linear | 315 MHz | AM | ✓ | ✓ | — |
| LinearDelta3 | 315 MHz | AM | ✓ | ✓ | — |
| GateTX | 433 MHz | AM | ✓ | ✓ | — |
| Security+ 1.0 | 315 MHz | AM | ✓ | ✓ | — |
| Security+ 2.0 | 315 MHz | AM | ✓ | ✓ | — |
| Chamberlain Code | 315 MHz | AM | ✓ | ✓ | — |
| MegaCode | 315 MHz | AM | ✓ | ✓ | — |
| Mastercode | 433 MHz | AM | ✓ | ✓ | — |
| Dickert MAHS | 433 MHz | AM | ✓ | ✓ | — |
| SMC5326 | 433 MHz | AM | ✓ | ✓ | — |
| Phoenix V2 | 433 MHz | AM | ✓ | ✓ | — |
| Doitrand | 433 MHz | AM | ✓ | ✓ | — |
| Hay21 | 433 MHz | AM | ✓ | ✓ | — |
| Revers RB2 | 433 MHz | AM | ✓ | ✓ | — |
| Roger | 433 MHz | AM | ✓ | ✓ | — |

<details>
<summary>Column guide</summary>

| Column | Meaning |
|---|---|
| **Mod** | Radio modulation — AM = OOK/ASK, FM = FSK |
| **Encoder** | Valkyrie can transmit / replay signals in this protocol |
| **Decoder** | Valkyrie can receive and decode signals in this protocol |
| **CRC** | Protocol includes a checksum — decoded frames are validated |

</details>

---

## Full User Guide

The complete guide covers every feature in detail — first-boot setup, all Valkyrie
Settings options, the Valkyrie File Browser, the Sub-GHz toolset, the Valkyrie ESP32
App Suite, firmware updates, and lockout recovery.

**[→ Open the Full User Guide](https://valkyrie.github.io/valkyrie-web/)**

*(The guide is an HTML file hosted on GitHub Pages. You can also find it in
this repository as `Valkyrie_Help.html`, and the ESP32-specific guide as
`ValkyrieESP32_Help.html` — open either locally in any browser.)*

---

## Run Any Flipper App — FAP Compiler

Want to run a third-party Flipper app that isn't bundled with Valkyrie? Paste
its GitHub URL into the **[FAP Compiler](https://valkyrie.github.io/valkyrie-web/fap-compiler.html)**
and it builds a `.fap` against Valkyrie v2.0 for you — no local toolchain
install, no GitHub account or login needed.

---

## Installing Valkyrie

> ### ⚠️ Flash the right file — do this and you will not brick your Flipper
>
> Valkyrie ships in two builds — **`auto`** (automotive) and **`gates`** (gate/garage). Pick **one**. Within that build, **which package you flash depends on whether your Flipper is already on Valkyrie's Full BLE stack:**
>
> | Your situation | Flash this | Why |
> |---|---|---|
> | **First Valkyrie install**, or coming from stock / Momentum / Unleashed / any other firmware | **`valkyrie-v2.1-<build>-fullble.tgz`** | Installs the firmware **and** swaps your BLE radio to the Full stack Valkyrie needs. Do this **once**. |
> | **Already running Valkyrie v2.1.x** (so you're already on the Full stack) | **`valkyrie-v2.1-<build>.tgz`** | Radio-less update — firmware only, never touches the radio. Faster, zero stack-swap risk. **This is most updates.** |
> | qFlipper **DFU recovery**, or you know you're on the Full stack | `valkyrie-v2.1-<build>.dfu` | Raw core image, radio-less. |
> | Just the Full BLE stack on its own | `valkyrie-fullble-stack.tgz` | Standalone Light → Full stack swap. |
>
> Replace `<build>` with `auto` or `gates`. **Not sure which stack you're on?** Check **Settings → System → Device Info** (or qFlipper's info panel): a **Full** radio stack reads ~**152 KB**. If in doubt, flash the **`-fullble`** file — it is safe and puts you in the right state.
>
> #### The don't-brick checklist (matters most for a `-fullble` / stack-swap flash)
>
> 1. **Battery ≥ 50%, and keep the Flipper on USB power for the whole flash.** A BLE-stack swap runs through the radio's FUS and **must not lose power or be interrupted** — that is the one thing that genuinely bricks a device.
> 2. **Don't touch it during the update.** A `-fullble` flash reboots into FUS and back; the screen can look frozen for **1–2 minutes**. Leave it alone until it reboots to the Valkyrie desktop on its own.
> 3. **Don't unplug, press buttons, or let it sleep / power off** mid-update.
> 4. **Use a current tool** — the Web Installer, or **qFlipper v1.3.3+**.
> 5. **One build only** — flash `auto` **or** `gates`; never mix packages from both.
> 6. **Let the download finish** — a truncated `.tgz` fails the update; re-download if unsure.
>
> ⚠️ **Do not flash the `-fullble` / `fullble-stack` bundles from v2.1.4 or earlier** — they could brick on the Light → Full swap. Use **v2.1.5 or later** (the radio-less `.tgz` / `.dfu` from older releases were never affected).
>
> **If a flash ever goes wrong, your Flipper is recoverable** — see [If your Flipper won't boot after flashing](#if-your-flipper-wont-boot-after-flashing).

### Via Web Installer (recommended)

Install Valkyrie directly from your browser — no software required.

**[→ Open the Valkyrie Web Installer](https://valkyrie.github.io/valkyrie-web/flasher.html)** `Recommended`

1. Open the link above in **Chrome** or **Edge** on desktop.
2. Connect your Flipper Zero via USB.
3. Click **Connect Flipper** and select your device.
4. Click **Install Now** — the installer downloads and transfers the firmware automatically.
5. Your Flipper reboots and runs the Valkyrie Setup Wizard.

> Supports **Standard Update** (Flipper on, normal mode) AND **DFU Recovery** (Flipper unresponsive / screen off).

---

### Via qFlipper

1. Connect your Flipper to your computer via USB.
2. Open **qFlipper** (v1.3.3 or later).
3. Click **Install from file** and select the Valkyrie `.tgz` for your build — `-fullble` for a first install / coming from another firmware, or the plain radio-less `.tgz` if you're already on Valkyrie v2.1.x (see the table above).
4. qFlipper flashes the firmware and copies resources automatically. **Leave it on USB power and don't touch it until it reboots** — a `-fullble` flash swaps the BLE stack and can look frozen for a minute or two.
5. The Flipper reboots. On first boot the Valkyrie Setup Wizard runs.

### Via SD card (Valkyrie File Browser)

1. Copy the firmware update files (the folder with `update.fuf`) to your SD card.
2. Open **Valkyrie File Browser** from the desktop (Down button or any configured shortcut).
3. Navigate to the `.fuf` file, press OK, and select **Install**.
4. The updater launches and the device restarts to apply the update.

### Via Valkyrie Update Downloader (already have an ESP32 wired up?)

If you already have an ESP32 running Valkyrie ESP32 Firmware connected to your
Flipper's GPIO header, **Valkyrie Update Downloader** can check GitHub and install
a new Valkyrie release entirely on-device — no PC or SD card swap needed.

1. Open **Valkyrie Update Downloader** and select **Valkyrie Custom Firmware**.
2. If an update is available, press **Download**, then **Install** once it finishes.
3. The device restarts automatically to apply it. Not ready yet? Press **Later** — the download stays on your SD card and a **Restart** button installs it whenever you come back.

> **After an update:** The Valkyrie Setup Wizard runs once on the first boot.
> Your PIN, name, settings, and saved files are all preserved.

---

### If your Flipper won't boot after flashing

A failed flash is **recoverable** — the USB bootloader is always intact (the firmware never locks it). If the screen stays black, Bluetooth is dead, or it won't boot past the logo:

1. **Enter DFU mode:** hold **LEFT + BACK** together for ~30 seconds, then release **BACK** while still holding **LEFT**, until the screen shows the blue DFU state.
2. Open **qFlipper** — it detects the device and offers **Repair**. Let it reinstall the bootloader, radio stack, and firmware (keep it on USB power; don't interrupt).
3. Once it boots again, flash **v2.1.5 or later** using the table above.

> If qFlipper doesn't see the device, use a known-good **data** USB cable (not charge-only) and a different port, then repeat the DFU button hold.

---

## Desktop Quick Reference

| Button | Action |
|---|---|
| **↑ Up (short)** | Lock Menu (lock / power off / reboot) |
| **↑ Up (hold)** | Lock screen immediately |
| **↓ Down (short)** | Valkyrie File Browser |
| **↓ Down (hold)** | Toggle clock freeze |
| **← Left (short/hold)** | Configurable Favorite (default: FFB) |
| **→ Right (short/hold)** | Configurable Favorite (default: FFB) |
| **OK (hold)** | Configurable Favorite (default: FFB) |
| **OK (short)** | Open App Menu |

Configure the Favorite slots in **App Menu → Settings → Valkyrie Settings → Favorite Apps**.

---

## Locked Out?

If you have exhausted your PIN attempts and cannot access the device, email us:

**valkyriecustomfirmware@gmail.com**

Include a description of what happened and how you became locked out.

---

## Repository Structure

```
Valkyrie_Help.html      ← Complete user guide (open in any browser)
ValkyrieESP32_Help.html   ← Valkyrie ESP32 App Suite guide (open in any browser)
README.md            ← This file
```

---

<div align="center">
  <sub>Valkyrie v2.0 &nbsp;·&nbsp; valkyriecustomfirmware@gmail.com<br>
Michael Joyce, also known as <b>AussieMike86</b>
  </sub>
</div>

---

<div align="center">
  <sub>Support the project</sub><br><br>
  <a href="https://buymeacoffee.com/valkyrie"><img src="docs/badges/buymeacoffee.png" alt="Buy Me a Coffee" height="40"></a>
  &nbsp;&nbsp;
  <a href="https://ko-fi.com/valkyrie"><img src="docs/badges/kofi.png" alt="Ko-fi" height="40"></a>
  &nbsp;&nbsp;
  <a href="https://boosty.to/valkyrie"><img src="docs/badges/boosty.png" alt="Boosty" height="40"></a>
  &nbsp;&nbsp;
  <a href="https://patreon.com/Valkyrie"><img src="docs/badges/patreon.png" alt="Patreon" height="40"></a>
</div>
