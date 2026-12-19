// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "desktop_state.h"
#include "output.h"
#include "wire.h"
#include "net/ExtensionProtocol.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <QSocketNotifier>
#include <unistd.h>
#endif
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <algorithm>
#include <utility>

namespace ext = deskflow::extension;
using namespace deskskim;
using namespace std::chrono_literals;

namespace {
QByteArray request(AudioStream stream, QByteArrayView token)
{
  auto bytes = ext::offer(audioAssociation(stream, token), 0, 0);
  const auto magic = audioStreamMagic(stream);
  bytes.replace(0, magic.size(), magic);
  return bytes;
}

class Receiver : public QObject
{
public:
  Receiver(QString host, quint16 port, const QByteArray &pin, QSslConfiguration tls,
           std::unique_ptr<AudioOutput> output)
      : m_host(std::move(host)), m_port(port), m_pin(pin), m_output(std::move(output))
  {
#ifndef Q_OS_WIN
    m_parent.setEnabled(true);
    connect(&m_parent, &QSocketNotifier::activated, this, [this] { readParent(); });
#endif
    configure(m_control, tls, AudioStream::Control);
    configure(m_media, tls, AudioStream::Media);
    connect(&m_control, &QSslSocket::readyRead, this, [this] { readControl(); });
    connect(&m_media, &QSslSocket::readyRead, this, [this] { readMedia(); });
    connect(&m_tick, &QTimer::timeout, this, [this] {
#ifdef Q_OS_WIN
      readParent();
#endif
      if (++m_ticks % 10 == 0)
        readVolume();
      renew();
    });
    m_tick.setTimerType(Qt::PreciseTimer);
    m_tick.start(25ms);
    readVolume();
    QTimer::singleShot(8s, this, [this] { if (!m_mediaReady) close(4); });
  }

  ~Receiver() override { clearActivity(); m_output->stop(); }

  // The app writes the receiving volume to a file while this helper runs, so a change applies at once.
  void readVolume()
  {
    QFile file(m_volumePath);
    bool valid = false;
    const auto volume = m_volumePath.isEmpty() || !file.open(QIODevice::ReadOnly) ? 100 : file.read(8).trimmed().toInt(&valid);
    m_volume = valid ? std::clamp(volume, 0, audioMaxVolume) : 100;
  }

  void clearActivity()
  {
    if (m_active && !m_activityPath.isEmpty()) QFile::remove(m_activityPath);
    if (m_active) qInfo("DeskSkim event: audio-stop");
    m_active = false;
  }

private:
  void configure(QSslSocket &socket, const QSslConfiguration &tls, AudioStream stream)
  {
    socket.setSslConfiguration(tls);
    socket.setReadBufferSize(8 * maximumAudioPacket);
    connect(&socket, &QSslSocket::sslErrors, this, [this, &socket](const QList<QSslError> &errors) {
      if (!identity(socket))
        return;
      for (auto error : errors) {
        if (error.error() != QSslError::SelfSignedCertificate &&
            error.error() != QSslError::UnableToGetLocalIssuerCertificate &&
            error.error() != QSslError::UnableToVerifyFirstCertificate && error.error() != QSslError::HostNameMismatch)
          return;
      }
      socket.ignoreSslErrors(errors);
    });
    connect(&socket, &QSslSocket::encrypted, this, [this, &socket, stream] {
      if (!identity(socket) || socket.sslConfiguration().nextNegotiatedProtocol() != ext::Alpn) {
        close(3);
        return;
      }
      auto &offer = stream == AudioStream::Control ? m_controlOffer : m_mediaOffer;
      socket.write(offer);
      offer.fill('\0');
      offer.clear();
    });
    connect(&socket, &QSslSocket::disconnected, this, [this] { close(4); });
    connect(&socket, &QSslSocket::errorOccurred, this, [this](auto) { close(4); });
  }

  bool identity(const QSslSocket &socket) const
  {
    return socket.peerCertificate().digest(QCryptographicHash::Sha256) == m_pin;
  }

  void readParent()
  {
    char data[ext::TokenSize];
#ifdef Q_OS_WIN
    DWORD available{};
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
      const auto error = GetLastError();
      close(error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED ? 0 : 2);
      return;
    }
    if (!available)
      return;
    DWORD size{};
    if (!ReadFile(input, data, qMin(available, DWORD(sizeof(data))), &size, nullptr)) {
      close(GetLastError() == ERROR_BROKEN_PIPE ? 0 : 2);
      return;
    }
#else
    const auto size = ::read(STDIN_FILENO, data, sizeof(data));
#endif
    if (size <= 0) {
      close(size == 0 ? 0 : 2);
      return;
    }
    if (m_offered || m_token.size() + qsizetype(size) > ext::TokenSize) {
      close(2);
      return;
    }
    m_token.append(data, size);
    if (m_token.size() != ext::TokenSize)
      return;
    m_controlOffer = request(AudioStream::Control, m_token);
    m_mediaOffer = request(AudioStream::Media, m_token);
    m_token.fill('\0');
    m_token.clear();
    m_offered = true;
    m_control.connectToHostEncrypted(m_host, m_port);
  }

  void close(int status)
  {
    if (m_closing)
      return;
    m_closing = true;
#ifndef Q_OS_WIN
    m_parent.setEnabled(false);
#endif
    if (m_input)
      m_input->setAuthorized(false);
    m_output->stop();
    m_control.abort();
    m_media.abort();
    QCoreApplication::exit(status);
  }

  void readControl()
  {
    if (!m_input) {
      if (m_control.bytesAvailable() < ext::ReplySize)
        return;
      const auto reply = m_control.read(ext::ReplySize);
      if (!ext::acceptedReply(reply)) {
        close(3);
        return;
      }
      m_generation = QUuid::fromRfc4122(reply.mid(7, 16));
      m_input = std::make_unique<AudioInputLease>(m_generation);
      m_input->setAuthorized(true);
      m_media.connectToHostEncrypted(m_host, m_port);
    }
    for (int i = 0; i < 8 && m_control.bytesAvailable() >= audioControlBytes && !m_closing; ++i) {
      const auto frame = decodeAudioControl(m_control.read(audioControlBytes));
      if (!frame || frame->grant.route.recipient != m_generation ||
          (frame->type != AudioMessage::Prepare && frame->type != AudioMessage::Stop)) {
        close(3);
        return;
      }
      const auto route = frame->grant.route;
      if (frame->type == AudioMessage::Prepare) {
        if (!m_mediaReady) {
          // Independent TLS streams may deliver prepare before the media acknowledgement.
          m_waiting = route;
        } else {
          prepare(route);
        }
      } else {
        if (m_waiting == route)
          m_waiting.reset();
        if (m_route == route) {
          m_route.reset();
          clearActivity();
          m_rendered.reset();
          m_input->stop(route);
          m_output->stop([this, route](bool quiet) {
            if (!m_closing && quiet) {
              send(AudioMessage::Stopped, {route, 0});
              qInfo("DeskSkim audio stopped route %llu", static_cast<unsigned long long>(route.generation));
            }
          });
        }
      }
    }
    if (m_control.bytesAvailable() >= audioControlBytes)
      close(3);
  }

  void prepare(const AudioRouteKey &route)
  {
    if (m_route)
      return;
    if (!m_desktop.available(std::chrono::steady_clock::now())) {
      suspend(route);
      return;
    }
    m_route = route;
    m_output->start([this, route](bool ready) {
      if (m_closing || m_route != route)
        return;
      if (!ready) {
        m_route.reset();
        return;
      }
      const auto now = std::chrono::steady_clock::now();
      if (const auto grant = m_input->prepare(route, now)) {
        m_rendered = *grant;
        m_output->extend(*m_input->expiry(*grant));
        m_nextRenew = now + 125ms;
        send(AudioMessage::Ready, *grant);
        qInfo("DeskSkim audio ready route %llu", static_cast<unsigned long long>(route.generation));
      } else {
        m_route.reset();
        m_output->stop();
      }
    });
  }

  void suspend(const AudioRouteKey &route)
  {
    m_route.reset();
    clearActivity();
    m_rendered.reset();
    m_input->stop(route);
    m_output->stop([this, route](bool quiet) {
      if (!m_closing && quiet) {
        send(AudioMessage::Suspended, {route, 0});
        qInfo("DeskSkim audio suspended because the desktop is locked or unavailable");
      }
    });
  }

  void readMedia()
  {
    if (!m_mediaReady) {
      if (m_media.bytesAvailable() < ext::ReplySize)
        return;
      const auto reply = m_media.read(ext::ReplySize);
      if (!ext::acceptedReply(reply) || QUuid::fromRfc4122(reply.mid(7, 16)) != m_generation) {
        close(3);
        return;
      }
      m_mediaReady = true;
      if (auto pending = std::exchange(m_waiting, {}))
        prepare(*pending);
    }
    for (int i = 0; i < 16 && m_media.bytesAvailable() >= audioMediaPrefix; ++i) {
      const auto length = audioPacketLength(m_media.peek(audioMediaPrefix));
      if (!length) {
        close(3);
        return;
      }
      if (m_media.bytesAvailable() < length + audioMediaPrefix)
        return;
      m_media.skip(audioMediaPrefix);
      auto frame = decodeAudioFrame(m_media.read(length));
      if (!frame || frame->grant.route.recipient != m_generation) {
        close(3);
        return;
      }
      const auto now = std::chrono::steady_clock::now();
      if (m_route != frame->grant.route || !m_input->acceptFrame(frame->grant, frame->sequence, now))
        continue;
      if (m_rendered != frame->grant) {
        m_rendered = frame->grant;
        m_output->extend(*m_input->expiry(frame->grant));
      }
      applyAudioVolume(frame->samples, m_volume);
      m_output->write(*frame, now);
      // The app shows the loudest moment of each interval, as it reaches the virtual microphone.
      m_level = std::max(m_level, audioLevel(frame->samples));
      if (!m_active || now >= m_nextActivity) {
        if (!m_active) qInfo("DeskSkim event: audio-start");
        m_active = true;
        if (!m_activityPath.isEmpty()) {
          QFile heartbeat(m_activityPath);
          if (heartbeat.open(QIODevice::WriteOnly | QIODevice::Truncate)) heartbeat.write(QByteArray::number(m_level));
        }
        m_level = 0;
        m_nextActivity = now + 100ms;
      }
    }
    // Socket buffering and per-callback processing are both bounded.
    if (m_media.bytesAvailable() >= maximumAudioPacket)
      QTimer::singleShot(0, this, [this] { if (!m_closing) readMedia(); });
  }

  void send(AudioMessage type, const AudioGrant &grant)
  {
    if (m_control.bytesToWrite() >= 8 * audioControlBytes) {
      close(4);
      return;
    }
    m_control.write(encodeAudioControl({type, grant}));
  }

  void renew()
  {
    if (!m_route || m_closing)
      return;
    const auto now = std::chrono::steady_clock::now();
    if (!m_desktop.available(now)) {
      const auto route = *m_route;
      suspend(route);
      return;
    }
    if (!m_rendered)
      return;
    if (!m_input->mayRender(*m_rendered, now)) {
      m_input->stop(m_rendered->route);
      clearActivity();
      m_rendered.reset();
      m_route.reset();
      m_output->stop();
    } else if (now >= m_nextRenew) {
      if (const auto pending = m_input->renew(now))
        send(AudioMessage::Ready, *pending);
      m_nextRenew = now + 125ms;
    }
  }

  bool m_active = false;
  const QString m_activityPath = qEnvironmentVariable("DESKSKIM_AUDIO_ACTIVITY");
  AudioTime m_nextActivity;
  int m_level = 0;
  const QString m_volumePath = qEnvironmentVariable("DESKSKIM_AUDIO_VOLUME");
  int m_volume = 100;
  unsigned m_ticks = 0;
  QString m_host;
  quint16 m_port;
  QByteArray m_pin;
  std::unique_ptr<AudioOutput> m_output;
  AudioDesktopState m_desktop;
#ifndef Q_OS_WIN
  QSocketNotifier m_parent{STDIN_FILENO, QSocketNotifier::Read};
#endif
  QSslSocket m_control;
  QSslSocket m_media;
  QTimer m_tick;
  QUuid m_generation;
  QByteArray m_token;
  QByteArray m_controlOffer;
  QByteArray m_mediaOffer;
  bool m_offered = false;
  bool m_mediaReady = false;
  bool m_closing = false;
  std::unique_ptr<AudioInputLease> m_input;
  std::optional<AudioRouteKey> m_route;
  std::optional<AudioRouteKey> m_waiting;
  std::optional<AudioGrant> m_rendered;
  AudioTime m_nextRenew;
};
}

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  const bool checkTls = args.size() == 2 && args[1] == QStringLiteral("--check-tls");
  if (checkTls || args.size() == 6) {
    // The pinned DeskSkim audio connection requires client ALPN and a local TLS identity.
    if (!QSslSocket::setActiveBackend(QStringLiteral("openssl")) || !QSslSocket::supportsSsl() ||
        !QSslSocket::isFeatureSupported(QSsl::SupportedFeature::ClientSideAlpn)) {
      qWarning("DeskSkim audio requires an OpenSSL backend with client ALPN support");
      return 3;
    }
    if (checkTls) {
      qInfo().noquote() << "DeskSkim audio TLS:" << QSslSocket::sslLibraryVersionString();
      return 0;
    }
  }
  if (args.size() != 6)
    return 2;
  bool validPort = false;
  const auto port = args[2].toUShort(&validPort);
  const auto pin = QByteArray::fromHex(args[4].toLatin1());
  if (!validPort || port == 0 || pin.size() != 32 || args[4].size() != 64)
    return 2;

  QFile identity(args[3]);
  if (!identity.open(QIODevice::ReadOnly) || identity.size() > 128 * 1024)
    return 2;
  auto pem = identity.readAll();
  const QSslCertificate cert(pem);
  auto key = QSslKey(pem, QSsl::Rsa);
  if (key.isNull())
    key = QSslKey(pem, QSsl::Ec);
  pem.fill('\0');
  auto output = makeAudioOutput(args[5]);
  if (cert.isNull() || key.isNull() || !output)
    return 2;

  auto tls = QSslConfiguration::defaultConfiguration();
  tls.setProtocol(QSsl::TlsV1_2OrLater);
  tls.setLocalCertificate(cert);
  tls.setPrivateKey(key);
  tls.setAllowedNextProtocols({ext::Alpn});
  Receiver receiver(args[1], port, pin, tls, std::move(output));
  return app.exec();
}
