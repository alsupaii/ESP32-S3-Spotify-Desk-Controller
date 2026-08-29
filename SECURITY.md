# Security Policy

## Supported versions

| Version | Supported |
|---------|-----------|
| `main` (latest commit) | ✅ |
| Tagged releases | ✅ latest minor only |
| Older tags | ❌ |

This is a hobby firmware project maintained by one person. Fixes land on `main`;
there is no long-term support branch.

## Reporting a vulnerability

**Do not open a public issue for a security problem.**

Use GitHub's **Private Vulnerability Reporting**:
*Security* tab → *Report a vulnerability*. That opens a private advisory only
maintainers can see, lets a fix be developed on a private fork, and can issue a
CVE when the advisory is published.

If PVR is unavailable to you, open a public issue containing **only** the words
"security report, please enable private reporting" — no details — and wait to be
contacted.

### What to expect

| Stage | Target |
|-------|--------|
| Acknowledgement of your report | 72 hours |
| Initial assessment (valid / not / severity) | 7 days |
| Fix or documented mitigation | 30 days for high severity |
| Public disclosure | **90 days** from report, or on fix release — whichever comes first |

This project follows **90-day coordinated disclosure**. If a fix is not ready by
day 90, we will publish the advisory anyway with the mitigation available at that
time. You are free to publish after day 90 regardless of our status. If you tell
us you intend to publish earlier, we will not object or ask you to delay — but
please give us the chance to warn users first.

Credit is given in the advisory unless you ask otherwise.

## Threat model — read this before reporting

This is **network-connected firmware that stores long-lived credentials in
flash**. Several properties are deliberate design decisions, not bugs. Reports
about these will be closed as "working as intended" unless you demonstrate a
concrete exploit beyond what is described here.

### In scope

* Remote code execution or memory corruption reachable from network input
  (the Spotify API JSON response is attacker-influenced if TLS is broken).
* A path that leaks `config.h` contents over the network or the OLED.
* Buffer overflows in the UTF-8 folding, marquee, or JSON handling paths.
* Anything that makes the device join an attacker-chosen network.

### Out of scope — known and accepted

| Property | Why it is accepted |
|----------|--------------------|
| **Credentials are stored in plaintext in flash.** Anyone with physical access and `esptool.py read_flash` can recover the Wi-Fi password, Spotify client secret and refresh token. | The ESP32-S3 supports flash encryption and secure boot, but enabling them one-way-burns eFuses and bricks casual reflashing. For a desk gadget the trade-off is not worth it. Treat the board as a secret-bearing device. |
| **TLS certificates are not verified** (`WiFiClientSecure::setInsecure()`). | Pinning Spotify's CA would brick every deployed device on certificate rotation. An attacker who can MITM the connection gains a token already scoped to playback control only — no account, payment, or password access. |
| **The Spotify client secret is on the device at all.** | The Web API refresh-token flow requires it. Spotify has no device-flow variant that avoids this for this use case. |
| Physical attacks: JTAG, chip decapping, bus sniffing on I²C. | Out of scope for a device that lives on your own desk. |

If you can turn any accepted item into remote (non-physical) compromise, that
**is** in scope and we want to hear about it.

## For users of this project

* `config.h` is gitignored. Verify with `git check-ignore -v SpotifyDeskController/config.h`
  before your first push.
* If you ever paste your client secret or refresh token anywhere — a chat, an
  issue, a screenshot, a support thread — treat it as compromised. Rotate the
  secret in the Spotify dashboard and re-run `tools/get_refresh_token.py`.
* Revoke a lost or discarded board's access at <https://www.spotify.com/account/apps/>.
* The scopes requested are the minimum needed:
  `user-read-playback-state`, `user-modify-playback-state`,
  `user-read-currently-playing`. This token cannot read your library, change your
  password, or touch billing.
