// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QHostAddress>
#include <QSslConfiguration>
#include <optional>

namespace deskskim::phone {
// The self-signed certificate for encrypted phone transfers. It is separate from the certificate that computers use to
// recognize each other. It names one address and is replaced when the address changes or it is about to expire. The
// folder and the private key in it are readable by this user only.
std::optional<QSslConfiguration> serverIdentity(const QString &folder, const QHostAddress &address);
QString identityPath(const QString &folder);
} // namespace deskskim::phone
