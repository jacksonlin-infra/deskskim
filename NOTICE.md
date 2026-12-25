# Licensing notices

DeskSkim is a derivative work of [Deskflow](https://github.com/deskflow/deskflow) v1.27.0 (commit `081f6478e654a112168879e67a41ce7d7e4ae3af`).

## DeskSkim license

Copyright (c) 2026 DeskSkim contributors. Portions copyright the Deskflow, Barrier, and Synergy authors, as recorded in the source files.

DeskSkim is free software. You can redistribute it and modify it under the terms of the GNU General Public License **version 2 only**, as published by the Free Software Foundation. The full text is in [LICENSE](LICENSE). It is distributed in the hope that it will be useful, but without any warranty.

As a special exception, the copyright holders give permission to link this program with the OpenSSL library and to distribute linked combinations of the two. The full wording is in [LicenseRef-OpenSSL-Exception](upstream/deskflow/LICENSES/LicenseRef-OpenSSL-Exception.txt).

SPDX expression: `GPL-2.0-only WITH LicenseRef-OpenSSL-Exception`

A file that carries its own SPDX identifier or license notice is covered by that notice. Files without one are covered by the license above, except in the directories listed below.

## Components in this repository under other terms

| Path | License |
| --- | --- |
| `upstream/deskflow/` | Unmodified Deskflow source. GPL-2.0-only with the OpenSSL exception, plus MIT and LGPL-2.1-only files listed in its [REUSE.toml](upstream/deskflow/REUSE.toml) |
| `src/omarchy-clipboard/` | [MIT](src/omarchy-clipboard/LICENSE). The patches apply to [Waynergy](https://github.com/r-c-f/waynergy) 0.0.17, which is [MIT](src/omarchy-clipboard/WAYNERGY-LICENSE) with the notices in [THIRD-PARTY-NOTICES.txt](src/omarchy-clipboard/THIRD-PARTY-NOTICES.txt) |
| `src/scroll/smooth_engine.h`, `src/scroll/smooth_tuning.h` | [MIT](src/fork/licenses/LinearMouse-MIT.txt). The smooth scrolling engine for macOS is a C++ port of `SmoothedScrollingEngine.swift` from [LinearMouse](https://github.com/linearmouse/linearmouse) 0.14.0, copyright (c) 2021-2024 LinearMouse, with DeskSkim's changes listed at the top of the file |
| `src/phone/qrcodegen.cpp`, `src/phone/qrcodegen.hpp` | [MIT](src/fork/licenses/QR-Code-generator-MIT.txt). Unmodified C++ files of the [QR Code generator library](https://github.com/nayuki/QR-Code-generator) v1.8.0, copyright (c) Project Nayuki |

DeskSkim's changes to Deskflow are kept as separate patch files in `src/fork/`, and as new source files elsewhere in `src/`.

## Libraries shipped in the release packages

These libraries are dynamically linked and unmodified. Each package includes their license texts.

| Library | License | Source |
| --- | --- | --- |
| Qt 6.9.3 | LGPL-3.0-only, GPL-2.0-only, or GPL-3.0-only, depending on the module | [download.qt.io](https://download.qt.io/archive/qt/6.9/6.9.3/submodules/) |
| OpenSSL 3 | Apache-2.0 | [openssl/openssl](https://github.com/openssl/openssl/releases) |
| libei 1.3.0 (Ubuntu package) | MIT | [libinput/libei](https://gitlab.freedesktop.org/libinput/libei/-/tree/1.3.0) |
| libportal 0.10.0 (Ubuntu package) | LGPL-3.0-only | [flatpak/libportal](https://github.com/flatpak/libportal/tree/0.10.0) |
| ICU 73 (Ubuntu package) | Unicode-3.0 and ICU licenses | [unicode-org/icu](https://github.com/unicode-org/icu/tree/release-73-2) |

BlackHole and VB-CABLE are not part of DeskSkim. The app downloads their official installers only when you ask for a virtual microphone, and their own licenses apply.

DeskSkim is an independent project and is not affiliated with or endorsed by Deskflow. Please do not report DeskSkim problems to Deskflow.
