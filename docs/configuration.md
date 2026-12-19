# Setup and configuration

**English** · [简体中文](configuration.zh-CN.md)

## System permissions

| System | What to allow |
| --- | --- |
| macOS | Accessibility, to control the keyboard and mouse. Screen Recording, for region capture. Both are under **System Settings → Privacy & Security**. On macOS 12 they are under **System Preferences → Security & Privacy → Privacy**. |
| Ubuntu on Wayland | Approve the desktop's keyboard and mouse request the first time you share or connect. |
| Omarchy | The signed-in user needs write access to `/dev/uinput`. |

If macOS shows DeskSkim as allowed but control still does not work after an update, turn the switch off and on again. If that does not help, remove DeskSkim from the list and add `DeskSkim.app` again.

## Virtual microphone

The controlled computer plays the shared microphone into a virtual audio device. Set it up under **Settings → Microphone** on that computer, then choose the device in your recording or dictation app.

| System | Set up in DeskSkim | Choose in your app |
| --- | --- | --- |
| macOS | **Install virtual microphone** downloads and verifies the official BlackHole 2ch installer, then opens it. | BlackHole 2ch |
| Windows | **Install virtual microphone** downloads and verifies the official VB-CABLE installer, then opens it. | CABLE Output |
| Ubuntu | **Create virtual microphone** creates a PipeWire device while you are connected. | DeskSkim Virtual Microphone |
| Omarchy | Choose **DeskSkim Microphone**. DeskSkim creates it while you are connected. | DeskSkim Microphone |

Restart the computer if the driver installer asks you to. Only a Windows controller can send microphone audio.

## Files and defaults

| Item | Value |
| --- | --- |
| Network port | TCP 24881, encrypted with TLS |
| Windows settings | `%APPDATA%\DeskSkim\DeskSkim.conf` |
| macOS settings | `~/Library/DeskSkim/DeskSkim.conf` |
| Linux settings | `~/.config/DeskSkim/DeskSkim.conf` |
| Certificates and paired devices | the `tls` folder next to the settings file |
| Clipboard limit | 16 MiB per item, adjustable under **Settings → Advanced** |

On macOS and Linux, `XDG_CONFIG_HOME` changes the settings location. On Windows, a `settings\DeskSkim.conf` file next to the program makes the installation portable.

Keep the `tls` folder private. It contains the identity that other computers trust.

## Omarchy

Omarchy can only be the controlled computer. Update the system before you install: the 0.2.1 package needs OpenSSL 4.

The client needs GTK 4, PyGObject, pycairo, Python 3, OpenSSL, bubblewrap, Qt 6, Wayland, and xkbcommon. Region capture also needs `slurp` and `grim`. The virtual microphone needs PipeWire's `pw-cat`, `pw-dump`, and `pw-loopback`.

Run these commands in a terminal inside the graphical session, from the folder with the download:

```sh
mkdir -p ~/.local/opt
tar xzf DeskSkim-*-omarchy-x64.tar.gz -C ~/.local/opt
cd ~/.local/opt/DeskSkim
python3 desk_client.py --product install ./bin/deskskim-waynergy
```

Keep the folder, because the installed service runs from it. Open DeskSkim from the application menu, enter the controller's address, and compare the pairing code. The screen name must match the name in the controller's layout. You can change it under **Settings → Advanced**.

To uninstall, close the window and run this command in the same folder. Your settings and pairings are kept.

```sh
python3 desk_client.py --product rollback
```

To see the service log:

```sh
journalctl --user -u deskskim-product-omarchy.service -n 30
```
