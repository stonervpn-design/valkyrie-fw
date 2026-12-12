# BLE Vuln Hunt — Design

**Date:** 2026-12-12
**Extends:** 2026-12-12-ble-central-attack-app-design.md (the BLE Central fap)
**Scope size:** small/medium extension of an existing, already-designed app.

## Intent / why
Add a one-tap **Vuln Hunt** against a selected, connected BLE peer, run from inside
the BLE Central app (`applications/system/ble_central/`), on the user's own authorized
hardware. It turns the manual explorer into an automated security read-out: what is
reachable, what leaks, what is writable without authentication, and which services are
inherently dangerous (OTA/DFU, vendor command endpoints).

## Goals
- Passive audit by default: connect → enumerate → read every readable characteristic →
  classify → ranked findings report saved to SD. No writes; safe on any target.
- Active probe as an explicit opt-in behind a confirm: round-trip writes (write back the
  exact bytes read, never novel payloads) to CONFIRM auth-free write access, plus CCCD
  toggling. Never runs by accident.
- Findings ranked High/Med/Low/Info with the characteristic handle and a short reason.

## Non-goals / anti-goals
- No exploitation, no payload crafting, no novel writes (active probe only round-trips
  values already present). No brute force. No pairing/bonding bypass (the app is Just
  Works only; "reachable without pairing" is observed, not attacked).
- Not a CVE scanner; it reasons from GATT structure + permissions, not a vuln database.

## Approach (chosen)
Mirror the app's existing shape: a **pure, host-tested analyzer** + one scene, reusing the
worker engine for the I/O. Considered alternatives: (a) do everything in the scene with
inline central calls — rejected, not testable and duplicates engine logic; (b) a separate
fap — rejected, the explorer context (connected peer, tree) is exactly what's needed.

### Pure layer — `engine/bce_vulnscan.{h,c}` (host-tested)
- `typedef struct { uint8_t addr_type; bool has_name; bool has_appearance; } BceLinkFacts;`
- `typedef enum { BceVulnInfo, BceVulnLow, BceVulnMed, BceVulnHigh } BceVulnSeverity;`
- `typedef struct { BceVulnSeverity sev; uint16_t handle; char text[64]; } BceVulnFinding;`
- `size_t bce_vulnscan_run(const BceDevice* dev, BceLinkFacts lf, BceVulnFinding* out, size_t max);`
  Pure function over the already-populated tree; returns count, findings sorted High→Info.

Risk signatures (UUID + permission reasoning):
- Nordic DFU/OTA service `0xFE59` present → High ("OTA/DFU control point reachable"); writable → High.
- Nordic UART `6E400001-B5A3-F393-E0A9-E50E24DCCA9E` (+ RX writable) → Med/High ("vendor UART command surface").
- Any 128-bit vendor service with a writable char → Med ("vendor command endpoint").
- Any readable char reached (no pairing) → the link is open: writable chars (props & 0x0C)
  → Med "auth-free writable"; control-point-shaped (128-bit, or DFU) → High.
- Device Information `0x180A`: manufacturer `0x2A29`, model `0x2A24`, fw `0x2A26`,
  serial `0x2A25` → Info/Low "information disclosure" with the value read.
- Notify/indicate chars (props & 0x30) → Low "unencrypted notifications".
- `addr_type` public/static-random → Low "trackable address"; `has_name`/`has_appearance` → Info.

### Engine support (`engine/bce_engine`)
- `bce_engine_vuln_read_all(e)` — worker iterates every readable char, blocking-reads each
  into the tree, fires `BceEvtVulnReadDone`.
- `bce_engine_vuln_probe(e)` — worker round-trip-writes each writable char with the exact
  bytes currently cached (idempotent), collects handles that accepted the write, fires
  `BceEvtVulnProbeDone`; the accepted-handle list is read back via
  `bce_engine_vuln_confirmed(e, idx, &handle)` / `bce_engine_vuln_confirmed_count(e)`.
- New events added to `BceEngineEvent`.

### Scene — `scenes/ble_central_scene_vuln.c`
- Reached from the connected-device menu (new "Vuln Hunt" item), requires enumerated tree.
- Passive: on enter → `vuln_read_all`; on `BceEvtVulnReadDone` → build `BceLinkFacts`
  (addr_type from `sel_addr_type`, has_name from `sel_profile_name`/scan name), run
  `bce_vulnscan_run`, render ranked findings in the text box, save `<addr>-<ts>.vuln.txt`
  to `/ext/apps_data/ble_central/`.
- Active probe: a menu action "Active probe (writes!)" → a confirm (widget with Yes via a
  button, Back = cancel) → `vuln_probe` → on `BceEvtVulnProbeDone` append
  "CONFIRMED auth-free write: handle 0xXXXX" High findings and rewrite the report.

## Constraints (inherited)
- Full BLE stack only (gated already). Callbacks stay short/non-blocking; all central I/O
  on the worker. CRLF strip on UNC writes. Builds for gates AND auto. TDD; pristine output.
- `BceVulnFinding.text` is fixed 64 B (snprintf-truncated) — no heap in the finding list.

## Left to the builder
- Exact finding wording and the High/Med cutoffs per signature (table in bce_vulnscan.c).
- Report layout (reuse the capture formatter's style).
