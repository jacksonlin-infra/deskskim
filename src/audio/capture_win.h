// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "pcm.h"

#include <QList>
#include <QString>
#include <atomic>
#include <mutex>
#include <thread>

namespace deskskim {

class WinCapture
{
public:
  struct Packet
  {
    QByteArray samples;
    AudioTime capturedAt;
  };

  struct Source
  {
    QString id;
    QString name;
  };

  explicit WinCapture(QString source = {});
  static QList<Source> sources();
  static bool interactiveDesktop();
  bool selectSource(QString source);
  void enable(bool enabled);
  std::deque<Packet> take();

private:
  void run(std::stop_token cancel);
  bool capture(std::stop_token cancel);
  void enqueue(QByteArray samples, AudioTime capturedAt, quint64 generation);

  std::mutex m_mutex;
  std::deque<Packet> m_packets;
  QString m_source;
  std::atomic_bool m_enabled = false;
  std::atomic<quint64> m_generation = 0;
  std::jthread m_worker;
};

}
