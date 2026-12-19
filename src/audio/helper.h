// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

namespace deskskim {

class AudioHelper
{
public:
  AudioHelper();
  ~AudioHelper();
  void start(QString host, quint16 port, QString certificate, const QByteArray &fingerprint, QByteArray token);
  void stop();

private:
  struct State;
  std::shared_ptr<State> m_state;
};

}
