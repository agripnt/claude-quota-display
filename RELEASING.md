# Releasing

Every unit installs the latest release within 6 hours, and each one holds a
Claude token. A release is therefore a deployment to every device. Do not tag
until all of the steps below are done.

## 1. Build and host tests

```bash
esphome compile claude-quota-display.yaml
tests/run.sh
```

## 2. Hardware checklist (on a real unit, with a real account)

Flash over USB with `-s log_level DEBUG` and watch `esphome logs`.

- [ ] **Fresh unit:** erase flash (`esptool.py erase_flash`), flash, and check that the Wi-Fi QR joins the hotspot and the captive portal saves Wi-Fi.
- [ ] **Pairing QR** shows `http://<ip>/`. The page signs in, and the code#state paste works from a phone.
- [ ] **Locked once paired:** the page shows only "signed in" and the timezone picker, and a `POST /pair` gets 403.
- [ ] **No secrets in logs:** grep the whole log for `sk-ant`. There must be no match.
- [ ] **Numbers match** claude.ai → Settings → Usage: session %, weekly %, per-model rows and reset times.
- [ ] **Reboot** (unplug for 10 s) and check that it comes back signed in without a new login.
- [ ] **Token refresh:** force one by waiting until the access token expires, or by flashing a debug build with a short `REFRESH_MARGIN_S`. Check the "Saved sign-in to slot" log line, then reboot and confirm it is still signed in.
- [ ] **Re-pair:** a 3 s BOOT hold opens the pages, and the old sign-in keeps working until the new one is done.
- [ ] **Factory reset:** a 10 s BOOT hold brings back the Wi-Fi setup screen, and the old token is gone (no "Loaded sign-in" at boot).
- [ ] **Error states:** unplug the router (Offline / No Wi-Fi) and plug it back in (it recovers by itself).
- [ ] **OTA:** publish a test release, or serve a local `manifest.json`. The device updates, reboots and keeps its Wi-Fi and sign-in.
- [ ] **Timezone:** change it on the page, check the clock, reboot, check that it persisted.

## 3. Independent review

Before the first tag, and for any change to `components/claude_quota/`, have
someone (or a separate review session) who did not write the change review:
token handling and logging, the pairing-page lock, TLS verification, NVS
writes, and the release workflow.

## 4. Tag

```bash
git tag -s v0.1.0 -m "v0.1.0"
git push origin v0.1.0
```

CI builds, runs the host tests and publishes the release with `manifest.json`.
Check the release assets, then watch one device update.

Repository settings that matter: protect `main`, add a tag protection rule for
`v*`, require review on PRs, and keep Actions write access limited to this
workflow.
