#pragma once

#include <QDateTime>
#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>

namespace deskskim::peer {
inline QString fileSizeLabel(qint64 bytes)
{
  if (bytes < 1024)
    return QString::number(qMax(qint64(0), bytes)) + " B";

  constexpr const char *units[] = {" KB", " MB", " GB"};
  double size = double(bytes) / 1024;
  int unit = 0;
  while (size >= 1024 && unit < 2) {
    size /= 1024;
    ++unit;
  }
  auto number = QString::number(size, 'f', 1);
  if (number.endsWith(".0"))
    number.chop(2);
  return number + QLatin1String(units[unit]);
}

inline QString storageRoot()
{
  return qEnvironmentVariable("DESKSKIM_PEER_DIR",
                              QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/DeskSkim/sharing");
}

inline QJsonObject readObject(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024)
    return {};
  return QJsonDocument::fromJson(file.readAll()).object();
}

inline bool writeObject(const QString &path, const QJsonObject &object)
{
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    return false;
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly))
    return false;
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
  return file.write(bytes) == bytes.size() && file.commit();
}

inline void recordActivity(const QString &root, const QString &type, const QString &id,
                           const QString &direction, const QString &peer, const QString &status,
                           const QString &name = {})
{
  const auto key = QUuid(id);
  if (key.isNull() || key.toString(QUuid::WithoutBraces) != id)
    return;
  const QDir folder(QDir(root).filePath("activity"));
  const auto now = QDateTime::currentDateTimeUtc();
  const auto path = folder.filePath(type + "-" + id + "-" + direction + "-" + status + ".json");
  if (!writeObject(path, {{"time", now.toMSecsSinceEpoch()}, {"type", type}, {"direction", direction},
                          {"peer", peer}, {"status", status}, {"name", name}}))
    return;
  const auto cutoff = now.addDays(-14);
  const auto entries = folder.entryInfoList({"*.json"}, QDir::Files, QDir::Time);
  for (qsizetype i = 0; i < entries.size(); ++i)
    if (i >= 500 || entries.at(i).lastModified() < cutoff)
      QFile::remove(entries.at(i).absoluteFilePath());
}

inline QString policyPath(const QString &root = storageRoot())
{
  return QDir(root).filePath("settings.json");
}

inline QString receiveDirectory(const QJsonObject &policy)
{
  const auto selected = policy["directory"].toString();
  if (QDir::isAbsolutePath(selected) && !QDir::fromNativeSeparators(selected).startsWith("//"))
    return QDir::cleanPath(selected);
  return QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath("DeskSkim");
}

inline bool validIdentity(const QString &identity)
{
  static const QRegularExpression expression("^[0-9a-f]{64}$");
  return expression.match(identity).hasMatch();
}

inline QString desktopIdentity(const QByteArray &fingerprint)
{
  if (fingerprint.size() != 32)
    return {};
  return QString::fromLatin1(QCryptographicHash::hash("DeskSkim desktop peer identity v1:" + fingerprint,
                                                      QCryptographicHash::Sha256).toHex());
}

inline bool receivesFiles(const QJsonObject &policy)
{
  return policy["receiveFiles"].toBool(qEnvironmentVariableIntValue("DESKSKIM_FILES") == 1);
}

inline bool receivesLinks(const QJsonObject &policy)
{
  return policy["receiveLinks"].toBool();
}

inline void removeLegacySharingLists(QJsonObject &policy)
{
  for (const auto key : {"restrictFileSources", "fileSources", "directSources", "linkSources"})
    policy.remove(key);
}

inline QUrl website(const QString &text)
{
  const auto value = text.trimmed();
  static const QRegularExpression bad(R"([\s\\\x00-\x1f\x7f])");
  if (value.size() > 4096 || bad.match(value).hasMatch())
    return {};
  const QUrl url(value, QUrl::StrictMode);
  if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.authority().contains('@') ||
      (url.scheme() != "http" && url.scheme() != "https"))
    return {};
  return url;
}
} // namespace deskskim::peer
