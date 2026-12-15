# 💠 TizenTube Cobalt

<p align="center">
    <img width="600px" src=".github/assets/TizenTube Cobalt Banner.png">
    <br>
</p>

> ### What's new in this fork
>
> - 🖥️ **Fixed on the 32-bit NVIDIA SHIELD TV (2019)**: no more frozen or glitching UI, and no black screen with Dolby Digital / passthrough audio.
> - 🔄 **Background updates**: new versions are downloaded from this repository's releases while you watch, then installed in one click. No adb needed.
> - ⚡ **Faster startup and smoother UI**: per-device performance tuning and a release (non-debuggable) build.
> - 🔊 **Sound enhancement**: 10-band equalizer with presets, bass modes, dynamics, crossfeed and treble restoration, from the player's settings.
> - 🎞️ **Better playback**: hardware VP9 preferred over software AV1, best AAC/Opus audio stream, and the right frame rate switch on "seamless only" TVs.
> - 🐞 **Debug overlay**: codec, decoder, bitrates, dropped frames, picture/sound sync, audio chain, CPU, temperature and memory, from the player's settings.
> - 🏷️ **4K / 8K / HDR badges** on video thumbnails, next to the views and date.
> - 🏠 **Recommendations on the home screen**: a "TizenTube" channel on Android TV and the Top Shelf on Apple TV, with age-restricted videos filtered out.
> - 🍏 **Apple TV app** (tvOS 26.2 or later): hardware VP9 up to 4K60 HDR10, with TizenTube built in.

**TizenTube Cobalt** is an app based on [Cobalt](https://cobalt.dev) that enhances your favourite streaming website viewing experience by removing ads, adding [SponsorBlock](https://sponsor.ajay.app/) support, and providing useful features like video speed control.

<details>
<summary><strong>What is Cobalt?</strong></summary>

Cobalt is a lightweight, cross-platform application container and runtime for HTML5-based apps, originally developed by Google for embedded and resource-constrained devices (like smart TVs, set-top boxes, and game consoles). It implements a subset of the W3C HTML5 standard and runs web apps with high performance on a wide range of hardware.

</details>

## ✨ Features

- 🛑 **Ad Blocker**: Enjoy your favourite streaming website without interruptions from ads.
- ❗ **SponsorBlock Support**: Automatically skip sponsored segments in videos.
- ⏭️ **Video Speed Control**: Adjust playback speed to your preference.
- 🔺 **[DeArrow](https://dearrow.ajay.app/) Support**: Remove clickbait and misleading video titles.
- ➕ **More to come!** Request features via [issues](https://github.com/reisxd/TizenTube/issues/new).

## ⬇️ Download

Get the latest release for your platform:

<p align="left">
    <a href="https://github.com/DominoLeChat/TizenTubeCobalt/releases/latest">
        <picture>
            <img width="250px"
                src=".github/assets/TizenTube Download Latest Release Button.png" />
        </picture>
    </a>
</p>

> 💡 For a better experience, preferably use TizenTube Cobalt on a [**Google TV certified device.**](https://www.androidtv-guide.com/)

## ❓ How to Install

### Android TV

1. Download the latest release from the link above: `-arm.apk` for 32-bit devices (such as the 2019 SHIELD TV), `-arm64.apk` for 64-bit ones. If unsure, take `-arm.apk`: it runs everywhere.
2. Sideload or install the app on your device (using a file manager, the *Downloader* app or ADB).
3. Open the app and enjoy an enhanced streaming experience! Later versions are downloaded in the background and offered in one click.

### Apple TV

1. Download `TizenTube-Cobalt-tvOS.ipa` from the latest release.
2. Install it with a sideloading tool that signs it with your Apple account, such as ATVLoadly or Sideloadly. With a free account, the app must be re-signed every 7 days.
3. From a Mac with Xcode, `.github/tizentube/tvos/compiler-sur-mac.sh` builds the app and `.github/tizentube/tvos/installer-apple-tv.sh` signs and installs it.

There is no in-app updater on Apple TV: install new versions the same way.

## 🌐 Community & Support

| Links |
| ------------- |
| [r/TizenTube Subreddit](https://www.reddit.com/r/TizenTube/)  |
| [Discord Server](https://discord.gg/m2P7v8Y2qR)  | 
| [Telegram](https://t.me/tizentubeofficial)  |
| [Matrix Space](https://matrix.to/#/!BLE5ubNYktI30e8K0j:matrix.6513006.xyz)  |
| [Report Issues / Request Features](https://github.com/reisxd/tizenTubeCobalt/issues)  |
