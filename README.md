# Claude Quota Display

A small desk display showing your Claude plan limits: the 5-hour session, the
weekly limit for all models and any per-model weekly limits, each with a bar
and a "resets in" countdown. It signs in to Claude itself and needs no Home
Assistant, computer or phone app once it is set up.

![The display in its stand: session 14 %, weekly 24 %, with reset countdowns](docs/images/display.jpg)

ESPHome + LVGL on a Waveshare **ESP32-C6-Touch-LCD-1.47**, sold as the
"ESP32-C6 1.47inch Capacitive Touch Display Development Board, IPS Screen"
(172×320, JD9853 display, AXS5106L touch). Get the touch version: the
non-touch ESP32-C6-LCD-1.47 is a different board and is untested with this
firmware. The stand in the photo is a 3D-printed enclosure by another designer; see
[enclosure/](enclosure/README.md) for the link and print settings.

> **Status: v0.1.0, running on hardware.** Pairing, reboots, token rotation,
> matching numbers and OTA are verified; re-pair, factory reset and the
> Wi-Fi-loss screens are not yet. See [Verification](#verification).

## Read this first: risks

This is a hobby device that uses Claude in ways Anthropic does not document or
support. Know these before giving one to anyone.

1. **The usage endpoint is undocumented.** `GET api.anthropic.com/api/oauth/usage`
   (with `anthropic-beta: oauth-2025-04-20`) is what Claude Code uses internally.
   Anthropic can change or remove it at any time. The display then shows
   **Endpoint changed** until a firmware update fixes it, if one can.
2. **It signs in as Claude Code.** The login reuses Claude Code's public OAuth
   client id and the scopes `user:profile user:inference`, copied from
   [stevengoossensB/ha-claude-usage](https://github.com/stevengoossensB/ha-claude-usage).
   Anthropic has not sanctioned third-party devices doing this. It could be
   blocked, rate limited, or treated as a terms-of-service problem for the
   account. `user:inference` means the stored token can **run models against the
   account's plan**, not only read usage. Dropping that scope may work, but it
   has not been tested (see [Open items](#open-items)).
3. **The token lives on the device.** The OAuth access and refresh tokens are
   stored unencrypted in the ESP32's NVS flash. Anyone holding the device can
   read them over USB in minutes. Flash encryption is not enabled because it
   permanently burns eFuses on the chip. Treat the display like a logged-in
   laptop. If it is lost, sign out of Claude everywhere (claude.ai → Settings),
   or hold BOOT for 10 s first to erase it.
4. **It updates itself from GitHub.** Every 6 hours it installs whatever the
   latest release of this repository is (MD5-checked, rolled back if it fails to
   boot). Whoever can publish releases here can run code on a device that holds
   someone's Claude token. Protect the repo, tag only reviewed builds
   ([RELEASING.md](RELEASING.md)), and use a protected tag rule. The release
   workflow builds with a read-only token, publishes from a separate job, and
   pins its actions by SHA. The ESPHome pip install is version-pinned but not
   hash-pinned, and its dependencies are not pinned at all.
5. **The setup hotspot is open.** With no Wi-Fi saved, the device runs an open
   hotspot with ESPHome's captive portal. After setup, the same hotspot comes
   back whenever the home Wi-Fi has been gone for 10 minutes, while the device
   is signed in. Anyone nearby could then join it and point the device at
   another network. That would stop the display working, but it would not
   expose the token: the portal never shows it, and calls to Anthropic stay TLS-verified.
   ESPHome's captive portal also accepts firmware uploads (`POST /update`),
   on the hotspot and, because this firmware keeps its web pages up, on the
   home network. This firmware turns that upload off and refuses every
   `POST /update` with a 403 on both networks, since new firmware could read
   the token from flash. (In ESPHome's safe mode the upload handler is never
   started at all.)
6. **The local pages have no password.** Anyone on the same Wi-Fi can open
   `http://<device>/`. When the device is signed in, that page shows only "signed
   in" and a timezone picker: no token, no email. The sign-in form is open only
   while the device is unpaired, the sign-in has expired, or for 15 minutes
   after a 3-second BOOT press. A pasted code is useless to an eavesdropper
   because the PKCE verifier never leaves the device. Form posts carrying
   another site's `Origin` are rejected by ESPHome's origin guard. The page
   narrows ESPHome's default `Access-Control-Allow-Origin: *` to itself, and it
   answers only `Host` headers that are an IPv4 address or the device's own
   `.local` name, which blocks DNS-rebinding pages. All of this was checked in the ESPHome 2026.12.2
   source, not yet on hardware.
7. **Refresh tokens rotate.** Each refresh returns a new refresh token and
   invalidates the old one. The device saves the new one immediately (see
   [Token storage](#token-storage)), but if power is cut in the second between
   the server issuing it and the flash write, the sign-in is lost and the display
   asks to sign in again. Nothing worse happens.

## How it works

```
first boot ─► open hotspot "claude-quota-xxxxxx" + Wi-Fi QR on screen
           ─► captive portal: pick home Wi-Fi (saved by ESPHome, survives updates)
on Wi-Fi   ─► screen shows a QR for http://<ip>/  (only the short local URL)
phone      ─► local page: "Sign in with Claude" ─► claude.ai/oauth/authorize (PKCE S256)
           ◄─ Claude shows code#state ─► paste into the local page
device     ─► POST platform.claude.com/v1/oauth/token  (code + verifier) ─► tokens ─► NVS
every 5 min─► GET api.anthropic.com/api/oauth/usage  (refresh first if < 5 min left)
every 6 h  ─► GitHub Releases manifest.json ─► OTA if the version differs
```

No third party sees the login: no URL shortener, no cloud relay. The phone talks
to claude.ai, and the device talks to Anthropic and GitHub over TLS checked
against the ESP-IDF root CA bundle. Redirects are never followed on requests
that carry a code or token, and tokens are never logged.

### Components

| Path | What |
|---|---|
| `claude-quota-display.yaml` | Device config: display, touch, Wi-Fi, OTA, screen layout |
| `components/claude_quota/core.{h,cpp}` | Platform-free logic: SHA-256/PKCE, paste parsing, token records, usage parser, display text. Host-tested. |
| `components/claude_quota/claude_quota.{h,cpp}` | ESPHome component: HTTPS worker task, NVS, pairing web pages, screen state |
| `components/claude_quota/tz.h` | Timezones offered on the setup page |
| `tests/` | Host tests (`tests/run.sh`) |
| `.github/workflows/release.yml` | Tag → build → GitHub Release with `manifest.json` |
| `docs/setup-card.md` | One-page card for the recipient |
| `docs/help-prompt.md` | A prompt the recipient can paste into Claude if stuck |

### Design choices

- **All HTTPS runs in one worker task**, never in the ESPHome loop (a TLS
  handshake blocks for seconds). With no PSRAM there is room for one TLS session
  at a time, so the firmware-update check pauses the worker first.
- **Usage parsing is tolerant.** It reads top-level windows (`five_hour`,
  `seven_day`, `seven_day_<model>`) and the newer `limits[]` entries
  (`weekly_scoped` with a model display name), as ha-claude-usage does. HTTP 404
  or a 200 with no recognisable window shows **Endpoint changed**.
- **Per-model weekly rows** share the third row and cycle every 5 s when the
  account has more than one (for example Sonnet and Fable), so the layout matches
  the Home Assistant version.
- **Timezone** defaults to US Central and can be changed on the local page.
  ESPHome parses POSIX timezones only at build time, so the page offers a fixed
  list (`tz.h`).

### Token storage

Tokens are written with `nvs_set_blob` + `nvs_commit` the moment a token
response arrives, before the new access token is used. Two slots (`tok_a`,
`tok_b`) alternate. Each record carries a sequence number and a CRC-32. A write
goes to the slot that does not hold the newest copy, so a torn write leaves the
previous record intact. On boot the newest valid record wins. ESP-IDF NVS also
keeps a single entry write atomic across power loss. Access tokens are reused
until 5 minutes before expiry, so a refresh (and a flash write) happens only a
few times a day.

The device does not fall back to the older slot's refresh token when the newest
one is rejected. OAuth servers may treat reuse of a rotated token as theft and
revoke the whole sign-in. One case remains: if a refresh times out after the
server has already rotated the token, the device retries with the token it
has, which by then is the old one. That shows up as **Sign in again**. After a
new sign-in, the other slot is erased, so a previous account's token does not
linger.

## Screen

| State | Screen |
|---|---|
| No Wi-Fi saved | QR to join the setup hotspot (`WIFI:T:nopass;S:…;;`) and its name |
| Wi-Fi lost | "No Wi-Fi", retrying; QR for the hotspot once it starts |
| Not signed in / sign-in expired | QR with `http://<ip>/` and the URL in text |
| Signing in | "Signing in…" |
| Normal | Clock, three rows with %, bar and countdown; green Wi-Fi icon |
| Offline / rate limited | Last numbers kept, amber icon, "Offline" / "Rate limited" in the header |
| Endpoint changed | Red ⚠, "Endpoint changed" in the header |

Bars are green below 60 %, amber from 60 %, red from 85 %. The screen stays at
full brightness; build with `-s dim_brightness 0.35` to dim it after 60 s
without a touch (a tap or BOOT brings it back).

**BOOT key:** tap to wake. Hold **3 s** and let go to sign in again (the old
sign-in keeps working until the new one succeeds). Hold **10 s** to erase Wi-Fi
and the sign-in (factory reset).

## Hardware notes (learned on the hardware, keep exactly)

From the working Home Assistant build of this display:

- `mipi_spi` `model: CUSTOM` with the vendor JD9853 init sequence; the generic
  `ST7789V` model gave a blank or garbled screen.
- Landscape is set in the display block (320×172, `offset_height: 34`,
  `swap_xy` + `mirror_x`), not with `lvgl: rotation`.
- `color_order: RGB`, `invert_colors: true`.
- Touch: `axs5106` from `widget/esphome-components`, pinned to `008c3f8`.
- `strftime("%-I")` is not supported on this toolchain; the clock is formatted by hand.

| Function | Part | Pins |
|---|---|---|
| Display | JD9853, 172×320, SPI | SCK 1, MOSI 2, CS 14, DC 15, RST 22 |
| Backlight | PWM | GPIO23 |
| Touch | AXS5106L, I2C 0x63 | SDA 18, SCL 19, INT 21, RST 20 |
| BOOT key | | GPIO9 |

## Build and flash

ESPHome 2026.12.2 (the version CI pins).

```bash
esphome run claude-quota-display.yaml --device /dev/cu.usbmodem*
```

There is no network OTA on purpose: no `ota: esphome`, and the web upload that
`captive_portal` brings in is disabled and blocked (see risk 5). After the
first USB flash, updates come only from GitHub Releases. For development, either flash over USB or point the
device at a local manifest:

```bash
esphome -s manifest_url http://<mac-ip>:8000/manifest.json -s version 0.1.0-dev2 compile claude-quota-display.yaml
```

Set `-s log_level DEBUG` to log the raw usage JSON, which holds no secrets,
when checking the schema on a new account.

Host tests (needs a C++17 compiler; run `esphome compile` once first so the
ArduinoJson headers are present):

```bash
tests/run.sh
```

## Releasing

See [RELEASING.md](RELEASING.md). In short: hardware checklist, independent
review, then `git tag vX.Y.Z && git push --tags`. CI builds and publishes
`manifest.json`, the OTA image and a factory image. Devices pick it up within 6 hours.

## Verification

| Check | Status |
|---|---|
| Compiles on ESPHome 2026.12.2 | yes, 2026-12-20 (RAM 33.5 %, flash 34.9 %) |
| Host tests: SHA-256 vectors, RFC 7636 PKCE vector, paste parsing, token record round-trip and torn-write rejection, token responses, usage parsing, countdowns | passing |
| Pairs from scratch on hardware | yes, 2026-12-21 (erased unit; network upload refused, page locked after sign-in) |
| Survives reboot and a token refresh without a new login | yes, 2026-12-21 (rotated token read back from flash across 3 reboots, 2 of them power cuts) |
| Numbers match claude.ai's usage page | yes, 2026-12-21 (session and weekly; this account reports no per-model limits) |
| Timezone change persists | yes, 2026-12-21 |
| Re-pair, factory reset, error states, model row | **not yet** |
| OTA from a GitHub release | yes, 2026-12-21 (0.0.9 → v0.1.0 through the GitHub redirect; kept Wi-Fi and sign-in; new image marked good) |

## Open items

- Try `scopes: "user:profile"` alone. If the usage endpoint accepts it, a stolen
  token could no longer run inference. That is a clear win; make it the default if it works.
- The usage schema comes from someone else's parser. Confirm it with a DEBUG log on real accounts.
- Touch only wakes the screen; its transform is untuned.

## Credits

The OAuth flow and usage parsing follow
[stevengoossensB/ha-claude-usage](https://github.com/stevengoossensB/ha-claude-usage).
The JD9853 init sequence is Waveshare's, via
[LovyanGFX #746](https://github.com/lovyan03/LovyanGFX/issues/746).
