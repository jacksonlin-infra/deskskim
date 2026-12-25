# Setup and configuration

**English** · [简体中文](configuration.zh-CN.md)

## System permissions

| System | What to allow |
| --- | --- |
| macOS | Accessibility, to control the keyboard and mouse. Screen Recording, for region capture. Both are under **System Settings → Privacy & Security**. On macOS 12 they are under **System Preferences → Security & Privacy → Privacy**. |
| Ubuntu on Wayland | Approve the desktop's keyboard and mouse request the first time you share or connect. |
| Omarchy | The signed-in user needs write access to `/dev/uinput`. |

If macOS shows DeskSkim as allowed but control still does not work after an update, turn the switch off and on again. If that does not help, remove DeskSkim from the list and add `DeskSkim.app` again.

## Connect to a controller

While this computer is not connected, its **Connect** page lists the controllers on the local network. Click **Connect** next to yours, compare the pairing code on both computers, and allow the connection only if they match. The list only fills in the address, and any computer on the network can claim a name, so always compare the code.

- A controller is listed only while it is sharing and both computers are on the same local network. Controllers that run 0.2.1 or earlier are not listed.
- A search takes about five seconds. Click **Search again** to repeat it.
- If your controller is not in the list, enter the address that it shows under **Add device**.
- On the controller, click **Compare pairing code…** in the notice at the top of the **Devices** page to see the code.
- If there is no notice, the controller already allows this device. Its code is on the controller under **Settings → Advanced → Paired devices**. If only the controller asks, look there on the controlled computer.

If a paired controller gets a new address, you do not have to do anything. After about 10 seconds without a connection, the controlled computer looks for it on the local network and reconnects. It checks the controller's certificate first, so another computer cannot take its place. This works as long as you have not disconnected. On Windows, macOS, and Ubuntu, DeskSkim has to be open, and you have to be signed in. On Omarchy it also works with the window closed.

### The controller is not found

Check that the controller is sharing, and that both computers use the same network and not a guest Wi-Fi. Then check the firewall on the controller. It has to let in TCP 24881 for the connection and UDP 24881 for the list. ufw and Windows Firewall on the controlled computer need no change.

| Controller | What to do |
| --- | --- |
| Windows, installed | The installer lets DeskSkim through on private and domain networks. If Windows treats the current network as public and you trust it, open **Settings → Network & internet** in Windows, open the Wi-Fi or Ethernet connection you use, and change **Network profile type** to **Private network**. |
| Windows, portable | Windows asks about network access the first time you share. Choose **Allow** with an administrator account. If you can pick the type of network, tick private networks only. |
| Ubuntu | If ufw is on, run `sudo ufw allow 24881` in a terminal. This allows both TCP and UDP. |

## Turn on all screens

One shortcut on the controller turns on its own screen and the screens of the connected devices. It is not set at first. On the controller, open **Shortcuts** and choose the keys for **Turn on all screens**.

- Locked computers stay locked.
- It cannot wake a computer that is asleep, and it does not reach a device that is not connected.
- The controller's own screen needs nothing else. To reach other devices, both the controller and the device need extended features. These have no switch of their own. They turn on when you first allow something like screenshots or receiving files under **Settings → Permissions**, and work after you reconnect. Check this on the controller too. Omarchy and a controlled Mac have them from the start.
- Devices that run 0.2.1 or earlier do not turn on their screens. Update them first.

| System | Its screen turns on |
| --- | --- |
| Windows, Omarchy | Yes |
| macOS | DeskSkim asks the system to turn on the display. This has not been tested yet with a display that was off. |
| Ubuntu | No. A controller on Ubuntu can still turn on the screens of other devices. |

Shortcuts take ordinary keys such as letters, digits, function keys, and arrow keys. Symbol keys and the number pad cannot be used.

## Virtual microphone

The controlled computer plays the shared microphone into a virtual audio device. Set it up under **Settings → Sound** on that computer, then choose the device in your recording or dictation app.

| System | Set up in DeskSkim | Choose in your app |
| --- | --- | --- |
| macOS | **Install virtual microphone** downloads and verifies the official BlackHole 2ch installer, then opens it. | BlackHole 2ch |
| Windows | **Install virtual microphone** downloads and verifies the official VB-CABLE installer, then opens it. | CABLE Output |
| Ubuntu | **Create virtual microphone** creates a PipeWire device while you are connected. | DeskSkim Virtual Microphone |
| Omarchy | Choose **DeskSkim Microphone**. DeskSkim creates it while you are connected. | DeskSkim Microphone |

Restart the computer if the driver installer asks you to. Only a Windows controller can send microphone audio.

## Playing the sound of a controlled computer

While the pointer is on a controlled computer, its sound plays on the controller and its own speakers stay silent. When the pointer leaves, its speakers work as before. To hear one computer all the time, use [Sound Stick](#sound-stick-keep-one-computer-playing). This is off by default, and you turn it on for each controlled computer.

1. On the controller, open **Settings → Sound**. If there is an **Allow** button next to **Sound of controlled computers**, click it. If **Reconnect now** appears at the bottom of that window, click it. If sharing has not started yet, click **Start sharing**.
2. On the controlled computer, turn on **Settings → Sound → Play this computer's sound on the controller**.
3. If **Reconnect now** appears at the bottom of the window on the controlled computer, click it. If it is not connected yet, click **Connect**.

Each computer applies its own change, so doing this on only one of them is not enough.

Only Windows controllers can play it for now, and both computers need a version with this feature. The controlled computer needs:

| System | Requirements |
| --- | --- |
| macOS | Version 14.2 or later. When you turn it on, macOS asks whether DeskSkim may record your system audio. Allow it. |
| Ubuntu, Omarchy | PipeWire and WirePlumber, which both systems include by default. No permission is needed. |
| Windows | Not supported yet |

The text below the switch shows the current state. If the sound cannot be played, it gives the reason and what to do. On the controller's **Devices** page, a speaker icon marks the devices that have this turned on. It is green with sound waves on the one that is playing.

### Sound Stick: keep one computer playing

To keep hearing a controlled computer while you work on another one, such as a video on a Mac while you type on the controller, select the device on the controller's **Devices** page and turn on **Sound Stick** below its details. Its sound then plays on the controller wherever the pointer is, and its own speakers stay silent.

- A band with the words **Sound Stick** marks the device's card. The band is gray while the device is not available, and the sound continues by itself when it is back. Until then, sound follows the pointer as usual.
- Sound Stick is on for one device at a time. Turning it on for another device switches to that one.
- While it is on, other controlled computers play through their own speakers, also when the pointer is on them.
- DeskSkim remembers the choice after a restart. It takes effect at once, unless **Control the sign-in screen and administrator windows** is on for the controller. In that case, click **Reconnect now** at the bottom of the window.

What to know:

- In videos the sound can be slightly late, so lips may not match.
- In meetings, others may hear an echo if the controller plays through speakers. Use headphones.
- After an update of DeskSkim, a Mac may need permission again. If it reports no permission, allow DeskSkim in **System Settings → Privacy & Security → Screen & System Audio Recording**, then come back and turn the switch off and on again.
- DeskSkim cannot tell when you withdraw the permission on a Mac. Both computers are silent, but it still says that it is sending the sound. Allow it again, then turn the switch off and on again.
- On Linux, the system's sound settings show an output called DeskSkim during playback. This is normal. Programs that use an output device of their own choice are not heard on the controller.

## Scrolling and pointer speed

**Smooth scrolling** makes the controller's mouse wheel scroll a controlled Mac continuously. It is on by default. The switch is under **Settings → Scroll and keys** on that Mac, and a change applies after you reconnect. When it is off, the Mac scrolls line by line.

If the Mac also has LinearMouse:

- Use smooth scrolling in DeskSkim or in LinearMouse, not both. To use the one in LinearMouse, turn it off in DeskSkim.
- A mouse plugged directly into the Mac is not affected. LinearMouse can still manage it.
- While smooth scrolling is on in DeskSkim, LinearMouse treats the controller's wheel as a trackpad. If you used LinearMouse to reverse that wheel, use **Reverse scrolling direction** in DeskSkim instead.

**Pointer speed** is set on the controller for each device, from 0.5 to 2.0. The default is 1.0. On the **Devices** page, select a computer, click **More**, and choose a speed. It only affects that device and applies right away. If **Control the sign-in screen and administrator windows** is on, the new speed applies after you reconnect. You can click **Reconnect now** at the bottom of the window.

## Exchange files with a phone

A phone can exchange files with the computer in its browser. It needs no app, but it must be on the same local network.

1. On the **Files** page in DeskSkim, click **Show QR code** on the **Phone** card.
2. Scan the code with the phone's camera and open the page in the browser. You can also type the address from the window into the phone's browser. WeChat cannot transfer files, so open the page in a browser instead.
3. To send files to the computer, tap **Choose photos or files** on the phone's page. Keep the screen on and stay on the page while files are moving.
4. To send files to the phone, drop them on the **Phone** card or in the QR code window, or click **Choose files**. Then download them on the phone. On Ubuntu you cannot drop files, so use **Choose files**.
5. Click **Disconnect** when you are done.

Good to know:

- Files from the phone are saved to **Downloads / DeskSkim** by default, without a question for each one. If a name is taken, the new file gets a number. To use another folder, click **Change folder…** below **Receive files** under **Settings → Permissions**. Files from other computers then go there too. The button is hidden while **Do not receive** is chosen, so pick another option first. **Do not receive** and **Ask every time** apply to computers only, not to phones.
- A file can be up to 1 GB. The list for the phone holds up to 100 files, and the phone can see and download only those.
- If a file changed after you added it, the phone cannot download it. Add it again.
- Each QR code connects one phone, once. If no phone connects, it stops working when you close the window or after 10 minutes.
- Once a phone is connected, closing the window does not disconnect it. It disconnects when the computer locks, sleeps or loses its network, when you quit DeskSkim, or after 10 minutes without a transfer. Closing the page on the phone also disconnects it, unless you open it again within about 15 seconds. Reloading the page does not.
- When you switch to another app, lock the phone or leave its Wi-Fi, DeskSkim shows **The phone left the page** within a few seconds, or about 15 seconds if the network is gone. A file that is still moving counts as connected. Go back to the page to continue without a new scan. Files you add in the meantime are waiting there. To use another phone, or if the page is gone, click **Show a new QR code** in the window, which ends the old connection. If you closed the window, click **Disconnect** on the **Phone** card first, then **Show QR code**.

### The phone cannot open the page

Check that the phone uses the same Wi-Fi, not a guest network, and that its VPN is off. Then check the computer's firewall:

| System | What to do |
| --- | --- |
| Windows, installed | The installer allows phones on private networks only. If Windows treats the current network as public, the phone cannot connect, and Windows may show a firewall question. If you trust the network, open **Settings → Network & internet** in Windows, open the Wi-Fi or Ethernet connection you use, and change **Network profile type** to **Private network**. |
| Windows, portable | Windows asks about network access the first time you show a QR code. Choose **Allow** with an administrator account. If you can pick the type of network, tick private networks only. With a standard account the phone stays blocked even after **Allow**, so ask an administrator to use the installer instead. If someone chose **Cancel** before, an administrator has to delete the rules that block `deskskim-phone.exe` under **Windows Defender Firewall with Advanced Security → Inbound Rules**. Then show a new QR code. |
| macOS | If the system firewall is on, macOS may ask once whether to accept incoming network connections. Choose **Allow**. |
| Ubuntu, Omarchy | If ufw is on, it blocks the phone. **Phone cannot open it?** in the QR code window shows the command that allows it, usually `sudo ufw allow 24882/tcp`. |

Phone transfers use TCP port 24882, or the next free port up to 24902. The port is open only while the QR code window is open or a phone is connected.

### Encrypt phone transfers

Transfers are not encrypted by default. People on the same Wi-Fi may be able to see the files, so use this only on a network you trust.

You can turn on **Encrypt phone transfers** under **Settings → Permissions**. It applies the next time you show a QR code. DeskSkim then accepts encrypted connections only, and people on the same network cannot see what you transfer. The certificate is made on this computer and the phone cannot check it. After a scan, the browser may therefore warn that the connection is not secure, and you have to choose to continue. The QR code window lists the steps. Because the phone cannot check the certificate, encryption does not stop someone on the network who actively pretends to be this computer. See [SECURITY.md](../SECURITY.md#exchanging-files-with-a-phone) for details.

## Files and defaults

| Item | Value |
| --- | --- |
| Network ports | TCP 24881 between computers, encrypted with TLS. UDP 24881 on the controller, only while it is sharing, so that other computers can find it, not encrypted. One of TCP 24882 to 24902 for phones, not encrypted by default |
| Windows settings | `%APPDATA%\DeskSkim\DeskSkim.conf` |
| macOS settings | `~/Library/DeskSkim/DeskSkim.conf` |
| Linux settings | `~/.config/DeskSkim/DeskSkim.conf` |
| Certificates and paired devices | the `tls` folder next to the settings file |
| Received files | the `DeskSkim` folder in Downloads, adjustable under **Settings → Permissions** |
| Clipboard limit | 16 MiB per item, adjustable under **Settings → Advanced** |

On macOS and Linux, `XDG_CONFIG_HOME` changes the settings location. On Windows, a `settings\DeskSkim.conf` file next to the program makes the installation portable.

Keep the `tls` folder private. It contains the identity that other computers trust.

## Omarchy

Omarchy can only be the controlled computer. There are two packages, and `openssl version` tells you which one you need: `omarchy-x64.tar.gz` for OpenSSL 4, or `omarchy-x64-openssl3.tar.gz` for a system that still has OpenSSL 3. After a system update that moves from OpenSSL 3 to 4, install the other package.

The client needs GTK 4, PyGObject, pycairo, Python 3, OpenSSL, bubblewrap, Qt 6, Wayland, and xkbcommon. Region capture also needs `slurp` and `grim`. The virtual microphone needs PipeWire's `pw-cat`, `pw-dump`, and `pw-loopback`. Playing the sound of this computer on the controller needs `libpipewire` and WirePlumber.

Run these commands in a terminal inside the graphical session, from the folder with the download:

```sh
mkdir -p ~/.local/opt
tar xzf DeskSkim-*-omarchy-x64*.tar.gz -C ~/.local/opt
cd ~/.local/opt/DeskSkim
python3 desk_client.py --product install ./bin/deskskim-waynergy
```

Keep the folder, because the installed service runs from it. Open DeskSkim from the application menu, choose the controller from the list or enter its address, and compare the pairing code. Omarchy can only connect to controllers that use port 24881. The screen name must match the name in the controller's layout. You can change it under **Settings → Advanced**.

To uninstall, close the window and run this command in the same folder. Your settings and pairings are kept.

```sh
python3 desk_client.py --product rollback
```

To see the service log:

```sh
journalctl --user -u deskskim-product-omarchy.service -n 30
```
