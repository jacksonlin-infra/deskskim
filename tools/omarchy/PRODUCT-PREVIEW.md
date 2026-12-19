# DeskSkim 0.2.1 for Omarchy

适用于 x86_64 Omarchy 图形会话。需要 GTK 4、PyGObject、pycairo（Omarchy 默认已装 `python-cairo`）、Python 3、OpenSSL、bubblewrap、Qt 6、Wayland、xkbcommon 和当前登录的 `/dev/uinput` 写权限。截图依赖 `slurp` 和 `grim`。虚拟麦克风依赖 PipeWire 的 `pw-cat`、`pw-dump` 和 `pw-loopback`。

## 安装

在实际 Omarchy 图形登录的终端中，将解压后的 DeskSkim 目录放到 ~/.local/opt/DeskSkim 后安装应用入口。保留该目录，用户服务直接运行其中的适配器。

```sh
python3 desk_client.py --product install ./bin/deskskim-waynergy
```

1. 从应用菜单打开 **DeskSkim**，在「连接」页的「主控地址」填写主控「添加设备」里显示的地址，点「连接」。端口固定为 **24881**。屏幕名要和主控布局里登记的一致，可在「设置 → 高级」修改。
2. 核对两台电脑显示的三组字符，一样就点「一样，允许连接」。已配对的设备可以在「设置 → 高级 → 已配对的设备」核对配对码或移除。顶部显示已连接后，从主控移入 Omarchy 屏幕验证键鼠。
3. 在「设置 → 权限」决定主控能对这台电脑做什么，改动立即保存。需要重新连接才生效的改动会在窗口底部显示「现在重连」。文字和图片共用跨机剪贴板通道，区域截图同时需要跨机剪贴板和本机截图工具。组合键在主控设置。
4. 在「设置 → 麦克风」选择 **DeskSkim Microphone**，连接时 DeskSkim 会通过 PipeWire 自动创建它，再在录音或听写软件里选用。也可指定已有的 DeskSkim 专用输出。
5. 「设置 → 通用」可分别启用「登录后自动打开」和「登录后自动连接主控」。前者在登录后打开窗口，后者不打开窗口也会连接。两项首次安装时默认关闭。外观默认跟随系统。

## 回退

先关闭应用窗口，然后在解压目录运行以下命令。

```sh
python3 desk_client.py --product rollback
```

命令停用并停止DeskSkim 用户服务，移除对应菜单和图标。连接配置和身份保留在 `deskskim-product-omarchy` 专用目录，原连接使用原服务、端口和配置。如果安装期间通过维护窗口暂停了日常连接，回退后用原入口重新连接原主控，再确认键鼠可用。

可从用户日志检查DeskSkim 的服务状态。

```sh
journalctl --user -u deskskim-product-omarchy.service -n 30
```
