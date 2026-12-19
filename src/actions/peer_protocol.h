#pragma once

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QSysInfo>
#include <QUuid>
#include <QtEndian>

namespace deskskim::peer {
inline constexpr int maxFrame = 64 * 1024;
inline constexpr int chunkSize = 24 * 1024;
inline constexpr int fileWindowChunks = 4;
inline constexpr int maxFileRoutes = 16;
inline constexpr qint64 fileLimit = 1024LL * 1024 * 1024;
inline constexpr quint32 receiveFiles = 4, sendFiles = 8;
inline constexpr int maxSystemName = 32;

// Shown next to the device name. Other computers learn it with the file settings.
inline QString systemName()
{
#if defined(Q_OS_WIN)
  return QStringLiteral("Windows");
#elif defined(Q_OS_MACOS)
  return QStringLiteral("macOS");
#else
  if (QDir(QDir::homePath() + QStringLiteral("/.local/share/omarchy")).exists())
    return QStringLiteral("Omarchy");
  return QSysInfo::prettyProductName().section(u' ', 0, 0).left(maxSystemName);
#endif
}
inline QString uuid()
{
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
inline QString generation(const QUuid &value)
{
  return value.toString(QUuid::WithoutBraces);
}
inline quint32 capabilities()
{
  return (qEnvironmentVariableIntValue("DESKSKIM_FILES") ? receiveFiles : 0) | sendFiles;
}
inline QByteArray credential(QByteArrayView input, bool data)
{
  if (input.size() != 32)
    return {};
  return QMessageAuthenticationCode::hash(
      data ? "DeskSkim file data v1" : "DeskSkim desktop control v1", input, QCryptographicHash::Sha256
  );
}
inline QByteArray line(const QJsonObject &message)
{
  return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}
inline QString localSocket()
{
  return qEnvironmentVariable(
      "DESKSKIM_PEER_SOCKET",
      QStringLiteral("deskskim-desktop-") +
          QString::fromLatin1(QCryptographicHash::hash(
                                  qEnvironmentVariable("USERPROFILE", qEnvironmentVariable("HOME")).toUtf8(),
                                  QCryptographicHash::Sha256
          )
                                  .toHex()
                                  .left(20))
  );
}
} // namespace deskskim::peer
