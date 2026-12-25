<div align="center">

<img src="src/fork/product-ui/app-icon.png" width="96" alt="DeskSkim icon">

# DeskSkim

**One keyboard, mouse, clipboard, and microphone for all the computers on your desk.**

[![Latest release](https://img.shields.io/github/v/release/jacksonlin-infra/deskskim)](https://github.com/jacksonlin-infra/deskskim/releases/latest)
[![License: GPL-2.0-only](https://img.shields.io/badge/license-GPL--2.0--only-blue)](LICENSE)
![Platforms: Windows, macOS, Ubuntu, Omarchy](https://img.shields.io/badge/platforms-Windows%20%7C%20macOS%20%7C%20Ubuntu%20%7C%20Omarchy-lightgrey)

**English** · [简体中文](README.zh-CN.md)

[Download](https://github.com/jacksonlin-infra/deskskim/releases/latest) · [Quick start](#quick-start) · [Documentation](#documentation) · [Report a problem](https://github.com/jacksonlin-infra/deskskim/issues)

</div>

![DeskSkim on a Windows controller with two Macs and an Omarchy computer connected](docs/screenshot/main-device-en.png)

**[Watch the 45-second video](https://jacksonlin-infra.github.io/deskskim/#film)** or try the interactive demos on the website.

DeskSkim is a free and open-source software KVM for people who use several Windows, macOS, and Linux computers side by side. Move the pointer across a screen edge and your keyboard and mouse control the next computer. Text, images, files, and microphone audio can follow you there.

Each computer keeps its own operating system and applications. DeskSkim connects them directly over your local network, with no account or cloud service.

DeskSkim is based on [Deskflow](https://github.com/deskflow/deskflow). It adds image clipboard sharing, region capture, file transfer, microphone sharing, and a new interface.

## Features

- **Keyboard and mouse sharing.** Arrange the screens to match your desk and cross any touching edge. Shake the mouse to return to the controller. Set the pointer speed for each device.
- **Finds the controller for you.** Pick it from a list on the same network instead of typing an address. If its address changes later, paired computers reconnect by themselves.
- **Smooth scrolling on a Mac.** The controller's mouse wheel scrolls a controlled Mac continuously instead of jumping line by line.
- **Clipboard for text and images.** Copy on one computer and paste on another, in both directions. Screenshots work too.
- **Region capture.** One shortcut captures an area on whichever computer you are controlling and puts it on the clipboard.
- **Files and links.** Drop files or folders on a device to send them, up to 1 GB per file. Open a copied web link in another computer's browser.
- **Files to and from a phone.** Scan a QR code with the phone's camera and exchange files in its browser. The phone needs no app.
- **Microphone sharing.** Use the microphone on a Windows controller for dictation, recording, and meetings on the other computers.
- **Sound on the controller.** [Hear the computer you are controlling](docs/configuration.md#playing-the-sound-of-a-controlled-computer) through the speakers or headphones of a Windows controller. Turn on Sound Stick to keep one computer playing wherever the pointer is.
- **Shortcuts across devices.** Lock several computers at once, [turn on their screens](docs/configuration.md#turn-on-all-screens), open the file window, or switch input methods with Caps Lock.
- **Pairing and permissions.** Connections use TLS, and new devices must match a pairing code. Each computer decides what the others may do.

## Screenshots

| File sharing | Shortcuts |
| --- | --- |
| ![Files page with connected devices and recent transfers](docs/screenshot/main-sharing-en.png) | ![Shortcuts page](docs/screenshot/main-shortcut-en.png) |

| Settings | Controlled computer |
| --- | --- |
| ![Settings page](docs/screenshot/main-setting-en.png) | ![Connect page on a controlled Mac](docs/screenshot/slaver-device-en.png) |

## Supported platforms

The **controller** is the computer with the physical keyboard and mouse. The others are **controlled** computers. A Windows controller is the recommended and most tested setup.

| System | Controller | Controlled | Sends microphone | Package |
| --- | :---: | :---: | :---: | --- |
| Windows 11, x64 | Recommended | Yes | Yes | `windows-x64-setup.exe` |
| macOS, Apple silicon | Yes | Yes | No | `macos-arm64.dmg` |
| macOS 12 or later, Intel | Yes | Yes | No | `macos-x86_64.dmg` |
| Ubuntu 24.04, x64 | Yes | Yes | No | `ubuntu-24.04-amd64.deb` |
| Omarchy, x64 | No | Yes | No | [`omarchy-x64.tar.gz`](docs/configuration.md#omarchy) |

Any controlled computer can receive microphone audio through a [virtual microphone](docs/configuration.md#virtual-microphone). Computers controlled with macOS 14.2 or later, Ubuntu, or Omarchy can play their own sound on a Windows controller.

## Install

Download the package for each computer from the [latest release](https://github.com/jacksonlin-infra/deskskim/releases/latest).

- **Windows:** run the installer, then open DeskSkim from the Start menu.
- **macOS:** open the DMG and drag DeskSkim into Applications.
- **Ubuntu:** run `sudo apt install ./DeskSkim-*-ubuntu-24.04-amd64.deb` in the download folder.
- **Omarchy:** follow the [Omarchy instructions](docs/configuration.md#omarchy).

The packages are not signed with a paid developer certificate, so the system may warn you the first time. On macOS, try to open DeskSkim once, then choose **Open Anyway** under **System Settings → Privacy & Security**. On Windows, choose **More info → Run anyway**. You can check a download against the SHA-256 value on the release page.

## Quick start

1. Install DeskSkim on every computer, and connect them to the same trusted local network.
2. On the computer with the keyboard and mouse, choose the controller role and click **Start sharing**.
3. On each other computer, choose the controlled role. On the **Connect** page, click **Connect** next to your controller, and compare the pairing code on both screens before you approve. If the controller is not listed, enter the address it shows under **Add device**, or see [The controller is not found](docs/configuration.md#the-controller-is-not-found).
4. On the controller's **Devices** page, drag the screens to match your desk. Move the pointer across an edge to switch.
5. On each computer, choose what the others may do under **Settings → Permissions**.

On macOS, allow Accessibility and Screen Recording when asked. After an update, you may need to turn these permissions off and on again. See [Setup and configuration](docs/configuration.md) for details.

## Security and privacy

DeskSkim is designed for computers you own on a trusted local network. Do not expose its ports to the internet: TCP and UDP 24881, and TCP 24882 to 24902 for phones. A paired controller can type and click on a controlled computer, so only approve devices you recognize. Exchange files with a phone only on a Wi-Fi network you trust. These transfers are not encrypted by default. [Encryption](docs/configuration.md#encrypt-phone-transfers) stops others from reading along, but not someone who actively pretends to be your computer. [SECURITY.md](SECURITY.md) explains how to report a vulnerability privately.

## Documentation

- [Setup and configuration](docs/configuration.md): permissions, finding the controller, turning on all screens, virtual microphone, scrolling and pointer speed, files to and from a phone, file locations, and Omarchy
- [Build from source](docs/building.md): requirements, tests, and packaging
- [Contributing](CONTRIBUTING.md): bug reports and pull requests
- [Releases](https://github.com/jacksonlin-infra/deskskim/releases): downloads and release notes

## Build from source

You need Python 3.9 or later, Git, CMake, Ninja, a C++20 compiler, Qt 6.7 or later, and OpenSSL 3.

```sh
git clone --depth 1 https://github.com/jacksonlin-infra/deskskim.git
cd deskskim
python3 tools/build_fork.py --work-dir /path/to/deskskim-build --parallel 4 -- \
  -DCMAKE_PREFIX_PATH=/path/to/qt -DOPENSSL_ROOT_DIR=/path/to/openssl
```

| Path | Contents |
| --- | --- |
| `upstream/deskflow/` | Unmodified Deskflow v1.27.0 source |
| `src/fork/` | Patches to Deskflow, the DeskSkim interface, and packaging scripts |
| `src/clipboard/`, `src/audio/`, `src/actions/` | Clipboard and capture, microphone and sound, and files and shortcuts |
| `src/discovery/` | Finding controllers on the local network |
| `src/scroll/` | Smooth scrolling and pointer speed |
| `src/phone/` | The phone transfer service and its web page |
| `src/omarchy-clipboard/`, `tools/omarchy/` | The Omarchy client and its GTK window |
| `tools/` | Build and test entry points |

## Contributing

Bug reports and pull requests are welcome, in English or Chinese. Please read [CONTRIBUTING.md](CONTRIBUTING.md) first.

## License

DeskSkim is licensed under [GPL-2.0-only](LICENSE) with an [OpenSSL linking exception](upstream/deskflow/LICENSES/LicenseRef-OpenSSL-Exception.txt), the same terms as Deskflow. The Omarchy client code in `src/omarchy-clipboard/` is MIT. [NOTICE.md](NOTICE.md) lists the details and third-party components.

## Acknowledgments

DeskSkim builds on the work of the [Deskflow](https://github.com/deskflow/deskflow) community and its predecessors, Synergy and Barrier. Smooth scrolling is ported from [LinearMouse](https://github.com/linearmouse/linearmouse). The Omarchy client uses [Waynergy](https://github.com/r-c-f/waynergy).
