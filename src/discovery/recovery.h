// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "finder.h"

#include <QSet>

namespace deskskim::discovery {
// Finds the paired controller again after its address changed.
//
// While the wanted controller cannot be reached for ten seconds it looks for that identity, and then at growing
// intervals. It only proposes an address. The owner lets the core connect there, where the certificate decides, and
// reports what came of it with update() or refused().
class Recovery : public QObject
{
  Q_OBJECT

public:
  struct Target
  {
    QString identity;      // of the paired controller; empty while there is nothing to look for
    QStringList addresses; // where the core is trying to reach it now
    quint16 port = 0;
    bool operator==(const Target &) const = default;
  };
  struct Timing
  {
    QList<int> waits{10'000, 30'000, 60'000, 120'000, 300'000}; // the last one repeats
    int trial = 20'000;
  };

  explicit Recovery(QObject *parent = nullptr);
  Recovery(Finder::Setup setup, Timing timing, QObject *parent = nullptr);

  // Call it whenever something changed. An empty identity means: connected, stopped by the user, or not paired.
  void update(const Target &target);
  // The proposed address belongs to somebody else.
  void refused();
  bool isTrying() const
  {
    return !m_trying.isEmpty();
  }

Q_SIGNALS:
  void proposed(const QString &address);
  // Nobody could be reached at the proposed address either.
  void abandoned();

private:
  void consider(const Controller &controller);
  void waitAgain();

  Finder m_finder;
  Timing m_timing;
  Target m_target;
  QString m_trying;
  QSet<QString> m_tried;
  QTimer m_wait;
  QTimer m_trial;
  qsizetype m_searches = 0;
};
} // namespace deskskim::discovery
