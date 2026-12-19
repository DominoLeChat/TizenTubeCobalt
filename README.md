# 💠 TizenTube Cobalt

<p align="center">
    <img width="600px" src=".github/assets/TizenTube Cobalt Banner.png">
    <br>
</p>

<p align="center">
    <strong>📺 Android TV / Google TV</strong> &nbsp;·&nbsp; <strong>🍏 Apple TV</strong>
</p>

**TizenTube Cobalt** is a TV app based on [Cobalt](https://cobalt.dev) that improves your favourite streaming website: no ads, [SponsorBlock](https://sponsor.ajay.app/), [DeArrow](https://dearrow.ajay.app/), speed control, sound enhancement and more. It runs on **Android TV / Google TV** and on **Apple TV**, from the same code and with the same features.

<details>
<summary><strong>What is Cobalt?</strong></summary>

Cobalt is a lightweight, cross-platform application container and runtime for HTML5-based apps, originally developed by Google for embedded and resource-constrained devices (like smart TVs, set-top boxes, and game consoles). It implements a subset of the W3C HTML5 standard and runs web apps with high performance on a wide range of hardware.

</details>

## ✨ Features

On both platforms:

- 🛑 **Ad blocker**: watch without interruptions from ads.
- ❗ **SponsorBlock**: automatically skip sponsored segments.
- 🔺 **DeArrow**: remove clickbait titles and thumbnails.
- ⏭️ **Speed control**: adjust playback speed to your preference.
- 🔊 **Sound enhancement**: 10-band equalizer with presets, bass modes, dynamics, crossfeed and treble restoration, from the player's settings.
- 🔍 **Video upscale** (always on, no setting): Apple's AI super-resolution on Apple TV (tvOS 26+); on Android TV, use the device's own AI upscaling (SHIELD TV: system setting "AI upscaling").
- 🏷️ **4K / 8K / HDR badges** on video thumbnails, next to the views and date.
- 🏠 **Recommendations on the home screen**, with age-restricted videos filtered out.
- 🐞 **Debug overlay**: codec, decoder, bitrates, dropped frames, picture/sound sync, audio chain, CPU and memory, from the player's settings.
- 🔄 **Updates**: you always know when a new version is out (see below).

| | 📺 Android TV / Google TV | 🍏 Apple TV |
| --- | --- | --- |
| Devices | Android TV 7 or later, 32 or 64-bit (one APK for all) | Apple TV 4K, tvOS 26.2 or later |
| Video | Hardware VP9 and AV1 when the device has them, HDR, frame rate switching (also on "seamless only" TVs) | Hardware VP9 up to 4K60 HDR10 |
| Sound enhancement | All audio | Opus and AAC (stereo) |
| Home screen | "TizenTube" channel (recommendations) | TizenTube image in the Top Shelf |
| Updates | Downloaded in the background, installed in one click | A notice tells you; you install it yourself (sideloading) |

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

## ❓ How to install

### 📺 Android TV / Google TV

1. Download `TizenTubeCobalt-vX.Y.Z.apk`. The same APK works on every device: Android installs the 64-bit version on 64-bit devices and the 32-bit version on the others, such as the 2019 NVIDIA SHIELD TV.
2. Install it with a file manager, the *Downloader* app or ADB.
3. That's it. Later versions are downloaded in the background while you watch, then offered with an **Install** button. Your settings are kept.

> 💡 The `-arm.apk` and `-arm64.apk` files of a release are copies of the same APK, kept so that versions 2.1.x and earlier can update themselves.

### 🍏 Apple TV

1. Download `TizenTube-Cobalt-tvOS.ipa`.
2. Install it with a sideloading tool that signs it with your Apple account, such as ATVLoadly or Sideloadly. With a free account, the app must be re-signed every 7 days.
3. Or, from a Mac with Xcode: `.github/tizentube/tvos/compiler-sur-mac.sh` builds the app and `.github/tizentube/tvos/installer-apple-tv.sh` signs and installs it.

Apple TV apps cannot update themselves outside the App Store. When a new version is out, a notice shows for a few seconds in the top right corner (at most once a day, never over a playing video): install it the same way.

**Good to know:** tvOS does not allow JIT compilers in third-party apps, so the interface is a little slower than on Android TV and the first launch takes longer. The Apple TV has no AV1 decoder.

## 🌐 Community & Support

| Links |
| ------------- |
| [r/TizenTube Subreddit](https://www.reddit.com/r/TizenTube/)  |
| [Discord Server](https://discord.gg/m2P7v8Y2qR)  | 
| [Telegram](https://t.me/tizentubeofficial)  |
| [Matrix Space](https://matrix.to/#/!BLE5ubNYktI30e8K0j:matrix.6513006.xyz)  |
| [Report Issues / Request Features](https://github.com/reisxd/tizenTubeCobalt/issues)  |
