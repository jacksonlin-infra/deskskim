# 从源码构建 DeskSkim

[English](building.md) · **简体中文**

DeskSkim 由一个固定版本的 Deskflow、一组补丁和新增源码组成，由 `tools/build_fork.py` 合成：

1. 校验 `upstream/deskflow/` 与 Deskflow v1.27.0 完全一致。
2. 把这份源码导出到仓库外的工作目录。
3. 应用 `src/fork/` 里的补丁，加入 `src/` 里的组件。
4. 用 CMake 和 Ninja 配置并编译。

请使用 Git 克隆。脚本通过 Git 读取源码，GitHub 的 ZIP 下载包无法构建。

```sh
git clone --depth 1 https://github.com/jacksonlin-infra/deskskim.git
cd deskskim
```

## 环境要求

- Python 3.9 或更高版本、Git、CMake、Ninja
- 支持 C++20 的编译器：macOS 用 Xcode 命令行工具，Linux 用 GCC，Windows 用 x64 MSVC 开发命令环境
- Qt 6.7 或更高版本，包含 LinguistTools、SVG 和 Translations。发布包使用 Qt 6.9.3，打包脚本也要求这个版本
- OpenSSL 3 开发库
- Linux 还需要 [Deskflow 所需的平台依赖](../upstream/deskflow/docs/dev/build.md)和 PipeWire 开发文件，Ubuntu 上是 `libpipewire-0.3-dev`

## 构建

```sh
python3 tools/build_fork.py --work-dir /path/to/deskskim-build --parallel 4 -- \
  -DCMAKE_PREFIX_PATH=/path/to/qt \
  -DCMAKE_PROGRAM_PATH=/path/to/qt/bin \
  -DOPENSSL_ROOT_DIR=/path/to/openssl
```

`--` 之后的参数传给 CMake，产物在 `/path/to/deskskim-build/build/bin`。复用同一个工作目录即可增量构建。只想生成打好补丁的源码，在 `--` 前加 `--prepare-only`，结果在 `/path/to/deskskim-build/src`。

## 测试

```sh
DESKSKIM_QT=/path/to/qt DESKSKIM_OPENSSL=/path/to/openssl tools/test_fork.sh
```

脚本会编译产品，并在临时用户目录中运行单元测试。有两组 macOS 测试会改动剪贴板或发送真实按键，脚本会跳过。可以传入名称只跑一部分，例如 `tools/test_fork.sh ProductView`。

Omarchy 客户端有单独的测试，在装有 GTK 4 和 PyGObject 的 Linux 上运行：

```sh
cd tools/omarchy
python3 -m unittest test_check_session test_desk_client test_product_view
```

## 打包

### macOS

```sh
bash src/fork/package_macos.sh /path/to/deskskim-build /path/to/qt dist/DeskSkim-macos.dmg
```

默认使用 ad-hoc 签名，每次更新后 macOS 可能要求重新授权。有签名身份时，用 `APPLE_CODESIGN_DEV` 指定。如果核心静态链接了 OpenSSL，用 `DESKSKIM_MACOS_OPENSSL_RUNTIME` 指定匹配的 OpenSSL 3 动态库目录。输出名以 `.zip` 结尾时生成 ZIP。

### Windows

在 x64 MSVC 开发命令环境中运行。安装包需要 [Inno Setup 6](https://jrsoftware.org/isinfo.php)，`ISCC.exe` 不在默认位置时传 `--iscc`。

```text
python src/fork/package_windows.py --build <work>/build --source <work>/src --openssl-bin <OpenSSL-bin> --msvc-redist <x64-Microsoft.VC143.CRT> --qt-sbom <Qt>/sbom --notices src/fork/licenses --version <版本号> --installer dist/DeskSkim-setup.exe
```

需要便携版时再加 `--output <文件.zip>`。安装包会添加 Windows 防火墙规则，便携版不会。

### Ubuntu 24.04

将 Qt 6.9.3、libei 1.3.0 和 libportal 0.10.0 分别构建到独立前缀，库目录都设为 `lib`。这个版本的 libportal 提供 Wayland 剪贴板接口。Qt 需要 ICU、Tools、SVG、Translations 和 Wayland 模块。打包还需要 `dpkg-dev`、`desktop-file-utils` 和 [ICU 许可文件](https://github.com/unicode-org/icu/blob/release-73-2/icu4c/LICENSE)。

```sh
export PKG_CONFIG_PATH="$LIBPORTAL_PREFIX/lib/pkgconfig:$LIBEI_PREFIX/lib/pkgconfig"
python3 tools/build_fork.py --work-dir "$WORK" --parallel 3 -- \
  -DCMAKE_PREFIX_PATH="$QT_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
  '-DCMAKE_INSTALL_RPATH=$ORIGIN/../lib'

bash src/fork/package_ubuntu.sh "$WORK/build" "$QT_PREFIX" "$LIBEI_PREFIX" \
  "$LIBPORTAL_PREFIX" "$LIBEI_SOURCE" "$LIBPORTAL_SOURCE" "$ICU_LICENSE" dist/deskskim.deb
```

### Omarchy

Omarchy 使用 GTK 窗口和打过补丁的 [Waynergy](https://github.com/r-c-f/waynergy) 0.0.17 客户端，不使用 Qt 主程序。请在已更新到最新的 Omarchy 或 Arch x86_64 上构建，因为程序会链接系统自带的 OpenSSL 和 Qt。

```sh
python3 tools/build_fork.py --work-dir "$WORK" --prepare-only
python3 src/omarchy-clipboard/build.py --source "$WAYNERGY_0_0_17_SOURCE" \
  --output "$WORK/omarchy-bin" --authenticated-fork "$WORK/src"
python3 tools/omarchy/package_product_preview.py --bin "$WORK/omarchy-bin" --output dist/deskskim-omarchy.tar.gz
```
