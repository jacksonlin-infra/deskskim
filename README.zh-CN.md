<div align="center">

<img src="src/fork/product-ui/app-icon.png" width="96" alt="DeskSkim 图标">

# DeskSkim

**桌面上的所有电脑，共用一套键盘、鼠标、剪贴板和麦克风。**

[![最新版本](https://img.shields.io/github/v/release/jacksonlin-infra/deskskim)](https://github.com/jacksonlin-infra/deskskim/releases/latest)
[![许可证：GPL-2.0-only](https://img.shields.io/badge/license-GPL--2.0--only-blue)](LICENSE)
![平台：Windows、macOS、Ubuntu、Omarchy](https://img.shields.io/badge/platforms-Windows%20%7C%20macOS%20%7C%20Ubuntu%20%7C%20Omarchy-lightgrey)

[English](README.md) · **简体中文**

[下载](https://github.com/jacksonlin-infra/deskskim/releases/latest) · [快速开始](#快速开始) · [文档](#文档) · [报告问题](https://github.com/jacksonlin-infra/deskskim/issues)

</div>

![DeskSkim 主控设备页：Windows 主控连接两台 Mac 和一台 Omarchy](docs/screenshot/main-device.png)

**[看 45 秒视频](https://jacksonlin-infra.github.io/deskskim/?lang=zh#film)**，也可以在网页上动手试试。

DeskSkim 是一款免费开源的软件 KVM，适合同时使用多台 Windows、macOS 和 Linux 电脑的人。鼠标移过屏幕边缘，键盘和鼠标就转去控制另一台电脑，文字、图片、文件和麦克风声音也能一起过去。

每台电脑照常运行自己的系统和应用。DeskSkim 通过局域网直接连接它们，不需要账号，也不经过云服务。

DeskSkim 基于 [Deskflow](https://github.com/deskflow/deskflow) 开发，增加了图片剪贴板、区域截图、文件传输、麦克风共享和全新的界面。

## 功能

- **共享键鼠**：按桌面上的实际位置摆放屏幕，越过相邻的边缘即可切换。晃动鼠标可以回到主控。每台设备可以单独调指针速度。
- **自动找到主控**：同一个网络里的主控会列出来，选一台就能配对，不用填地址。以后主控换了地址，已配对的电脑会自己连回去。
- **Mac 平滑滚动**：用主控的滚轮滚动被控的 Mac，画面连续移动，不会一格一跳。
- **文字和图片剪贴板**：在一台电脑复制，到另一台粘贴，双向可用，截图也可以。
- **区域截图**：同一个快捷键，截取键鼠当前所在电脑的画面，并存入剪贴板。
- **文件和链接**：把文件或文件夹拖到设备上即可发送，单个文件最大 1 GB。也可以在另一台电脑的浏览器里打开复制的链接。
- **和手机互传文件**：用手机相机扫电脑上的二维码，在浏览器里收发文件，手机不用装应用。
- **共享麦克风**：在其他电脑上使用 Windows 主控的麦克风，用于听写、录音和会议。
- **在主控听声音**：鼠标移到哪台电脑，就从 Windows 主控的扬声器或耳机里[听到哪台的声音](docs/configuration.zh-CN.md#在主控播放被控电脑的声音)。打开 Sound Stick 后，不管鼠标在哪，都一直播放选定的那台。
- **跨设备快捷操作**：一次锁定多台电脑、[点亮它们的屏幕](docs/configuration.zh-CN.md#点亮全部屏幕)、打开文件窗口，或用 Caps Lock 切换输入法。
- **配对和权限**：连接使用 TLS 加密，新设备需要核对配对码。每台电脑自己决定允许对方做什么。

## 界面预览

| 文件共享 | 快捷操作 |
| --- | --- |
| ![文件页：在线设备和最近的传输](docs/screenshot/main-sharing.png) | ![快捷操作页](docs/screenshot/main-shortcut.png) |

| 设置 | 被控端 |
| --- | --- |
| ![设置页](docs/screenshot/main-setting.png) | ![Mac 被控端的连接页](docs/screenshot/slaver-device.png) |

## 支持的平台

接着实体键鼠的电脑是**主控**，其他电脑是**被控**。推荐用 Windows 作主控，这也是测试最充分的组合。

| 系统 | 作主控 | 作被控 | 发送麦克风 | 安装包 |
| --- | :---: | :---: | :---: | --- |
| Windows 11（x64） | 推荐 | 支持 | 支持 | `windows-x64-setup.exe` |
| macOS（Apple 芯片） | 支持 | 支持 | 不支持 | `macos-arm64.dmg` |
| macOS 12 或更高版本（Intel） | 支持 | 支持 | 不支持 | `macos-x86_64.dmg` |
| Ubuntu 24.04（x64） | 支持 | 支持 | 不支持 | `ubuntu-24.04-amd64.deb` |
| Omarchy（x64） | 不支持 | 支持 | 不支持 | [`omarchy-x64.tar.gz`](docs/configuration.zh-CN.md#omarchy) |

所有被控电脑都可以通过[虚拟麦克风](docs/configuration.zh-CN.md#虚拟麦克风)接收麦克风声音。macOS 14.2 以上、Ubuntu 和 Omarchy 被控时，可以把自己的声音送到 Windows 主控播放。

## 安装

从[最新版本](https://github.com/jacksonlin-infra/deskskim/releases/latest)下载每台电脑对应的安装包。

- **Windows**：运行安装程序，再从「开始」菜单打开 DeskSkim。
- **macOS**：打开 DMG，把 DeskSkim 拖进「应用程序」。
- **Ubuntu**：在下载目录运行 `sudo apt install ./DeskSkim-*-ubuntu-24.04-amd64.deb`。
- **Omarchy**：按 [Omarchy 安装说明](docs/configuration.zh-CN.md#omarchy)操作。

安装包没有使用付费的开发者证书签名，第一次打开时系统可能会提示风险。macOS 上先尝试打开一次，再到「系统设置 → 隐私与安全性」点「仍要打开」。Windows 上点「更多信息 → 仍要运行」。可以用发布页上的 SHA-256 校验下载的文件。

## 快速开始

1. 在每台电脑上安装 DeskSkim，并连接到同一个可信的局域网。
2. 在接着键盘和鼠标的电脑上选择主控，点「开始共享」。
3. 在其他电脑上选择被控，在「连接」页点主控旁边的「连接」。核对两边屏幕上的配对码，一致再允许连接。列表里没有主控时，填写主控「添加设备」里显示的地址，或者看[找不到主控](docs/configuration.zh-CN.md#找不到主控)。
4. 在主控的「设备」页，按实际位置拖动屏幕。鼠标移过边缘即可切换。
5. 在每台电脑的「设置 → 权限」里，选择允许对方做什么。

macOS 会请求「辅助功能」和「屏幕录制」权限，请允许。更新后可能需要把这两个开关关掉再打开。详细说明见[安装与配置](docs/configuration.zh-CN.md)。

## 安全与隐私

DeskSkim 用于可信局域网内你自己的电脑，请不要把它的端口（TCP 和 UDP 24881，以及手机传文件用的 TCP 24882 到 24902）开放到公网。已配对的主控可以在被控电脑上打字和点击，请只允许你认识的设备。和手机互传文件请只在信得过的 Wi-Fi 里使用，默认不加密。[打开加密](docs/configuration.zh-CN.md#加密手机传输)能防旁听，防不了有人主动冒充这台电脑。安全漏洞请按 [SECURITY.md](SECURITY.md) 私下报告。

## 文档

- [安装与配置](docs/configuration.zh-CN.md)：系统权限、连接主控、点亮全部屏幕、虚拟麦克风、滚动与指针速度、和手机互传文件、文件位置和 Omarchy
- [从源码构建](docs/building.zh-CN.md)：环境要求、测试和打包
- [参与贡献](CONTRIBUTING.md#参与贡献)：报告问题和提交 PR
- [版本发布](https://github.com/jacksonlin-infra/deskskim/releases)：下载和更新说明

## 从源码构建

需要 Python 3.9 或更高版本、Git、CMake、Ninja、支持 C++20 的编译器、Qt 6.7 或更高版本，以及 OpenSSL 3。

```sh
git clone --depth 1 https://github.com/jacksonlin-infra/deskskim.git
cd deskskim
python3 tools/build_fork.py --work-dir /path/to/deskskim-build --parallel 4 -- \
  -DCMAKE_PREFIX_PATH=/path/to/qt -DOPENSSL_ROOT_DIR=/path/to/openssl
```

| 路径 | 内容 |
| --- | --- |
| `upstream/deskflow/` | 未修改的 Deskflow v1.27.0 源码 |
| `src/fork/` | 对 Deskflow 的补丁、DeskSkim 界面和打包脚本 |
| `src/clipboard/`、`src/audio/`、`src/actions/` | 剪贴板与截图、麦克风与声音、文件与快捷操作 |
| `src/discovery/` | 在局域网里找主控 |
| `src/scroll/` | 平滑滚动与指针速度 |
| `src/phone/` | 和手机互传文件的服务和手机网页 |
| `src/omarchy-clipboard/`、`tools/omarchy/` | Omarchy 客户端及其 GTK 窗口 |
| `tools/` | 构建和测试入口 |

## 参与贡献

欢迎提交问题和 PR，中文或英文都可以。请先阅读 [CONTRIBUTING.md](CONTRIBUTING.md#参与贡献)。

## 许可证

DeskSkim 采用 [GPL-2.0-only](LICENSE) 许可证，附带 [OpenSSL 链接例外](upstream/deskflow/LICENSES/LicenseRef-OpenSSL-Exception.txt)，与 Deskflow 相同。`src/omarchy-clipboard/` 中的 Omarchy 客户端代码采用 MIT 许可证。详细说明和第三方组件见 [NOTICE.md](NOTICE.md)。

## 致谢

DeskSkim 建立在 [Deskflow](https://github.com/deskflow/deskflow) 社区及其前身 Synergy、Barrier 的工作之上。平滑滚动移植自 [LinearMouse](https://github.com/linearmouse/linearmouse)。Omarchy 客户端使用了 [Waynergy](https://github.com/r-c-f/waynergy)。
