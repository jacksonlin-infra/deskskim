// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "networks.h"
#include "protocol.h"

#include <QThread>

namespace deskskim::discovery {
// The identity that belongs to a certificate file in PEM form, or empty.
QString certificateIdentity(const QString &path);

// Answers controlled computers that look for this controller. It exists exactly as long as sharing runs and has a thread
// of its own, so nothing sent to the port can hold up the keyboard and mouse.
class Responder
{
public:
  struct Profile
  {
    QString name, system, identity;
    quint16 port = 0;     // where the controller accepts connections
    QHostAddress onlyOn;  // the one address it accepts them on, or null for all
  };

  explicit Responder(const Profile &profile, NetworkSource networks = attachedNetworks, quint16 port = discoveryPort());
  ~Responder();
  Responder(const Responder &) = delete;
  Responder &operator=(const Responder &) = delete;

  // Why it cannot answer, or empty. Sharing works without it.
  QString error() const
  {
    return m_error;
  }

private:
  QThread m_thread;
  QString m_error;
};
} // namespace deskskim::discovery
