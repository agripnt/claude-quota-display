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

Flash over USB with `-s log_level DEBUG` and watch `esphome logs`. Flash the gift unit from the CI factory image (`…factory.bin` on the release) rather than a local build, so its baked-in manifest URL and version are the released ones.

- [ ] **Fresh unit:** erase flash (`esptool.py erase_flash`), flash, and check that the Wi-Fi QR joins the hotspot and the captive portal saves Wi-Fi.
- [ ] **Pairing QR** shows `http://<ip>/`. The page signs in, and the code#state paste works from a phone.
- [ ] **Locked once paired:** the page shows only "signed in" and the timezone picker, and a `POST /pair` gets 403.
- [ ] **No network firmware upload:** `curl -i -F f=@/dev/null http://<ip>/update` gets 403 "Network firmware upload is disabled." Repeat while joined to the setup hotspot (Wi-Fi off at the router for 10 min, or before setup).
- [ ] **No secrets in logs:** grep the whole log for `sk-ant`. There must be no match.
- [ ] **Numbers match** claude.ai → Settings → Usage: session %, weekly %, per-model rows and reset times.
- [ ] **Reboot** (unplug for 10 s) and check that it comes back signed in without a new login.
- [ ] **Token refresh and rotation persist:** flash with `-s refresh_margin 24h`, which refreshes on every poll. Check the "Token endpoint: HTTP 200" and "Saved sign-in to slot …" lines and the slot alternating. Then unplug, plug back in, and confirm that the *next* refresh (with the rotated refresh token read back from flash) also succeeds and usage loads. Do this twice. Reflash with the default margin afterwards.
- [ ] **Re-pair:** a 3 s BOOT hold opens the pages, and the old sign-in keeps working until the new one is done.
- [ ] **Factory reset:** a 10 s BOOT hold brings back the Wi-Fi setup screen, and the old token is gone (no "Loaded sign-in" at boot).
- [ ] **Error states:** unplug the router (Offline / No Wi-Fi) and plug it back in (it recovers by itself).
- [ ] **OTA:** build with a non-`-dev` version (builds with `-dev` in the version never check). Publish a test release, or serve a local `manifest.json` with `-s manifest_url …`. The device updates, reboots and keeps its Wi-Fi and sign-in. Check the GitHub redirect path too, since signed asset URLs are ~930 characters.
- [ ] **Model row:** the per-model name (e.g. "Weekly Sonnet") stays on one line and clear of its countdown, and a long countdown ("resets in 23h 59m") stays clear of a 100% figure.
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

Repository settings that matter:

- protect `main` and require review on PRs;
- a tag ruleset for `v*` that only you can create, update or delete;
- an environment named `release` with you as required reviewer (Settings →
  Environments). The publish job waits for that approval. If the environment
  does not exist, GitHub creates it on the first run *without* protection, so
  create it first;
- keep Actions write access limited to this workflow.

The workflow refuses a tag whose commit is not on `main`. It does not verify
tag signatures, pin pip dependencies by hash or vendor the Roboto font; the
tag ruleset and the approval gate are what stop an unreviewed release.
