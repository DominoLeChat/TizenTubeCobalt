# 💠 TizenTube Cobalt

<p align="center">
    <img width="600px" src=".github/assets/TizenTube Cobalt Banner.png">
    <br>
</p>

<p align="center">
    <strong>📺 Android TV / Google TV</strong> &nbsp;·&nbsp; <strong>🍏 Apple TV</strong>
</p>

**TizenTube Cobalt** is a TV app that improves your favourite streaming website: no ads, [SponsorBlock](https://sponsor.ajay.app/), [DeArrow](https://dearrow.ajay.app/), speed control, sound enhancement and more. It runs on **Android TV / Google TV** and on **Apple TV**, from the same code and with the same features.

It is built on [Cobalt](https://cobalt.dev), the lightweight HTML5 runtime that Google made for TVs and set-top boxes, with the [TizenTube](https://github.com/reisxd/TizenTube) userscript built in.

## ✨ Features

- 🛑 **No ads**, on the home screen and in videos.
- ❗ **SponsorBlock**: sponsored segments, intros and reminders are skipped for you.
- 🔺 **DeArrow**: clickbait titles and thumbnails are replaced by community ones.
- ⏭️ **Speed control**, from the player.
- 🔊 **Sound enhancement**, from the player's settings: 10-band equalizer with presets, bass modes, dynamics, crossfeed and an AI upscaler that restores the treble lost to compression.
- 🔍 **Video upscale**, always on: Apple's AI super-resolution on Apple TV. On Android TV, use the device's own (SHIELD TV: "AI upscaling" in the system settings).
- 🧽 **Picture cleanup** (Apple TV and Android TV), from the player's settings: smooths compression blocks, banding and shimmering on low-bitrate videos.
- 🏷️ **4K / 8K / HDR badges** on thumbnails, next to the views and date.
- 🏠 **Home screen**: recommendations on Android TV (age-restricted videos filtered out), TizenTube image in the Apple TV Top Shelf.
- ⏯️ **Now Playing**: title, channel and picture shown by the system, Control Center and Home Assistant, with remote control.
- 🌐 **Language** follows the device on first launch; after that, you choose it in the app's settings.
- 🐞 **Debug overlay**: codecs, decoder, bitrates, dropped frames, audio chain, CPU and memory, from the player's settings.
- 🔄 **Updates**: installed in one click on Android TV, automatic on Apple TV with ATVLoadly, on a stable or a beta channel (see below).

| | 📺 Android TV / Google TV | 🍏 Apple TV |
| --- | --- | --- |
| Devices | Android TV 7 or later, 32 or 64-bit (one APK for all) | Apple TV 4K, tvOS 26.2 or later |
| Video | Hardware VP9 and AV1 when the device has them, HDR, frame rate switching | Hardware VP9 up to 4K60 HDR10, hardware AV1 on the Apple TV 4K (4th generation) |
| Sound enhancement | All audio | Opus and AAC (stereo) |
| Home screen | "TizenTube" recommendations channel | TizenTube image in the Top Shelf |
| Updates | Downloaded in the background, installed in one click | Through ATVLoadly's AltStore source, or a notice in the app |

## ⬇️ Download

<p align="left">
    <a href="https://github.com/DominoLeChat/TizenTubeCobalt/releases/latest">
        <picture>
            <img width="250px"
                src=".github/assets/TizenTube Download Latest Release Button.png" />
        </picture>
    </a>
</p>

| Platform | File in the latest release |
| --- | --- |
| 📺 Android TV / Google TV | `TizenTubeCobalt-vX.Y.Z.apk` |
| 🍏 Apple TV | `TizenTube-Cobalt-tvOS.ipa` |
| 🍏 Apple TV, AltStore source | `https://raw.githubusercontent.com/DominoLeChat/TizenTubeCobalt/altstore/altstore.json` |

### Stable or beta

The app follows the **stable** channel unless you choose otherwise. To get new versions early, with possible bugs, open YouTube's settings, then **TizenTube Settings** › **TizenTube Cobalt Updater**, and pick the **beta** channel. The same menu shows the installed version and checks for updates.

- On Android TV, that is all there is to do.
- On Apple TV, this only changes which versions the app tells you about. ATVLoadly installs them: give it the beta source too, `https://raw.githubusercontent.com/DominoLeChat/TizenTubeCobalt/altstore/altstore-beta.json`.

Going back to stable keeps the installed version until a newer stable one is out.

## 📺 Install on Android TV / Google TV

1. Download `TizenTubeCobalt-vX.Y.Z.apk` from the [latest release](https://github.com/DominoLeChat/TizenTubeCobalt/releases/latest). The same APK works on every device: Android picks the 64-bit version on 64-bit devices and the 32-bit one on the others, such as the 2019 NVIDIA SHIELD TV.
2. Install it with a file manager, the *Downloader* app or ADB.
3. That's it. New versions are downloaded in the background while you watch, then offered with an **Install** button. Your settings are kept.

> 💡 The `-arm.apk` and `-arm64.apk` files of a release are copies of the same APK, kept so that versions 2.1.x and earlier can update themselves.

## 🍏 Install on Apple TV

Apple TV apps from outside the App Store must be signed with your Apple account. With a free account, the signature lasts 7 days and has to be renewed.

### With ATVLoadly (recommended: automatic updates)

[ATVLoadly](https://github.com/bitxeno/atvloadly) runs on a computer or NAS of your network, installs the app on the Apple TV, renews its signature every week and can follow an AltStore source for updates.

1. In ATVLoadly, add this AltStore source:
   ```
   https://raw.githubusercontent.com/DominoLeChat/TizenTubeCobalt/altstore/altstore.json
   ```
2. Install **TizenTube Cobalt** from the source's app list.
3. Turn on updates for it. Each new stable version is then installed for you, signed with the same account.

This source only lists stable releases. For the beta channel, use `altstore-beta.json` instead of `altstore.json` at the end of the address. Both are rebuilt by GitHub Actions each time an IPA is added to a release. Other tools that read AltStore sources can use them too.

### With Sideloadly or another signing tool

1. Download `TizenTube-Cobalt-tvOS.ipa` from the [latest release](https://github.com/DominoLeChat/TizenTubeCobalt/releases/latest).
2. Install it with a tool that signs it with your Apple account, such as Sideloadly.

When a new version is out, a notice shows for a few seconds in the top right corner (at most once a day, never over a playing video). Install it the same way, over the current one.

### From a Mac with Xcode

`.github/tizentube/tvos/build-on-mac.sh` builds the app (several hours on an M1) and `.github/tizentube/tvos/install-apple-tv.sh` signs it and installs it on the Apple TV.

**Good to know:** tvOS does not allow JIT compilers in third-party apps, so the interface is a little slower than on Android TV and the first launch takes longer.

## 🛠️ Building

Everything is built by GitHub Actions, from this repository:

- **Android**: `.github/workflows/tizentube_apk.yaml` builds the universal APK.
- **Apple TV**: `.github/workflows/tizentube_tvos.yaml` builds the unsigned IPA on macOS runners, then `.github/workflows/tizentube_altstore.yaml` updates the AltStore sources.

A release is made by raising `tizentube_version_name` in `cobalt/build/tizentube_version.gni` (and the version code below it) and adding `.github/tizentube/release-notes/v<version>.md`. Once merged into `main`, the workflows publish the release with the APK, then add the IPA. The version decides who gets it:

- `X.Y.Z-beta.N` is a pre-release, for the beta channel only.
- `X.Y.Z` is the stable release, for everyone. Raise the version to it once a beta is approved; beta users are updated to it too.

## 🌐 Community and support

| Links |
| --- |
| [r/TizenTube subreddit](https://www.reddit.com/r/TizenTube/) |
| [Discord server](https://discord.gg/m2P7v8Y2qR) |
| [Telegram](https://t.me/tizentubeofficial) |
| [Matrix space](https://matrix.to/#/!BLE5ubNYktI30e8K0j:matrix.6513006.xyz) |
| [Upstream TizenTube Cobalt (reisxd)](https://github.com/reisxd/tizenTubeCobalt) |

## 📜 License

TizenTube Cobalt is based on Cobalt and Chromium (BSD-style license, see [LICENSE](LICENSE)). The built-in TizenTube userscript is under GPL-3.0.
