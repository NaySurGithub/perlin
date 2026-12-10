# Nightly builds and auto update

Every push to `main` builds all platforms and replaces the assets of the `nightly` release:

| Asset | Platform |
|-------|----------|
| `Perlin-windows-x64.zip`, `Perlin-windows-arm64.zip` | Windows (x64, ARM) |
| `Perlin-linux-x64.zip`, `Perlin-linux-arm64.zip` | Linux (x64, arm64) |
| `Perlin-linux-x64.AppImage`, `Perlin-linux-arm64.AppImage` | Linux, single file (replaces itself on update) |
| `Perlin.flatpak` | Linux Flatpak bundle (updates through Flatpak) |
| `Perlin-freebsd-x64.zip` | FreeBSD |
| `Perlin-openbsd-x64.zip`, `Perlin-netbsd-x64.zip` | Experimental BSD native x64 builds (manual updates) |
| `Perlin-macos-arm64.zip`, `Perlin-macos-x64.zip` | macOS 12+ (signed app bundle, zipped with `ditto` on the Mac) |
| `Perlin.apk` | Android ARM64 devices (legacy asset name) |
| `Perlin-android-arm32.apk` | Android ARMv7 devices |
| `Perlin-android-x64.apk` | Android x86_64 devices |
| `Perlin.ipa`, `altstore-source.json` | iOS / iPadOS 15+ |
| `Perlin-web.zip` | the web build (also deployed to GitHub Pages) |

Builds of `main` carry their commit and repository (`PERLIN_BUILD_COMMIT`, `PERLIN_UPDATE_REPO`, CMake cache
variables set by CI). At start the game asks GitHub which commit the `nightly` tag points at; when it differs:

- **Windows, Linux, macOS**: the platform's archive is downloaded and unpacked beside the game in the background
  (`.perlin-update/`). The title screen shows **Restart to update**; otherwise the new build is moved into place when
  the game closes. Replaced files are renamed `*.perlin-old` and deleted on the next start. A folder the game cannot
  write to (macOS App Translocation, a system-wide install) shows the update as available instead.
- **OpenBSD / NetBSD**: install a newer archive built for the same OS release manually. These experimental jobs do not block other release platforms.
- **Android**: the APK for the installed ABI is downloaded and the title screen offers to install it; Android shows its own confirmation.
- **iOS**: AltStore / SideStore update the app from `altstore-source.json`; the title screen links the release.
- **Web**: the page compares `version.json` with its own commit and offers a reload that skips the caches.

Options → Perlin Settings → **Auto Update** turns it off; `PERLIN_NO_UPDATE=1` does too. Local builds never update.

## Repository secrets

| Secret | Why |
|--------|-----|
| `ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASSWORD` | Required for published Android APKs. Reuse the same private signing key for all builds and ABIs. |
| `MACOS_CERTIFICATE_P12` (base64), `MACOS_CERTIFICATE_PASSWORD`, `MACOS_SIGNING_IDENTITY` | Developer ID signing. |
| `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD` | Notarization: with it a downloaded Perlin opens with no Gatekeeper warning at all. |

Without the Apple secrets the app is ad-hoc signed: macOS opens it after **System Settings → Privacy & Security →
Open Anyway** (or `xattr -cr Perlin.app`). It no longer reports the app as damaged. Updates installed by the game
itself are never quarantined, so the warning only ever appears for the first download.

## Android: one-time release signing setup

Android identifies Perlin by the application ID `io.perlin.client` and its signing
certificate. The Build workflow uses the same application ID and GitHub Actions
run number as `versionCode` for every Android ABI. Android accepts updates when
the certificate matches and the version code is not lower than the installed one.
The normal system installer updates the app without removing its private storage,
including settings, worlds, resource packs, mods and sign-in data.

**Reuse the existing release keystore if one exists.** Do not generate another
one just because a new version is being built. If no permanent key exists, create
one once on a trusted computer with a JDK installed:

```sh
keytool -genkeypair -keystore perlin-release.jks -storetype JKS -alias perlin -keyalg RSA -keysize 3072 -validity 10000
```

Keep the keystore and its passwords backed up securely, outside the repository.
If you have an existing keystore, use its actual alias and passwords in the
following steps instead. From the repository's **Settings > Secrets and variables
> Actions**, add these four repository secrets:

| Secret | Value |
|--------|-------|
| `ANDROID_KEYSTORE_BASE64` | Base64 contents of the permanent keystore file |
| `ANDROID_KEYSTORE_PASSWORD` | Keystore password |
| `ANDROID_KEY_ALIAS` | Alias of the private signing key (e.g. `perlin`) |
| `ANDROID_KEY_PASSWORD` | Private key password |

To supply the base64 value with the GitHub CLI, from a trusted local checkout:

```sh
base64 < perlin-release.jks | tr -d '\r\n' | gh secret set ANDROID_KEYSTORE_BASE64
```

On Windows PowerShell the equivalent is:

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes((Resolve-Path .\perlin-release.jks).Path)) | gh secret set ANDROID_KEYSTORE_BASE64
```

Then obtain the **SHA-256 certificate fingerprint** (not the hash of the keystore
file):

```sh
keytool -list -v -keystore perlin-release.jks -alias perlin
```

Under **Actions > Variables**, create the repository variable
`ANDROID_SIGNING_CERT_SHA256` with the value from `SHA256:`. Colons and uppercase
hexadecimal are accepted. This fingerprint is public, but the private key and
passwords must remain secret. Record the fingerprint once; do not change it on
ordinary releases.

CI refuses to publish when any signing input is missing or the key's fingerprint
changes. After building, it checks the actual APK's signature, package ID and
version code before uploading it. Every published ABI must pass. Nonpublishing
pull requests and local development builds can explicitly use
`-PallowDebugReleaseSigning=true` with `assembleRelease`; those APKs are not
interchangeable with official builds. `assembleDebug` still works without release
secrets. To build an update-compatible release locally, supply all four
`PERLIN_KEYSTORE`, `PERLIN_KEYSTORE_PASSWORD`, `PERLIN_KEY_ALIAS` and
`PERLIN_KEY_PASSWORD` environment variables and a nondecreasing
`-PappVersionCode=<number>`.

### Existing installations

To check a previously installed build, run
`apksigner verify --print-certs old.apk` (on Windows use `apksigner.bat` from the
Android SDK build-tools) and compare its certificate SHA-256 digest with the
pinned fingerprint. If the original private key is still available, use it for
release signing. If the old APK was signed with a disposable CI debug key that
has been lost, Android cannot accept a differently signed APK as its update.
There is no manifest or installer flag that can override this. Do not uninstall
before backing up accessible data: uninstalling can erase private Perlin files,
and a newly signed app cannot recover another signing identity's private data.
Once installed with the permanent key, subsequent releases update in place.

Device verification after configuring signing: install one official APK, create a
world or change a setting, then install the next official APK for the same ABI
with `adb install -r path/to/Perlin.apk` or the Android package installer. Verify
that the version advanced and the world and settings are still present. Use
`adb shell dumpsys package io.perlin.client` to inspect the installed version.
