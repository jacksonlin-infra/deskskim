// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QMessageAuthenticationCode>

namespace deskskim {

enum class AudioStream { Control, Media };

inline QByteArray audioAssociation(AudioStream stream, QByteArrayView inputAssociation)
{
  if (inputAssociation.size() != 32)
    return {};
  const QByteArrayView context = stream == AudioStream::Media ? "DeskSkim audio media v1" : "DeskSkim audio control v1";
  return QMessageAuthenticationCode::hash(context, inputAssociation, QCryptographicHash::Sha256);
}

inline QByteArrayView audioStreamMagic(AudioStream stream)
{
  return stream == AudioStream::Media ? "DSAM" : "DSAC";
}

// The other direction, from a controlled computer to the controller, has a connection and a credential of its own.
inline constexpr char returnChannelMagic[] = "DSAR";

inline QByteArray returnAssociation(QByteArrayView inputAssociation)
{
  if (inputAssociation.size() != 32)
    return {};
  return QMessageAuthenticationCode::hash("DeskSkim audio return v1", inputAssociation, QCryptographicHash::Sha256);
}

}
