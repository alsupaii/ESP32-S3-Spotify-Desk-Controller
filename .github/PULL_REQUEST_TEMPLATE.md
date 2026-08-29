<!--
Thanks for contributing. Fill this in honestly — especially the hardware
testing section. "It compiles" is not "it works" for firmware.
-->

## What does this change?

<!-- One or two sentences. What behaviour is different after this PR? -->

## Why?

<!-- Link the issue: "Fixes #12". If there is no issue and this is more than a
     small fix, say why it belongs in this project — see CONTRIBUTING.md#scope -->

## Type of change

- [ ] Bug fix (no behaviour change beyond fixing the bug)
- [ ] New feature (adds behaviour)
- [ ] Breaking change (existing wiring, `config.h`, or muscle memory must change)
- [ ] Documentation / translation only
- [ ] Build, CI, or tooling

---

## Tested on real hardware

**Which board and display did you flash this to?**

<!-- e.g. ESP32-S3-DevKitC-1 N16R8, SSD1306 0x3C, SDA=9 SCL=8 -->

- [ ] It compiles (`arduino-cli compile --fqbn esp32:esp32:esp32s3 SpotifyDeskController`)
- [ ] I flashed it to a real board and used it
- [ ] Cold boot works: power-cycled, Wi-Fi connected, token refreshed, a track appeared
- [ ] Buttons still respond within one frame — no new blocking in `loop()`
- [ ] The marquee still scrolls smoothly while the device is idle
- [ ] Failure paths still tell the truth (tested at least one: Wi-Fi off,
      Spotify closed everywhere, or a deliberately broken token)

**If you could not test on hardware, say so here and explain why.** An untested
PR can still be reviewed and merged — it just needs to be labelled honestly so
someone else can verify it.

<!-- Notes on what you observed: -->

---

## Checklist

- [ ] I did **not** commit `SpotifyDeskController/config.h`
      (`git status --porcelain` does not list it)
- [ ] No credentials, Wi-Fi names, tokens, or personal network details in the
      diff, the commit messages, or any screenshot attached here
- [ ] No `delay()` added to `loop()` — the project's load-bearing rule
- [ ] Any new failure mode has its own visible message on the OLED; nothing
      silently leaves a stale frame on screen
- [ ] New tunables live in the `Tunables` block at the top of the sketch
- [ ] Documentation updated if behaviour changed — **both** `README.md` and
      `README.tr.md`, plus `docs/wiring.md` if pins changed
- [ ] `config.example.h` updated if I added a `#define` the firmware reads
- [ ] `CHANGELOG.md` updated under `## [Unreleased]`
- [ ] Commits are in the imperative present (`fix: roll back volume on 403`)

## Screenshots / photos

<!-- A photo of the OLED is worth a lot for UI changes. Crop out anything
     identifying — network names, the room, etc. -->
