// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>
#include <memory>

namespace deskskim {

class LockClient
{
public:
  LockClient();
  ~LockClient();
  void start(QString host, quint16 port, QString certificate, QByteArray pinned, QByteArray association,
             bool orderedVoice = false, bool initiallyFocused = true);
  void setVoiceFocus(bool focused);
  void stop();

private:
  struct State;
  std::shared_ptr<State> m_state;
  std::shared_ptr<std::atomic_bool> m_voiceFocus;
};

}
