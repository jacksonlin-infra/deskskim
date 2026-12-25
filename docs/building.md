# Build DeskSkim from source

**English** · [简体中文](building.zh-CN.md)

DeskSkim is a set of patches and new source files on top of a pinned Deskflow release. `tools/build_fork.py` puts them together:

1. It checks that `upstream/deskflow/` matches Deskflow v1.27.0 exactly.
2. It exports that source to a work directory outside the repository.
3. It applies the patches in `src/fork/` and adds the components in `src/`.
4. It configures and builds the result with CMake and Ninja.

Use a Git clone. The script reads the source through Git, so it does not work from GitHub's ZIP download.

```sh
git clone --depth 1 https://github.com/jacksonlin-infra/deskskim.git
cd deskskim
```

## Requirements

- Python 3.9 or later, Git, CMake, and Ninja
- a C++20 compiler: Xcode command line tools on macOS, GCC on Linux, or the x64 MSVC developer environment on Windows
- Qt 6.7 or later with LinguistTools, SVG, and Translations. The release packages use Qt 6.9.3, and the packaging scripts expect that version.
- OpenSSL 3 development files
- on Linux, the [platform packages Deskflow needs](../upstream/deskflow/docs/dev/build.md) and the PipeWire development files, `libpipewire-0.3-dev` on Ubuntu

## Build

```sh
python3 tools/build_fork.py --work-dir /path/to/deskskim-build --parallel 4 -- \
  -DCMAKE_PREFIX_PATH=/path/to/qt \
  -DCMAKE_PROGRAM_PATH=/path/to/qt/bin \
  -DOPENSSL_ROOT_DIR=/path/to/openssl
```

Options after `--` go to CMake. The programs end up in `/path/to/deskskim-build/build/bin`. Use the same work directory again for an incremental build. Add `--prepare-only` before `--` to write the patched source to `/path/to/deskskim-build/src` without compiling it.

## Test

```sh
DESKSKIM_QT=/path/to/qt DESKSKIM_OPENSSL=/path/to/openssl tools/test_fork.sh
```

This builds the product and runs the unit tests with a temporary home directory. It skips the two macOS suites that would change your clipboard or send real key events. Pass a name pattern to run part of the tests, for example `tools/test_fork.sh ProductView`.

The Omarchy client has its own tests. Run them on Linux with GTK 4 and PyGObject:

```sh
cd tools/omarchy
python3 -m unittest test_check_session test_desk_client test_product_view
```

## Package

### macOS

```sh
bash src/fork/package_macos.sh /path/to/deskskim-build /path/to/qt dist/DeskSkim-macos.dmg
```

The package is ad-hoc signed unless `APPLE_CODESIGN_DEV` names a signing identity. With ad-hoc signing, macOS may ask for permissions again after each update. If the build links OpenSSL statically, set `DESKSKIM_MACOS_OPENSSL_RUNTIME` to a directory with the matching OpenSSL 3 dynamic libraries. An output name that ends in `.zip` creates a ZIP archive.

### Windows

Run this in the x64 MSVC developer environment. The installer needs [Inno Setup 6](https://jrsoftware.org/isinfo.php). Pass `--iscc` if `ISCC.exe` is not in its default location.

```text
python src/fork/package_windows.py --build <work>/build --source <work>/src --openssl-bin <OpenSSL-bin> --msvc-redist <x64-Microsoft.VC143.CRT> --qt-sbom <Qt>/sbom --notices src/fork/licenses --version <version> --installer dist/DeskSkim-setup.exe
```

Add `--output <file.zip>` to create a portable ZIP as well. The installer adds Windows Firewall rules, the portable version does not.

### Ubuntu 24.04

Build Qt 6.9.3, libei 1.3.0, and libportal 0.10.0 into their own prefixes, each with `lib` as the library directory. This libportal version provides the Wayland clipboard interface. Qt needs the ICU, Tools, SVG, Translations, and Wayland modules. Packaging also needs `dpkg-dev`, `desktop-file-utils`, and the [ICU license file](https://github.com/unicode-org/icu/blob/release-73-2/icu4c/LICENSE).

```sh
export PKG_CONFIG_PATH="$LIBPORTAL_PREFIX/lib/pkgconfig:$LIBEI_PREFIX/lib/pkgconfig"
python3 tools/build_fork.py --work-dir "$WORK" --parallel 3 -- \
  -DCMAKE_PREFIX_PATH="$QT_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
  '-DCMAKE_INSTALL_RPATH=$ORIGIN/../lib'

bash src/fork/package_ubuntu.sh "$WORK/build" "$QT_PREFIX" "$LIBEI_PREFIX" \
  "$LIBPORTAL_PREFIX" "$LIBEI_SOURCE" "$LIBPORTAL_SOURCE" "$ICU_LICENSE" dist/deskskim.deb
```

### Omarchy

Omarchy uses a GTK window and a patched [Waynergy](https://github.com/r-c-f/waynergy) 0.0.17 client instead of the Qt application. Build it on an up-to-date Omarchy or Arch x86_64 system, because the programs link against the system's OpenSSL and Qt.

```sh
python3 tools/build_fork.py --work-dir "$WORK" --prepare-only
python3 src/omarchy-clipboard/build.py --source "$WAYNERGY_0_0_17_SOURCE" \
  --output "$WORK/omarchy-bin" --authenticated-fork "$WORK/src"
python3 tools/omarchy/package_product_preview.py --bin "$WORK/omarchy-bin" --output dist/deskskim-omarchy.tar.gz
```
