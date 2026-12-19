// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "ProductStartup.h"

#include "common/Settings.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QXmlStreamWriter>

namespace deskskim::product {
namespace {

QString launchId()
{
  const auto profile = QCryptographicHash::hash(Settings::settingsFile().toUtf8(), QCryptographicHash::Sha256);
  return QStringLiteral("io.github.jacksonlin-infra.deskskim.%1").arg(QString::fromLatin1(profile.toHex().left(16)));
}

// Tells the app that it was opened at login and not by the user.
const auto kBackgroundOption = QStringLiteral("--background");

#ifdef Q_OS_WIN
const auto kRunKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");

QString launchCommand()
{
  return QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
}

QString backgroundCommand()
{
  return launchCommand() + u' ' + kBackgroundOption;
}
#else
QString launchFile()
{
#ifdef Q_OS_MACOS
  return QDir::home().filePath(QStringLiteral("Library/LaunchAgents/%1.plist").arg(launchId()));
#else
  const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
  return config.filePath(QStringLiteral("autostart/%1.desktop").arg(launchId()));
#endif
}

QByteArray launchEntry()
{
#ifdef Q_OS_MACOS
  const QDir executableDir(QCoreApplication::applicationDirPath());
  const auto bundle = QDir::cleanPath(executableDir.absoluteFilePath("../.."));
  const bool bundled = bundle.endsWith(QLatin1String(".app"));
  QByteArray entry;
  QXmlStreamWriter xml(&entry);
  xml.writeStartDocument();
  xml.writeStartElement("plist");
  xml.writeAttribute("version", "1.0");
  xml.writeStartElement("dict");
  xml.writeTextElement("key", "Label");
  xml.writeTextElement("string", launchId());
  xml.writeTextElement("key", "LimitLoadToSessionType");
  xml.writeTextElement("string", "Aqua");
  xml.writeTextElement("key", "RunAtLoad");
  xml.writeEmptyElement("true");
  xml.writeTextElement("key", "ProgramArguments");
  xml.writeStartElement("array");
  if (bundled) {
    xml.writeTextElement("string", "/usr/bin/open");
    xml.writeTextElement("string", "-a");
    xml.writeTextElement("string", bundle);
    xml.writeTextElement("string", "--args");
  } else {
    xml.writeTextElement("string", QCoreApplication::applicationFilePath());
  }
  xml.writeTextElement("string", kBackgroundOption);
  xml.writeEndDocument();
  return entry;
#else
  auto command = QCoreApplication::applicationFilePath();
  if (command.contains('\n') || command.contains('\r'))
    return {};
  command.replace(QStringLiteral("\\"), QStringLiteral("\\\\\\\\"));
  for (const QChar character : {QChar('"'), QChar('$'), QChar('`')})
    command.replace(character, QStringLiteral("\\\\") + character);
  command.replace(QStringLiteral("%"), QStringLiteral("%%"));
  return QStringLiteral("[Desktop Entry]\nType=Application\nName=DeskSkim\nExec=\"%1\" %2\n").arg(command, kBackgroundOption).toUtf8();
#endif
}
#endif

} // namespace

bool launchesAtLogin()
{
#ifdef Q_OS_WIN
  // Older versions wrote the entry without the option.
  const auto entry = QSettings(kRunKey, QSettings::NativeFormat).value(launchId()).toString();
  return entry == backgroundCommand() || entry == launchCommand();
#else
  return QFileInfo(launchFile()).isFile();
#endif
}

bool setLaunchAtLogin(bool enabled)
{
#ifdef Q_OS_WIN
  QSettings settings(kRunKey, QSettings::NativeFormat);
  if (enabled) {
    const auto command = backgroundCommand();
    if (command.size() > 260)
      return false;
    settings.setValue(launchId(), command);
  } else {
    settings.remove(launchId());
  }
  settings.sync();
  return settings.status() == QSettings::NoError;
#else
  const auto path = launchFile();
  if (!enabled)
    return !QFileInfo::exists(path) || QFile::remove(path);
  const auto entry = launchEntry();
  if (entry.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()))
    return false;
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(entry) == entry.size() && file.commit();
#endif
}
} // namespace deskskim::product
