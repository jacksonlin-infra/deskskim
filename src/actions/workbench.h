// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

namespace deskskim {

struct WorkbenchDevice
{
  QString name;
  bool primary = false;
  bool input = false;
  bool clipboard = false;
  bool capture = false;
  bool microphone = false;
  bool receivingAudio = false;
  bool audioSuspended = false;
  bool sharesSound = false;  // its own sound can be played on the controller
  bool playingSound = false; // and is right now
  bool lock = false;
  bool ime = false;
  bool voice = false;
  QString lockState;
  QString address;

  QJsonObject toJson() const;
};

class WorkbenchState
{
public:
  bool update(const QJsonObject &snapshot);
  bool select(const QString &device);
  const QList<WorkbenchDevice> &devices() const { return m_devices; }
  const QString &focus() const { return m_focus; }
  const QString &selection() const { return m_selection; }
  const QString &microphoneMode() const { return m_microphoneMode; }
  const QString &microphoneTarget() const { return m_microphoneTarget; }
  QJsonObject diagnosticSummary() const;

private:
  QList<WorkbenchDevice> m_devices;
  QString m_focus;
  QString m_selection;
  QString m_microphoneMode = QStringLiteral("unavailable");
  QString m_microphoneTarget;
};

}
