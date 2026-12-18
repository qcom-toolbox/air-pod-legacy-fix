<p align="center">
  <img src="logo.svg" width="160" alt="Pod Revive logo">
</p>

<h1 align="center">Pod Revive</h1>

<p align="center"><b>Apple said no, I asked Claude, he said sure.</b></p>

<p align="center">
A jailbreak tweak that makes new AirPods (AirPods 4 and friends) actually work on old 32-bit iOS 9 devices.
</p>

---

## The problem

Pair AirPods 4 with an iPod touch 5 (or any iOS 7–13 device) and they connect, then disconnect after roughly 30 seconds. If you hear anything at all, it's a second of audio or garbage.

Same AirPods on a cheap Android phone: work fine.

## The fix

It turned out to be two separate bugs in `BTServer`, iOS 9's Bluetooth daemon:

1. **Broken audio timestamps.** Every audio packet carries an RTP timestamp that should count audio *samples*. iOS 9 writes *milliseconds* instead (it advances by ~23 per packet instead of 1024). Older earbuds didn't care. New AirPods schedule playback from those timestamps, so they stay silent, send *Pause* after ~3 seconds, and drop off the air. Pod Revive rewrites every timestamp as a proper sample count.
2. **"Are you an Apple device?"** Over the hands-free link the AirPods send `AT+XAPL`. iOS 9 answers `+XAPL=iPhone,15`, so the AirPods wait for modern Apple-only features the old OS can't deliver, and hang up after 10 seconds. Pod Revive makes the iPod answer `ERROR`, like a basic phone.

The timestamp fix covers both codecs, so you keep AAC, the better-sounding one, by default.

## Install

### Cydia

1. **Sources → Edit → Add**
2. Enter `https://qcom-toolbox.github.io/air-pod-legacy-fix/`
3. Install **Pod Revive**

### iFile / Filza

1. Download the latest `.deb` from [Releases](https://github.com/qcom-toolbox/air-pod-legacy-fix/releases/latest)
2. Open it in iFile (tap **Installer**) or Filza (tap **Install**)

Then connect your AirPods and press play. No respring or reboot needed: Bluetooth restarts once during install.

## Compatibility

| | |
|---|---|
| **Tested** | iPod touch 5 (iPod5,1), iOS 9.3.5, AirPods 4 |
| **Should work** | other 32-bit devices on iOS 9.3.5 (same `BTServer` build) |
| **Requires** | a jailbreak with Cydia Substrate (`cynject`) |

Two of the fixes hook exact code locations in the iOS 9.3.5 `BTServer`. Before hooking, Pod Revive checks the code bytes and **leaves anything it doesn't recognise alone**, so on other iOS versions it won't crash anything, it just only applies the handshake fix. Testers on iOS 7, 8 and 10 are welcome: open an issue with your device, iOS version and `/var/mobile/Library/Logs/PodRevive.log`.

## How it loads

Some iOS 9 jailbreaks (e.g. the iocaste untether) don't let Substrate inject into Apple's system daemons at launch. So Pod Revive ships a tiny watcher (`/usr/libexec/podrevive-inject`, started by `com.qcom-toolbox.podrevive` in `/Library/LaunchDaemons`) that attaches the tweak to `BTServer` with `cynject` every time Bluetooth starts.

## Troubleshooting

- **Check it's running:** `cat /var/mobile/Library/Logs/PodRevive.log`. You should see `RTP timestamp hook installed` and `basic-phone mode: patched XAPL=1`.
- **Handshake mode:** put one word in `/var/mobile/Library/Preferences/PodRevive.txt`:
  `basic` (default, answer like a basic phone), `2` (claim to be an iPhone with battery reporting only, like Android), or `off`.
- **Audio problems?** Force the basic SBC codec: `touch /var/mobile/Library/Preferences/PodRevive-sbc`, then `killall BTServer`. Delete the file to go back to AAC.
- **Uninstall:** remove it in Cydia, or `dpkg -r com.qcom-toolbox.podrevive`. Bluetooth restarts stock.

## Build

Needs [Theos](https://theos.dev) and the iOS 9.3 SDK.

```bash
make package FINALPACKAGE=1
./repack-legacy.sh   # gzip + ./-prefixed paths for iOS 9's old dpkg
```

## License

[GPL-3.0](LICENSE). Not affiliated with Apple. AirPods is a trademark of Apple Inc.
