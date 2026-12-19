// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "SessionPolicy.h"

#include <functional>
#include <memory>

class QWidget;

namespace deskskim {

class SessionMonitor
{
public:
  using Handler = std::function<void(SessionDecision)>;

  SessionMonitor(QWidget *window, Handler handler);
  ~SessionMonitor();
  void configure(bool isHost, bool startOnUnlock, bool yieldToUu);
  bool automaticStartAllowed() const;
  SessionNotice notice() const;

private:
  struct State;
  std::unique_ptr<State> m_state;
};

}
