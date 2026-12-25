# Security policy

## Supported versions

Security fixes go into the [latest release](https://github.com/jacksonlin-infra/deskskim/releases/latest). Older releases are not patched.

## Reporting a vulnerability

Please do not describe a vulnerability in a public issue. Use GitHub's [private report form](https://github.com/jacksonlin-infra/deskskim/security/advisories/new). If the form is not available to you, open an issue that only asks for a private contact, without any details.

Include the DeskSkim version, the operating systems involved, which computer is the controller, and steps to reproduce the problem if you have them.

## What to know before you deploy

- DeskSkim is meant for computers you control on a trusted local network. Do not expose its ports to the internet: TCP and UDP 24881 between computers, and TCP 24882 to 24902 for phones.
- Connections between computers use TLS. Both computers must approve the pairing code on the first connection. Compare the codes on both screens before you approve.
- A paired controller can type and click on the controlled computer. Revoke pairings you no longer use in the app's settings.
- The release packages are not signed with an Apple Developer ID or a Windows code-signing certificate. Check the SHA-256 value shown next to each file on the release page.

## Finding controllers on the network

- **When it answers.** A controller answers on UDP 24881 only while it is sharing, and only to computers on its own networks. The number of answers per second is limited, and an answer is never larger than the question.
- **What it says.** The computer's name, its system, its TCP port, and a hash that identifies its certificate. This is not encrypted, so anyone on the local network can read it. It does not contain user names, files, or other devices.
- **What an answer can do.** It only suggests an address. Any computer on the network can answer under any name, so the pairing code still has to match on both screens before a new controller is accepted.
- **When a paired controller moves.** The controlled computer uses an address it found by itself only if the certificate there is the one it was paired with. The address you entered can still lead to another controller, but only to one you have paired with before.

## Playing the sound of a controlled computer

- **Off by default.** It has to be turned on at the controlled computer. After that, a paired controller can hear whatever that computer plays, including calls.
- **When it captures.** Only while the pointer is on that computer, apart from a short check when you turn the switch on in macOS. It stops a moment after the pointer leaves, within about a second if the connection is lost. Turning the switch off takes effect after you reconnect. The sound is sent over TLS to the paired controller and is not saved.
- **On macOS.** The system asks before DeskSkim may record system audio. The permission stays until you remove it in System Settings, also after you turn the switch off.

## Exchanging files with a phone

A phone connects with its web browser to a separate program, `deskskim-phone`. It does not use the paired connection between computers.

- **When it listens.** Only while the QR code window is open or a phone is connected. The port is closed at all other times. It is TCP 24882, or the next free port up to 24902, on the one local network address shown in the window.
- **Who can connect.** The QR code holds a random six-character code that connects one phone, once. Ten wrong guesses replace it. Anyone who can see the code while it is valid can use it, so do not show it to people you do not trust.
- **What the phone can do.** It can download the files you put on its list, and only as they were when you added them. It can send new files to the receive folder without a further question on the computer. It cannot browse folders, or change, replace or delete files on the computer.
- **When it ends.** When either side disconnects, the computer locks or sleeps, its network goes away, nothing was transferred for 10 minutes, the page on the phone was closed for about 15 seconds, or DeskSkim quits. A phone that only shows something else, or whose browser was stopped without closing the page, stays connected until then. DeskSkim shows that it left the page, and you can disconnect it at any time.
- **Transfers are not encrypted by default.** Someone on the same Wi-Fi may be able to read the files, or copy the phone's access and use it until the connection ends. Use this only on a network you trust.
- **What encryption adds.** With **Settings → Permissions → Encrypt phone transfers** turned on, the phone connects over HTTPS only, and people on the same network can no longer read along. The certificate is made on your computer, so the phone cannot check it and shows a warning. For the same reason, encryption does not stop an attacker on the network who actively pretends to be your computer.
- **Windows Firewall.** The installer allows `deskskim-phone.exe` on private networks only. Uninstalling removes the rule.

安全问题请通过上面的私密报告表单提交，不要写在公开的 issue 里。
