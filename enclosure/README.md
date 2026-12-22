# Enclosure

The display in the photo sits in
[**ESP32-C6-LCD Enclosure with Stand**](https://makerworld.com/en/models/3245877-esp32-c6-lcd-enclosure-with-stand)
by **Nur Sharlin** on MakerWorld: an angled desk stand with a full bezel and a
side cutout for the USB-C cable. The board presses in; no screws or other
hardware.

The model files are not in this repository. MakerWorld publishes it under its
Standard Digital File License, which does not allow redistributing the files.
Download them from the link above (and give the designer a boost if you like it).

![The display in the enclosure](../docs/images/display.jpg)

## Print settings that worked

Printed on a Bambu Lab X1C with a 0.4 mm hardened-steel nozzle in Bambu PETG-CF.

- **Nozzle:** `0.4 mm`. The `1.00 mm` bezel walls and the `RST` micro-text are
  too thin for a `0.6 mm` nozzle.
- **Layer height and walls:** `0.16 mm` (`0.20 mm` first layer), **Arachne**
  wall generator, `2` wall loops.
- **Infill and supports:** `15%` Gyroid. **Supports off**: print it on its flat
  base, where the `44.6°` slopes need none.
- **Seam:** `Back`. Rotate the model so the rear spine faces the back of the
  bed and the seam hides there.
- **Fit tolerance:** the pocket is a press fit for the Waveshare
  ESP32-C6-Touch-LCD-1.47 (about `+0.10 mm` per side). For `PETG` / `PETG-CF`,
  set `X-Y Hole Compensation` to `+0.08 mm`; for `PLA`, `0.00–0.05 mm`.

The pocket has a closed back, so a board that goes in too tight is hard to get
out. A thin test ring of the bezel printed first is a cheap way to check the fit.
