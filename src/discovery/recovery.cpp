// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "recovery.h"

namespace deskskim::discovery {
Recovery::Recovery(QObject *parent) : Recovery(Finder::Setup{}, Timing{}, parent)
{
}

Recovery::Recovery(Finder::Setup setup, Timing timing, QObject *parent)
    : QObject(parent),
      m_finder(std::move(setup)),
      m_timing(std::move(timing))
{
  m_wait.setSingleShot(true);
  m_trial.setSingleShot(true);
  connect(&m_wait, &QTimer::timeout, this, [this] {
    ++m_searches;
    m_finder.start(m_target.addresses.value(0), m_target.identity);
  });
  connect(&m_trial, &QTimer::timeout, this, [this] {
    refused();
    Q_EMIT abandoned();
  });
  connect(&m_finder, &Finder::found, this, &Recovery::consider);
  connect(&m_finder, &Finder::changed, this, &Recovery::consider);
  connect(&m_finder, &Finder::finished, this, [this] {
    // Every address was tried once. The controller may have been restarting, so the next search may try them again.
    m_tried.clear();
    waitAgain();
  });
}

void Recovery::update(const Target &target)
{
  if (target.identity.isEmpty() || target.identity != m_target.identity || target.port != m_target.port ||
      (!isTrying() && target.addresses != m_target.addresses)) {
    m_finder.stop();
    m_wait.stop();
    m_trial.stop();
    m_trying.clear();
    m_tried.clear();
    m_searches = 0;
    m_target = target;
    if (!target.identity.isEmpty())
      waitAgain();
  }
}

void Recovery::refused()
{
  if (!isTrying())
    return;
  m_trial.stop();
  m_tried.insert(m_trying);
  m_trying.clear();
  waitAgain();
}

void Recovery::consider(const Controller &controller)
{
  // The core connects to one port everywhere, so another one is not this pairing.
  if (isTrying() || controller.identity != m_target.identity || controller.port != m_target.port)
    return;
  for (const auto &address : controller.addresses) {
    if (m_target.addresses.contains(address) || m_tried.contains(address))
      continue;
    m_finder.stop();
    m_trying = address;
    m_trial.start(m_timing.trial);
    Q_EMIT proposed(address);
    return;
  }
}

void Recovery::waitAgain()
{
  m_wait.start(m_timing.waits.at(qMin(m_searches, m_timing.waits.size() - 1)));
}
} // namespace deskskim::discovery
