# Automotive rolling-emulation audit

Authoritative record of which automotive SubGHz protocols in this firmware do
**full rolling emulation** (advance the counter, re-encrypt/re-authenticate,
persist) versus which are **replay-only**, and *why*. The governing rule:

> A protocol must do full rolling emulation **unless** it is a static/fixed code,
> or we cannot obtain its cipher **and** key. The exemption test is
> **"can we get the key?"** — not "is the cipher strong?". KeeLoq and Hitag2 are
> both forgeable because the key is obtainable (dictionary / correlation attack).

## Status by protocol

| Protocol | Status | Cipher / why |
|---|---|---|
| fiat_v1 | ✅ full rolling | Hitag2 BCM authenticator; key via `valkyrie_hitag2_hell` / `fiat_sat.py` |
| fiat_v2 | ✅ full rolling | Hitag2 (Marelli/FCA); `enc_fiat_v2` recomputes hop from a known/recovered key |
| hitag2 (103-bit USENIX) | ✅ full rolling | Hitag2; `enc_hitag2` rebuilds the 103-bit frame, rolls the 28-bit counter |
| ford_v1 | ✅ full rolling | reversible scramble + CRC16, **no secret key** (`enc_ford_v1` advances cnt) |
| land_rover_v0 | ✅ full rolling | linear checksum, no key |
| psa (seed-based) | ✅ full rolling | TEA/XTEA with transmitted seed + recovered BF1/BF2 keys |
| kia_hyu_v0 + porsche/honda/subaru/hyundai fixes | ✅ full rolling | counter advance corrected 2026-12 |
| **Opel (Hitag2 generation)** | ✅ **full rolling** | Modern Opel (Vectra C / Astra H) **is Hitag2** and decodes as **Fiat V1** — key recoverable from captures (see below). Routes through `enc_fiat_v1`; no new code. |
| opel_v1 (older Vectra B) | ⛔ replay | 60-bit, fixed 0x978EFE header, non-Hitag2; no public GM/Opel key |
| peugot_v0 | ⛔ replay | older PSA: `FFAD` + 64-bit payload, **no transmitted seed** → distinct from the solved seed-based PSA; key not obtainable (ciphertext-only 64-bit block) |
| ford_v3 | ⛔ replay | modern Ford (~2015+) proprietary rolling code; key in fob silicon; no off-air attack |
| mic6sc2 | ⛔ replay | unidentified "MIC" MSOP-10 chip; cipher never reversed; **not** KeeLoq (plaintext counter sent separately) |
| mercedes / mercedes_v1 | ⛔ replay | FBS3 SmartKey, proprietary NEC/Renesas MCU; never broken off-air |
| bmw_cas3 | ⛔ replay | AES PPM; no off-air attack; only physical CAS-EEPROM + key-programmer (clones, doesn't forge) |
| toyota / toyota_v0 / opel_mokka | ⛔ replay | HITAG-AES / proprietary |

## Key research anchor

Garcia, Oswald, Kasper, Pavlidès — *"Lock It and Still Lose It: On the (In)Security
of Automotive Remote Keyless Entry Systems"*, USENIX Security 2016. Names Alfa Romeo,
Chevrolet, **Opel**, **Peugeot**, **Ford** (older gen), Lancia, Renault as Hitag2-RKE;
48-bit key recoverable from **4–8 eavesdropped rolling codes** in ~1 minute. This is
why the Hitag2-family entries above are forgeable — the key comes from the fob's own
transmissions, no secret needed up front.

Mercedes appears there only as a ~2000 **fixed-code** car; BMW is absent from the
Hitag2 list (it migrated to AES RKE). RollBack (Black Hat USA 2022, arXiv:2210.11923)
and the DEF CON 27 Ford counter-reset work describe the only key-free path for the
proprietary-hop class (ford_v3 etc.): resync/replay, which the replay encoders already
cover.

## Opel key recovery (worked example, 2026-12-28)

Proven on a real public capture (`KaraZajac/KAT-Recordings` `opel/2008_opel_vectra.sub`),
which decodes as **Fiat V1** (Hitag2), UID `0x468F5D25`:

| ctrl (counter) | IV = (ctrl<<4)\|btn | observed auth (keystream) |
|---|---|---|
| 0x053 | 0x0531 | 7098622B |
| 0x054 | 0x0541 | 36B39A4E |
| 0x056 | 0x0561 | BEB334C5 |
| 0x058 | 0x0581 | 38A23717 |
| 0x059 | 0x0591 | 388857FF |

`fiat_sat.py` (Z3) recovered **fiat key = `A8A09056A84F`** (Kc = `0xA84FA8A09056`) in
~1 s. Held-out validated: any 4 of the 5 frames independently recover the same key and
predict the 5th. `opel_verify.py` (a scalar port of the Fiat/Hitag2 BCM authenticator)
confirms the key reproduces all 5 auths and computes forward frames (ctrl 0x05A →
`B2A2A3A3`, 0x05B → `B68B69E0`, 0x05C → `F6BB139A`).

**On-device workflow (already supported, no new firmware):**
1. Capture ~5 presses of an Opel (Hitag2-gen) fob → it decodes as **Fiat V1**.
2. Run `valkyrie_hitag2_hell` → recovers the 48-bit key, writes `Hitag2 Key` +
   `Hitag2 Epoch` into the `.sub`.
3. `enc_fiat_v1` then emits fresh, valid rolling frames for every future counter.

See `docs/rolling_emulation/` for the verifier and trace file.
