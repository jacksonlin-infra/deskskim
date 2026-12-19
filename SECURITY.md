# Security policy

## Supported versions

Security fixes go into the [latest release](https://github.com/jacksonlin-infra/deskskim/releases/latest). Older releases are not patched.

## Reporting a vulnerability

Please do not describe a vulnerability in a public issue. Use GitHub's [private report form](https://github.com/jacksonlin-infra/deskskim/security/advisories/new). If the form is not available to you, open an issue that only asks for a private contact, without any details.

Include the DeskSkim version, the operating systems involved, which computer is the controller, and steps to reproduce the problem if you have them.

## What to know before you deploy

- DeskSkim is meant for computers you control on a trusted local network. Do not expose its port, TCP 24881, to the internet.
- Connections use TLS. Both computers must approve the pairing code on the first connection. Compare the codes on both screens before you approve.
- A paired controller can type and click on the controlled computer. Revoke pairings you no longer use in the app's settings.
- The release packages are not signed with an Apple Developer ID or a Windows code-signing certificate. Check the SHA-256 value shown next to each file on the release page.

安全问题请通过上面的私密报告表单提交，不要写在公开的 issue 里。
