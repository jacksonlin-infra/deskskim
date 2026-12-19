// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/LockAction.h"

#include <QtEndian>

namespace deskskim {
namespace {
bool valid(const LockMessage &message)
{
  return message.code >= LockCode::Request && message.code <= LockCode::Expired && !message.request.isNull() &&
         (message.code == LockCode::Request ? message.expires > 0 : message.expires == 0);
}

QString resultName(LockCode code)
{
  switch (code) {
  case LockCode::Requested: return QStringLiteral("requested");
  case LockCode::Locked: return QStringLiteral("locked");
  case LockCode::Failed: return QStringLiteral("failed");
  case LockCode::Expired: return QStringLiteral("expired");
  case LockCode::Request: return {};
  }
  return {};
}
}

QByteArray encodeLockMessage(const LockMessage &message)
{
  if (!valid(message))
    return {};
  QByteArray bytes(1, static_cast<char>(message.code));
  bytes.append(message.request.toRfc4122());
  bytes.resize(lockMessageBytes);
  qToBigEndian(message.expires, bytes.data() + 17);
  return bytes;
}

std::optional<LockMessage> decodeLockMessage(QByteArrayView bytes)
{
  if (bytes.size() != lockMessageBytes)
    return {};
  LockMessage message{static_cast<LockCode>(bytes[0]), QUuid::fromRfc4122(bytes.sliced(1, 16)),
                      qFromBigEndian<qint64>(bytes.data() + 17)};
  return valid(message) ? std::optional{message} : std::nullopt;
}

bool LockRequestReceiver::accept(const LockMessage &message, qint64 now)
{
  if (!valid(message) || message.code != LockCode::Request || message.expires <= now ||
      message.expires - now > 2 * lockRequestLifetimeMs)
    return false;
  m_seen.removeIf([now](QHash<QUuid, qint64>::iterator event) { return event.value() <= now; });
  if (m_seen.size() >= 32 || m_seen.contains(message.request))
    return false;
  m_seen.insert(message.request, message.expires);
  return true;
}

LockBatch::LockBatch(std::vector<LockTarget> targets, qint64 now)
    : m_message{LockCode::Request, QUuid::createUuid(), now + lockRequestLifetimeMs}
{
  for (auto &target : targets) {
    auto result = !target.online ? QStringLiteral("offline")
                 : target.available ? QStringLiteral("pending") : QStringLiteral("unavailable");
    m_peers.push_back({std::move(target), std::move(result)});
  }
}

bool LockBatch::report(const QUuid &session, const LockMessage &reply, qint64 now)
{
  if (!valid(reply) || reply.code == LockCode::Request || session.isNull() ||
      reply.request != m_message.request || now >= m_message.expires)
    return false;

  for (auto &peer : m_peers) {
    if (peer.target.inputSession != session || peer.result == resultName(reply.code))
      continue;
    if (peer.result != "pending" && (peer.result != "requested" || reply.code != LockCode::Locked))
      return false;
    peer.result = resultName(reply.code);
    return true;
  }
  return false;
}

void LockBatch::reportLocal(LockCode result)
{
  if (result != LockCode::Request)
    m_local = resultName(result);
}

QJsonObject LockBatch::results(qint64 now) const
{
  const bool expired = now >= m_message.expires;
  QJsonObject devices;
  for (const auto &peer : m_peers)
    devices[peer.target.name] = expired && peer.result == "pending" ? QStringLiteral("unconfirmed") : peer.result;
  return {{QStringLiteral("request"), m_message.request.toString(QUuid::WithoutBraces)},
          {QStringLiteral("local"), m_local}, {QStringLiteral("devices"), devices}};
}

}
