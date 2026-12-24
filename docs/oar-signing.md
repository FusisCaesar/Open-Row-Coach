# Signing StickS3 updates

Without a public pin, existing USB/browser images and Tab5 updates still build.
The StickS3 disables wireless installation and the Tab5 offers no sensor OTA
package, including from SD. The calibration firmware never accepts OTA.

## One-time setup

1. Provision a dedicated ECDSA P-256 (`secp256r1`) signing key outside this
   repository. Back it up securely. The signer expects an **unencrypted PEM
   private key** in the `OAR_SIGNING_KEY_PEM` environment variable. Never put
   it in firmware builds, the repository, logs or the SD card.
2. On a trusted machine with Python 3.12 and `cryptography` installed, inject
   that variable from your secret store and run `python tools/sign_oar.py
   --public-key`. The output is public: 130 hex digits (`04` + X + Y). Remove
   the private variable from the session afterwards.
3. In GitHub Actions, create the **`oar-signing` environment**. Restrict it
   to trusted release tags, require reviewer approval, and set its environment
   secret `OAR_SIGNING_KEY_PEM` to the full multiline PEM. Protect release
   tags and review the tagged workflow and signer before approving a release.
   Set **repository variable** `OAR_PUBLIC_KEY_HEX` to the public output.
   Do not set the private key as a repository-wide secret.
4. Build and USB-flash the standard `sticks3` and matching Tab5 firmware with
   this pin before using wireless updates. For local builds, export only
   `OAR_PUBLIC_KEY_HEX` and optionally `FW_VERSION=v1.2.3`. Without a stable
   version the stick reports `dev`. Replacing the pin requires reprovisioning
   devices; there is no automatic trust-on-first-use or key rotation.

## Release and recovery

Only a stable `vMAJOR.MINOR.PATCH` tag with the pin configured requests signing.
Components are unsigned 32-bit decimal with no leading zeroes; the version
without `v` must fit 23 characters. A configured release fails publication
if the protected secret is missing, mismatched, or invalid. Untagged builds,
prereleases and builds without the pin publish no `sticks3.ota` sidecar.
Deploying one of those builds to the same Pages site removes the online offer;
previously verified SD copies remain usable.

The publish job uses a fresh runner and signs only the staged
`web/firmware/sticks3.firmware.bin`, checking the S3 image header and standard
dual-slot partition table. `firmware/sticks3.ota` is the 132-byte signed
header defined in `src/oar_package.h`: ECDSA/SHA-256 over bytes 0–67 with
the app's SHA-256 embedded, followed by the 64-byte big-endian `r || s`.
The signature authenticates metadata and app bytes, not the availability or
freshness of the server. Each stick enforces strictly newer versions independently.
Do not reuse a version number for changed firmware.

The Tab5 needs an SD card mounted at startup and space for **two** complete
images plus headers. It alternates `/oar-a.ota` and `/oar-b.ota`, selects
the newest verified copy at boot and re-verifies it on each open. A failed
download leaves the previous copy intact. After replacing the card, reboot
the Tab5. If verification fails, download again; use USB for recovery.

Run `python tests/test_sign_oar.py` for the in-memory signing tests. Before
production, verify a pinned test build on real hardware, including interrupted
downloads, reboot with no Wi-Fi, a modified SD image, and rejected older versions.
