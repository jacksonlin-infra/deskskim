// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QString>
#include <QUuid>

#include <optional>
#include <vector>

namespace deskskim {

inline constexpr QByteArrayView lockChannelMagic("DSKL");
inline constexpr qsizetype lockMessageBytes = 25;
inline constexpr qint64 lockRequestLifetimeMs = 2500;

inline QByteArray lockAssociation(QByteArrayView input)
{
  return input.size() == 32
      ? QMessageAuthenticationCode::hash("DeskSkim lock action v1", input, QCryptographicHash::Sha256)
      : QByteArray{};
}

enum class LockCode : quint8 { Request = 1, Requested, Locked, Failed, Expired };

struct LockMessage
{
  LockCode code;
  QUuid request;
  qint64 expires = 0;
  bool operator==(const LockMessage &) const = default;
};

QByteArray encodeLockMessage(const LockMessage &message);
std::optional<LockMessage> decodeLockMessage(QByteArrayView bytes);

class LockRequestReceiver
{
public:
  bool accept(const LockMessage &message, qint64 now);
private:
  QHash<QUuid, qint64> m_seen;
};

struct LockTarget
{
  QString name;
  QUuid inputSession;
  bool online = false;
  bool available = false;
};

class LockBatch
{
public:
  explicit LockBatch(std::vector<LockTarget> targets, qint64 now);
  const LockMessage &message() const { return m_message; }
  bool report(const QUuid &session, const LockMessage &reply, qint64 now);
  void reportLocal(LockCode result);
  QJsonObject results(qint64 now) const;

private:
  struct Peer
  {
    LockTarget target;
    QString result;
  };

  LockMessage m_message;
  std::vector<Peer> m_peers;
  QString m_local = QStringLiteral("pending");
};

bool requestDesktopLock();
std::optional<bool> desktopLocked();
// Lights the display once, as if somebody had touched the computer. A locked screen stays locked. False when this desktop
// has no way to do it.
bool requestDisplayOn();

}
