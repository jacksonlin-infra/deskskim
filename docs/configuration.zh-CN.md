# 安装与配置

[English](configuration.md) · **简体中文**

## 系统权限

| 系统 | 需要允许的权限 |
| --- | --- |
| macOS | 「辅助功能」用于控制键鼠，「屏幕录制」用于区域截图，都在「系统设置 → 隐私与安全性」。macOS 12 在「系统偏好设置 → 安全性与隐私 → 隐私」。 |
| Ubuntu（Wayland） | 第一次开始共享或连接时，按桌面提示授权键盘和鼠标。 |
| Omarchy | 当前登录用户需要有 `/dev/uinput` 的写权限。 |

更新 DeskSkim 后，如果 macOS 里显示已允许但仍然无法控制，先把开关关掉再打开。仍不行时，从列表中移除 DeskSkim，再重新添加 `DeskSkim.app`。

## 虚拟麦克风

被控电脑把共享的麦克风送入一个虚拟音频设备。在被控电脑的「设置 → 麦克风」完成设置，再到录音或听写软件里选择对应的设备。

| 系统 | 在 DeskSkim 中设置 | 在软件中选择 |
| --- | --- | --- |
| macOS | 点「安装虚拟麦克风」，DeskSkim 会下载并校验 BlackHole 2ch 官方安装包，然后打开它 | BlackHole 2ch |
| Windows | 点「安装虚拟麦克风」，DeskSkim 会下载并校验 VB-CABLE 官方安装包，然后打开它 | CABLE Output |
| Ubuntu | 点「创建虚拟麦克风」，连接期间会创建 PipeWire 设备 | DeskSkim Virtual Microphone |
| Omarchy | 选择 **DeskSkim Microphone**，连接期间自动创建 | DeskSkim Microphone |

驱动安装程序要求重启时，请重启电脑。目前只有 Windows 主控能发送麦克风声音。

## 文件位置与默认值

| 项目 | 值 |
| --- | --- |
| 网络端口 | TCP 24881，使用 TLS 加密 |
| Windows 配置 | `%APPDATA%\DeskSkim\DeskSkim.conf` |
| macOS 配置 | `~/Library/DeskSkim/DeskSkim.conf` |
| Linux 配置 | `~/.config/DeskSkim/DeskSkim.conf` |
| 证书与已配对设备 | 配置文件旁的 `tls` 目录 |
| 剪贴板上限 | 每项 16 MiB，可在「设置 → 高级」调整 |

macOS 和 Linux 可以用 `XDG_CONFIG_HOME` 更改配置位置。Windows 程序目录下如果有 `settings\DeskSkim.conf`，则按便携方式使用它。

请妥善保管 `tls` 目录，其他电脑凭它信任这台电脑的身份。

## Omarchy

Omarchy 只能作被控端。安装前先把系统更新到最新：0.2.1 的安装包需要 OpenSSL 4。

客户端需要 GTK 4、PyGObject、pycairo、Python 3、OpenSSL、bubblewrap、Qt 6、Wayland 和 xkbcommon。区域截图还需要 `slurp` 和 `grim`，虚拟麦克风需要 PipeWire 的 `pw-cat`、`pw-dump` 和 `pw-loopback`。

在图形登录的终端里，进入下载目录运行：

```sh
mkdir -p ~/.local/opt
tar xzf DeskSkim-*-omarchy-x64.tar.gz -C ~/.local/opt
cd ~/.local/opt/DeskSkim
python3 desk_client.py --product install ./bin/deskskim-waynergy
```

请保留这个目录，安装后的服务从这里运行。从应用菜单打开 DeskSkim，填写主控地址并核对配对码。屏幕名要和主控布局里的一致，可在「设置 → 高级」修改。

卸载时先关闭窗口，再在同一目录运行下面的命令。设置和配对会保留。

```sh
python3 desk_client.py --product rollback
```

查看服务日志：

```sh
journalctl --user -u deskskim-product-omarchy.service -n 30
```
