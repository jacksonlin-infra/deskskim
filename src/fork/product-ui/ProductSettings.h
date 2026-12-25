// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Settings.h"
#include "scroll/pointer_speed.h"
#include "../../../apps/deskskim-audio/return_state.h"

#include <QProcessEnvironment>
#include <algorithm>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#ifdef QT_GUI_LIB
#include <QKeySequence>
#endif
#include <QSaveFile>
#include <QVariantMap>

#include <limits>
#include <optional>

namespace deskskim::product {
inline const auto kStartOnUnlock = QStringLiteral("deskskimProduct/startOnUnlock");
inline const auto kYieldToUu = QStringLiteral("deskskimProduct/yieldToUu");
inline const auto kStartSharingWithApp = QStringLiteral("deskskimProduct/startSharingWithApp");
inline const auto kFiles = QStringLiteral("deskskimProduct/receiveFiles");
inline const auto kAllowLock = QStringLiteral("deskskimProduct/allowLock");
inline const auto kAllowCapture = QStringLiteral("deskskimProduct/allowCapture");
inline const auto kAllowIme = QStringLiteral("deskskimProduct/allowIme");
inline const auto kAllowVoice = QStringLiteral("deskskimProduct/allowVoice");
inline const auto kLegacyCapsBoot = QStringLiteral("deskskimProduct/legacyCapsBoot");
inline const auto kHostGestures = QStringLiteral("deskskimProduct/hostGestures");
inline const auto kMouseShakeReturn = QStringLiteral("deskskimProduct/mouseShakeReturn");
inline const auto kSmoothScrolling = QStringLiteral("deskskimProduct/smoothScrolling");
inline const auto kPointerSpeeds = QStringLiteral("deskskimProduct/pointerSpeeds");
inline const auto kSoundStick = QStringLiteral("deskskimProduct/soundStick"); // the device heard wherever the mouse is
inline const auto kEncryptPhone = QStringLiteral("deskskimProduct/encryptPhone"); // off unless the user turns it on
inline const auto kPhoneNetwork = QStringLiteral("deskskimProduct/phoneNetwork"); // chosen in the QR window last time
inline const auto kAudioInput = QStringLiteral("deskskimProduct/audioInput");
inline const auto kAudioOutput = QStringLiteral("deskskimProduct/audioOutput");
inline const auto kAudioVolume = QStringLiteral("deskskimProduct/audioVolume");
// The host keeps sharing its microphone across core restarts until the user turns it off.
inline const QString kMicrophoneOn = QStringLiteral("deskskimProduct/microphoneOn");
inline const auto kEncryptionNoticeDismissed = QStringLiteral("deskskimProduct/encryptionNoticeDismissed");
inline const auto kLockExcluded = QStringLiteral("deskskimProduct/lockExcluded");
inline const auto kFileSharingShortcut = QStringLiteral("deskskimProduct/fileSharingShortcut");

#ifdef QT_GUI_LIB
inline QKeySequence defaultFileSharingShortcut()
{
#ifdef Q_OS_MACOS
  // Qt uses Meta for the physical Control key on macOS.
  return QKeySequence(Qt::META | Qt::ALT | Qt::Key_D);
#else
  return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D);
#endif
}

inline QKeySequence fileSharingShortcut()
{
  const auto stored = Settings::value(kFileSharingShortcut);
  return stored.isValid() ? QKeySequence::fromString(stored.toString(), QKeySequence::PortableText) :
                            defaultFileSharingShortcut();
}
#endif

inline QString peerSocketName()
{
  return qEnvironmentVariable("DESKSKIM_PEER_SOCKET", "deskskim-desktop-" + QString::fromLatin1(
      QCryptographicHash::hash(Settings::settingsFile().toUtf8(),QCryptographicHash::Sha256).toHex().left(24)));
}

inline QString peerDataDirectory()
{
  return qEnvironmentVariable("DESKSKIM_PEER_DIR",
                              QFileInfo(Settings::settingsFile()).absoluteDir().filePath("file-sharing"));
}

inline bool mouseShakeReturnEnabled()
{
  const auto value = Settings::value(kMouseShakeReturn);
  return !value.isValid() || value.toBool();
}

// Only a controlled Mac uses it. The core reads it when it starts.
inline bool smoothScrollingEnabled()
{
  const auto value = Settings::value(kSmoothScrolling);
  return !value.isValid() || value.toBool();
}

inline double pointerSpeedValue(const QVariant &value)
{
  bool valid = false;
  const double speed = value.toDouble(&valid);
  return valid && value.typeId() != QMetaType::Bool ? scroll::validPointerSpeed(speed) : scroll::kDefaultPointerSpeed;
}

inline double pointerSpeed(const QString &device)
{
  return pointerSpeedValue(Settings::value(kPointerSpeeds).toMap().value(device));
}

inline QString pointerSpeedAction(const QString &device, double speed)
{
  const auto encoded = device.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  const auto number = QString::number(scroll::validPointerSpeed(speed), 'g', std::numeric_limits<double>::max_digits10);
  return QStringLiteral("pointerSpeed:%1:%2").arg(number, QString::fromLatin1(encoded));
}

inline std::optional<std::pair<QString, double>> parsePointerSpeedAction(const QString &action)
{
  if (action.size() > 1024)
    return std::nullopt;

  const auto parts = action.split(u':');
  if (parts.size() != 3 || parts[0] != QStringLiteral("pointerSpeed"))
    return std::nullopt;

  bool valid = false;
  const double speed = parts[1].toDouble(&valid);
  if (!valid || !std::isfinite(speed) || speed < scroll::kMinPointerSpeed || speed > scroll::kMaxPointerSpeed)
    return std::nullopt;

  const auto encoded = parts[2].toLatin1();
  const auto decoded = QByteArray::fromBase64Encoding(
      encoded, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors
  );
  if (!decoded || decoded.decoded.isEmpty() || decoded.decoded.size() > 512 || decoded.decoded.contains('\0') ||
      !decoded.decoded.isValidUtf8() ||
      decoded.decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != encoded)
    return std::nullopt;

  return std::pair{QString::fromUtf8(decoded.decoded), speed};
}

inline bool hostGesturesEnabled(const QProcessEnvironment &environment = QProcessEnvironment::systemEnvironment())
{
  const auto value = Settings::value(kHostGestures);
  return value.isValid() ? value.toBool() : environment.value(QStringLiteral("DESKSKIM_ENABLE_CAPS_GESTURE"),
                                                            QStringLiteral("1")) == "1";
}

inline bool permission(const QString &key, const char *legacyEnvironment, bool defaultValue = false)
{
  const auto value = Settings::value(key);
  if (value.isValid())
    return value.toBool();
  return qEnvironmentVariableIsSet(legacyEnvironment) ? qEnvironmentVariableIntValue(legacyEnvironment) == 1 : defaultValue;
}

inline bool receiveIme(const QProcessEnvironment &environment = QProcessEnvironment::systemEnvironment())
{
  const auto stored = Settings::value(kAllowIme);
  if (stored.isValid())
    return stored.toBool();
#ifdef Q_OS_MAC
  const auto fallback = QStringLiteral("1");
#else
  const auto fallback = QStringLiteral("0");
#endif
  return environment.value(QStringLiteral("DESKSKIM_ENABLE_IME_TOGGLE"), fallback) == "1";
}

inline bool extensionPermission(Settings::CoreMode mode)
{
  const auto stored = Settings::value(Settings::Security::ExtensionChannel);
  if (stored.isValid())
    return stored.toBool();
#ifdef Q_OS_MAC
  return mode == Settings::CoreMode::Client && Settings::value(Settings::Security::TlsEnabled).toBool() &&
         Settings::value(Settings::Security::CheckPeers).toBool();
#else
  Q_UNUSED(mode);
  return false;
#endif
}

// Everything beyond plain keyboard, mouse and text sharing needs an encrypted connection to a verified peer.
inline bool encrypted(Settings::CoreMode mode)
{
  return Settings::value(Settings::Security::TlsEnabled).toBool() &&
         (mode == Settings::CoreMode::Client || Settings::value(Settings::Security::CheckPeers).toBool());
}

inline bool capturePermission()
{
  const auto stored = Settings::value(kAllowCapture);
  return !stored.isValid() || stored.toBool();
}

inline bool lockPermission()
{
  return permission(kAllowLock, "DESKSKIM_ENABLE_REMOTE_LOCK");
}

inline bool voicePermission()
{
  return permission(kAllowVoice, "DESKSKIM_ENABLE_DOUBAO_RIGHT_CONTROL");
}

// Playing the sound of this computer on the controller. Windows cannot capture it for that yet.
inline bool returnAudio()
{
#ifdef Q_OS_WIN
  return false;
#else
  return permission(kReturnAudio, returnAudioVariable);
#endif
}

// Percent of the received loudness that reaches the virtual microphone.
inline constexpr int kMaxAudioVolume = 200;

inline int audioVolume()
{
  bool valid = false;
  const auto stored = Settings::value(kAudioVolume).toInt(&valid);
  return valid ? std::clamp(stored, 0, kMaxAudioVolume) : 100;
}

// The receiver reads this file while it runs, so a new volume applies without reconnecting.
inline QString audioVolumePath()
{
  return Settings::settingsFile() + QStringLiteral(".audio-volume");
}

inline bool publishAudioVolume()
{
  QSaveFile file(audioVolumePath());
  return file.open(QIODevice::WriteOnly) && file.write(QByteArray::number(audioVolume())) > 0 && file.commit();
}

inline QVariantMap coreSettings()
{
  // GUI and startup preferences take effect without restarting the core.
  QVariantMap settings;
  for (const auto &key : {Settings::Core::Port, Settings::Core::Interface, Settings::Core::ProcessMode,
                          Settings::Core::ComputerEnterCommand, Settings::Core::ComputerExitCommand,
                          Settings::Log::File, Settings::Security::KeySize,
                          Settings::Security::Certificate})
    settings.insert(key, Settings::value(key).toString());
  settings.insert(Settings::Log::Level, Settings::logLevelText().toUpper());

  for (const auto &key : {Settings::Core::PreventSleep, Settings::Core::EnableEnterCommand,
                          Settings::Core::EnableExitCommand, Settings::Log::ToFile, Settings::Daemon::Elevate,
                          Settings::Security::TlsEnabled, Settings::Security::CheckPeers,
                          Settings::Security::ClipboardChannel})
    settings.insert(key, QVariant(Settings::value(key).toBool()).toString());

  const auto mode = Settings::value(Settings::Core::CoreMode).value<Settings::CoreMode>();
  settings.insert(Settings::Security::ExtensionChannel, QVariant(extensionPermission(mode)).toString());
  const auto insert = [&settings](const QString &key, const QVariant &value) { settings.insert(key, value.toString()); };
  insert(kAllowCapture, capturePermission());
  if (mode == Settings::CoreMode::Client) {
    insert(kAllowLock, lockPermission());
    insert(kAllowIme, receiveIme());
    insert(kAllowVoice, voicePermission());
    insert(kAudioOutput, Settings::value(kAudioOutput));
    insert(kReturnAudio, returnAudio());
    for (const auto &key : {Settings::Client::InvertXScroll, Settings::Client::InvertYScroll,
                            Settings::Client::LanguageSync})
      insert(key, Settings::value(key).toBool());
    for (const auto &key : {Settings::Client::XScrollScale, Settings::Client::YScrollScale})
      insert(key, Settings::value(key).toDouble());
#ifdef Q_OS_MACOS
    insert(kSmoothScrolling, smoothScrollingEnabled());
#endif
  } else if (mode == Settings::CoreMode::Server) {
    for (const auto &key : {Settings::Server::EnableClipboard, Settings::Server::EnableHeartbeat,
                            Settings::Server::EnableSwitchDelay, Settings::Server::EnableSwitchDoubleTap,
                            Settings::Server::DefaultLockToComputerState, Settings::Server::DisableLockToComputer,
                            Settings::Server::RelativeMouseMoves, Settings::Server::Win32KeepForeground,
                            Settings::Server::ExternalConfig})
      insert(key, Settings::value(key).toBool());
    for (const auto &key : {Settings::Server::ClipboardSize, Settings::Server::Heartbeat,
                            Settings::Server::SwitchDelay, Settings::Server::SwitchDoubleTap,
                            Settings::Server::Protocol, Settings::Server::ExternalConfigFile})
      insert(key, Settings::value(key));
  }
  return settings;
}

inline void applyProcessEnvironment(QProcessEnvironment &environment, Settings::CoreMode mode)
{
  const auto apply = [&environment](const QString &key, const QString &variable) {
    const auto value = Settings::value(key);
    if (value.isValid())
      environment.insert(variable, value.toString());
  };
  const auto applyFlag = [&environment](const QString &key, const QString &variable) {
    const auto value = Settings::value(key);
    if (value.isValid())
      environment.insert(variable, value.toBool() ? QStringLiteral("1") : QStringLiteral("0"));
  };
  environment.insert("DESKSKIM_PEER_SOCKET",peerSocketName());
  environment.insert("DESKSKIM_PEER_DIR", peerDataDirectory());
  applyFlag(kFiles, "DESKSKIM_FILES");
  if (mode == Settings::CoreMode::Server) {
#ifdef Q_OS_WIN
    environment.insert(QStringLiteral("DESKSKIM_AUDIO_CONTROLLED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("DESKSKIM_MICROPHONE_START"),
                       Settings::value(kMicrophoneOn).toBool() ? QStringLiteral("follow") : QStringLiteral("off"));
    apply(kAudioInput, QStringLiteral("DESKSKIM_AUDIO_INPUT"));
    apply(kLegacyCapsBoot, QStringLiteral("DESKSKIM_LEGACY_CAPS_BOOT"));
#endif
    environment.insert(QStringLiteral("DESKSKIM_ENABLE_CAPS_GESTURE"), hostGesturesEnabled(environment) ? "1" : "0");
    if (!environment.contains(QStringLiteral("DESKSKIM_KEY_GESTURES")))
      environment.insert(QStringLiteral("DESKSKIM_KEY_GESTURES"), QStringLiteral("1"));
  } else {
    applyFlag(kAllowLock, QStringLiteral("DESKSKIM_ENABLE_REMOTE_LOCK"));
    environment.insert(QStringLiteral("DESKSKIM_ENABLE_IME_TOGGLE"), receiveIme(environment) ? "1" : "0");
    applyFlag(kAllowVoice, QStringLiteral("DESKSKIM_ENABLE_DOUBAO_RIGHT_CONTROL"));
    environment.insert("DESKSKIM_AUDIO_ACTIVITY", Settings::settingsFile() + ".audio-active");
    publishAudioVolume();
    environment.insert(QStringLiteral("DESKSKIM_AUDIO_VOLUME"), audioVolumePath());
    apply(kAudioOutput, QStringLiteral("DESKSKIM_AUDIO_OUTPUT"));
    applyFlag(kReturnAudio, QLatin1String(returnAudioVariable));
  }
}
} // namespace deskskim::product
