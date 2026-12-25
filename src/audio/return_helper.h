// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

namespace deskskim {

// Runs deskskim-audio-sender for one input session. Without the switch it is never started, and the controller has
// nothing it could ask for sound.
class ReturnHelper
{
public:
  ReturnHelper();
  ~ReturnHelper();
  // The program writes its state to statePath, see return_state.h. It may be empty.
  void start(QString host, quint16 port, QString certificate, const QByteArray &fingerprint, QByteArray token,
             QString statePath);
  void stop();

private:
  struct State;
  std::shared_ptr<State> m_state;
};

}
