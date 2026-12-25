// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QtGlobal>

/*
  The contract between a DeskSkim window and `deskskim-phone`, the process that lets one phone exchange files with
  this computer through its web browser.

  Running it
    The window starts `deskskim-phone` without arguments, writes commands to its standard input and reads events from its
    standard output. Both directions carry one JSON object per line, UTF-8, at most `maxLine` bytes including the newline.
    PeerProcess in peer_process.h drives another helper in the same way. Unknown commands, events and fields are ignored.
    Set DESKSKIM_PEER_DIR to the window's file sharing directory. The service reads the receive folder from settings.json
    there and adds its transfers to history/ and activity/, the same records as transfers between computers.
    Nothing listens before "start". The process ends by itself: it closes the port, writes "ended" and exits. It also
    ends when its standard input closes, so it never outlives the window. Every QR window needs a new process.

  Commands, window to service
    {"op":"start", "encrypted":false, "network":"en0", "computer":"Office PC"}
        First command, once. All fields are optional. "encrypted" serves HTTPS only, default false. "network" is the id
        of the network to prefer, for example the one chosen last time. "computer" is the name the phone shows, default
        the host name. The QR window counts as open from here on.
    {"op":"network", "id":"en0"}
        Move to another network from the "networks" event. Ignored once a phone is connected. A new "qr" follows.
    {"op":"window", "open":false}
        The QR window was closed or opened again. Closing it without a phone ends the service, reason "closed". With a
        phone connected the service continues.
    {"op":"add", "paths":["/absolute/file.pdf"]}
        Offer files to the phone. Works before a phone connects. Each path is answered with "added" or "rejected".
        Split long lists into several commands so that a line stays within `maxLine`.
    {"op":"remove", "id":"3"}
        Take a file off the phone's list. Its running downloads are cancelled first.
    {"op":"cancel", "id":"<transfer id>"}
        Stop one transfer. Other transfers continue.
    {"op":"disconnect"}
        End now, reason "disconnected".

  Events, service to window
    {"op":"networks", "selected":"en0", "networks":[{"id":"en0", "name":"Wi-Fi", "address":"192.168.1.20"}]}
        Networks a phone can reach, best first, without VPN and virtual adapters. Sent after "start" and on every change.
        Offer a choice when there is more than one.
    {"op":"qr", "url":"http://192.168.1.20:24882/#k7qm2x", "address":"192.168.1.20", "port":24882, "encrypted":false,
     "size":29, "rows":["11111110...", ...]}
        Replace the QR code and the typed address. "rows" holds "size" strings of "size" characters, "1" is dark. Draw it
        dark on white with a margin of 4 modules on every side. Sent again when the network or the code changes: ten
        wrong guesses replace the code. The code connects one phone, once.
    {"op":"phone", "type":"iphone", "name":"iPhone"}
        A phone connected, and the QR code no longer works. "type" is iphone, ipad, android or other. "name" is the
        device name in the transfer records: iPhone, iPad, Android or Phone. Sent once.
    {"op":"presence", "present":false}
        The phone left the page: it shows something else, its screen is locked, or nothing was heard of it any more. It is
        still connected and only has to go back to the page. true when it is back. A phone that just connected is present,
        and so is one whose files are moving. Comes within about 2 seconds when the page could say so, 5 when the browser
        hung up and 16 when the network went away. Files can be added meanwhile.
    {"op":"added", "file":{"id":"3", "name":"Report.pdf", "size":1843200, "path":"/absolute/file.pdf"}}
        The phone can download this file now, any number of times. Only this file, as it is now: once it was edited or
        replaced, downloads fail with "source" until it is added again.
    {"op":"rejected", "path":"/absolute/file.pdf", "reason":"tooLarge"}
        "missing" (no such file, or not readable), "notFile" (a folder, a link or a device), "tooLarge" (over `fileLimit`)
        or "tooMany" (already `maxFiles` files on the list).
    {"op":"removed", "id":"3"}
    {"op":"transfer", "id":"<uuid>", "direction":"in", "file":"", "name":"IMG_4021.jpg", "bytes":1048576,
     "total":3565158, "state":"running", "path":"", "error":""}
        Sent when a transfer starts, about five times a second while it moves, and once when it ends.
        "direction"  "in" from the phone, "out" to the phone
        "file"       the id of the offered file for "out", so its row can change. One file can have several transfers.
        "name"       for "in" this is the cleaned name; the saved file can carry a number such as "IMG_4021 (2).jpg"
        "state"      running, then exactly one of done, cancelled or failed
        "path"       where the file was saved, for "in" when done
        "error"      for failed: "disk" (cannot write, or no space), "source" (the offered file changed or cannot be
                     read), "connection" (the phone went away)
        For "out", done means the computer sent every byte. A browser does not report whether the user kept the file.
    {"op":"ended", "reason":"idle"}
        Last event. The port is closed. Running transfers were reported as cancelled before it.
        "closed"        the QR window was closed and no phone was connected
        "disconnected"  the window asked for it
        "phone"         the phone disconnected, or its page was closed and not opened again within 15 seconds
        "idle"          nothing was transferred for `idleMinutes`
        "locked"        the desktop was locked
        "sleep"         the computer slept
        "network"       the network went away while a phone was connected
        "noNetwork"     there is no usable network
        "port"          no port could be opened
        "encryption"    encryption was requested and could not be set up. It never falls back to an unencrypted service.
        If the process exits without "ended", treat it as a failure.
*/
namespace deskskim::phone {
inline constexpr quint16 defaultPort = 24882;
inline constexpr int portAttempts = 20; // The following ports are tried when the default is taken.
inline constexpr int maxLine = 64 * 1024;
inline constexpr int maxFiles = 100;
inline constexpr qint64 fileLimit = 1024LL * 1024 * 1024; // The same limit as between computers.
inline constexpr int idleMinutes = 10;
inline constexpr int codeLength = 6;
inline constexpr int maxGuesses = 10;
} // namespace deskskim::phone
