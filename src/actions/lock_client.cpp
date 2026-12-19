// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "lock_client.h"
#include "net/KeyAction.h"
#include "net/LockAction.h"
#include "net/ExtensionProtocol.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QPointer>
#include <QSignalBlocker>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <atomic>

namespace deskskim {
namespace {
namespace ext = deskflow::extension;

class LockSocket : public QObject
{
public:
  LockSocket(QCoreApplication *parent, const QString &host, quint16 port, const QString &certificate,
             QByteArray pin, QByteArray token, quint32 capabilities, std::shared_ptr<const std::atomic_bool> voiceFocus)
      : QObject(parent), m_host(host), m_port(port), m_pin(std::move(pin)), m_capabilities(capabilities),
        m_voiceFocus(std::move(voiceFocus))
  {
    QFile file(certificate);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 128 * 1024) {
      deleteLater();
      return;
    }
    auto pem = file.readAll();
    const QSslCertificate cert(pem);
    QSslKey key(pem, QSsl::Rsa);
    if (key.isNull())
      key = QSslKey(pem, QSsl::Ec);
    pem.fill('\0');
    if (cert.isNull() || key.isNull()) {
      deleteLater();
      return;
    }
    auto tls = m_socket.sslConfiguration();
    tls.setProtocol(QSsl::TlsV1_2OrLater);
    tls.setLocalCertificate(cert);
    tls.setPrivateKey(key);
    tls.setAllowedNextProtocols({ext::Alpn});
    m_socket.setSslConfiguration(tls);
    m_socket.setReadBufferSize(8 * lockMessageBytes);
    m_offer = ext::offer(token, capabilities, 0);
    token.fill('\0');
    m_offer.replace(0, 4, lockChannelMagic);
    connect(&m_socket, &QSslSocket::sslErrors, this, [this](const QList<QSslError> &errors) {
      if (!authenticatedPeer())
        return;
      for (const auto &error : errors) {
        if (error.error() != QSslError::SelfSignedCertificate && error.error() != QSslError::UnableToGetLocalIssuerCertificate &&
            error.error() != QSslError::UnableToVerifyFirstCertificate && error.error() != QSslError::HostNameMismatch)
          return;
      }
      m_socket.ignoreSslErrors(errors);
    });
    connect(&m_socket, &QSslSocket::encrypted, this, [this] {
      if (!authenticatedPeer() || m_socket.sslConfiguration().nextNegotiatedProtocol() != ext::Alpn) {
        close();
        return;
      }
      m_socket.write(m_offer);
    });
    connect(&m_socket, &QSslSocket::readyRead, this, [this] { read(); });
    connect(&m_socket, &QSslSocket::disconnected, this, [this] { retryHandshake(); });
    connect(&m_socket, &QSslSocket::errorOccurred, this, [this](auto) { retryHandshake(); });
    m_handshake.setSingleShot(true);
    connect(&m_handshake, &QTimer::timeout, this, [this] { retryHandshake(); });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, [this] { connectToHost(); });
    m_voiceLease.setSingleShot(true);
    connect(&m_voiceLease, &QTimer::timeout, this, [this] { stopVoice(); });
    connectToHost();
  }

  ~LockSocket() override
  {
    stopVoice();
    m_offer.fill('\0');
  }

  void stopVoice()
  {
    m_voiceLease.stop();
#ifdef Q_OS_LINUX
    if (m_voiceActive)
      applyDesktopKeyAction(KeyAction::VoiceStop);
    m_voiceTapped = false;
#else
    if ((m_capabilities & keyActionVoice) && !(m_capabilities & keyActionOrderedVoice))
      applyDesktopKeyAction(KeyAction::VoiceStop);
#endif
    m_voiceActive = false;
  }

private:
  bool authenticatedPeer() const { return m_socket.peerCertificate().digest(QCryptographicHash::Sha256) == m_pin; }
  void connectToHost()
  {
    ++m_attempts;
    m_handshake.start(4000);
    m_socket.connectToHostEncrypted(m_host, m_port);
  }

  void retryHandshake()
  {
    if (m_authorized || m_attempts >= 3) {
      close();
      return;
    }
    if (!m_retry.isActive()) {
      m_handshake.stop();
      m_retry.start(250);
      const QSignalBlocker blocked(&m_socket);
      m_socket.abort();
    }
  }

  void close()
  {
    m_retry.stop();
    m_handshake.stop();
    m_authorized = false;
    stopVoice();
    m_socket.blockSignals(true);
    m_socket.abort();
    deleteLater();
  }

  void reply(const LockMessage &request, LockCode code)
  {
    if (m_authorized && m_socket.bytesToWrite() < 8 * lockMessageBytes)
      m_socket.write(encodeLockMessage({code, request.request, 0}));
  }

  void observe(LockMessage request, int retries)
  {
    if (!m_authorized || QDateTime::currentMSecsSinceEpoch() >= request.expires)
      return;
    if (desktopLocked().value_or(false)) {
      reply(request, LockCode::Locked);
      return;
    }
    if (retries > 0)
      QTimer::singleShot(150, this, [this, request, retries] { observe(request, retries - 1); });
  }

  void gesture(const KeyActionMessage &message)
  {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto replayDeadline = keyActionReplayDeadline(message.expires, now);
    if (!replayDeadline)
      return;
    m_gestures.removeIf([now](QHash<QUuid, qint64>::iterator item) { return item.value() <= now; });
    if (m_gestures.contains(message.id) || m_gestures.size() >= 64)
      return;
    m_gestures.insert(message.id, *replayDeadline);

    if (message.action == KeyAction::ImeToggle) {
      if ((m_capabilities & keyActionIme) && !applyDesktopKeyAction(message.action))
        qWarning("DeskSkim IME switch unavailable");
      return;
    }
    if (!(m_capabilities & keyActionVoice) || (m_capabilities & keyActionOrderedVoice))
      return;
    if (message.action != KeyAction::VoiceStop && !m_voiceFocus->load())
      return;
    if (message.action == KeyAction::VoiceRenew) {
      if (m_voiceActive)
        m_voiceLease.start(900);
    } else if (message.action == KeyAction::VoiceStop) {
      stopVoice();
    } else if (message.action == KeyAction::VoiceStart) {
      stopVoice();
      m_voiceActive = applyDesktopKeyAction(message.action);
      if (m_voiceActive)
        m_voiceLease.start(900);
      else
        qWarning("DeskSkim voice binding unavailable");
#ifdef Q_OS_LINUX
    } else if (m_voiceTapped) {
      stopVoice();
#endif
    } else {
      stopVoice();
      const bool tapped = applyDesktopKeyAction(KeyAction::VoiceTap);
#ifdef Q_OS_LINUX
      m_voiceActive = tapped;
      m_voiceTapped = tapped;
      if (tapped)
        m_voiceLease.start(900);
#endif
      if (!tapped)
        qWarning("DeskSkim voice binding unavailable");
    }
  }

  void read()
  {
    if (!m_authorized) {
      if (m_socket.bytesAvailable() < ext::ReplySize)
        return;
      m_authorized = ext::acceptedReply(m_socket.read(ext::ReplySize));
      if (!m_authorized) {
        retryHandshake();
        return;
      }
      m_handshake.stop();
      m_offer.fill('\0');
      m_offer.clear();
    }
    for (int i = 0; i < 8 && m_socket.bytesAvailable() >= lockMessageBytes; ++i) {
      const auto frame = m_socket.read(lockMessageBytes);
      if (auto action = decodeKeyAction(frame)) {
        gesture(*action);
        continue;
      }
      const auto request = decodeLockMessage(frame);
      if (!request || request->code != LockCode::Request) {
        close();
        return;
      }
      const auto now = QDateTime::currentMSecsSinceEpoch();
      if (!m_receiver.accept(*request, now)) {
        if (request->expires <= now)
          reply(*request, LockCode::Expired);
        continue;
      }
      if (m_capabilities && !(m_capabilities & keyActionLock)) {
        reply(*request, LockCode::Failed);
      } else if (desktopLocked().value_or(false)) {
        reply(*request, LockCode::Locked);
      } else if (requestDesktopLock()) {
        reply(*request, LockCode::Requested);
        observe(*request, 8);
      } else {
        reply(*request, LockCode::Failed);
      }
    }
  }

  QSslSocket m_socket;
  const QString m_host;
  const quint16 m_port;
  QByteArray m_pin;
  QByteArray m_offer;
  LockRequestReceiver m_receiver;
  QHash<QUuid, qint64> m_gestures;
  QTimer m_voiceLease;
  QTimer m_handshake;
  QTimer m_retry;
  quint32 m_capabilities = 0;
  const std::shared_ptr<const std::atomic_bool> m_voiceFocus;
  int m_attempts = 0;
  bool m_voiceActive = false;
#ifdef Q_OS_LINUX
  bool m_voiceTapped = false;
#endif
  bool m_authorized = false;
};
}

struct LockClient::State
{
  std::atomic_uint64_t serial{0};
  QPointer<LockSocket> socket;
};

LockClient::LockClient()
    : m_state(std::make_shared<State>()), m_voiceFocus(std::make_shared<std::atomic_bool>(false))
{
}
LockClient::~LockClient() { stop(); }

void LockClient::start(QString host, quint16 port, QString certificate, QByteArray pinned, QByteArray association,
                       bool orderedVoice, bool initiallyFocused)
{
  auto *app = QCoreApplication::instance();
  auto token = lockAssociation(association);
  association.fill('\0');
  if (!app || pinned.size() != 32 || token.size() != 32)
    return;

  const auto state = m_state;
  const auto serial = ++state->serial;
  *m_voiceFocus = false;
  m_voiceFocus = std::make_shared<std::atomic_bool>(initiallyFocused);
  auto capabilities = enabledKeyActions();
  if (orderedVoice && (capabilities & keyActionVoice))
    capabilities |= keyActionOrderedVoice;
  if (capabilities && qEnvironmentVariableIntValue("DESKSKIM_ENABLE_REMOTE_LOCK") == 1)
    capabilities |= keyActionLock;
  QMetaObject::invokeMethod(app, [app, state, serial, port, capabilities, host = std::move(host), certificate = std::move(certificate),
                                 pin = std::move(pinned), token = std::move(token), focus = m_voiceFocus]() mutable {
    if (state->serial == serial) {
      delete state->socket.data();
      state->socket = new LockSocket(
          app, host, port, certificate, std::move(pin), std::move(token), capabilities, std::move(focus)
      );
    }
  }, Qt::QueuedConnection);
}

void LockClient::setVoiceFocus(bool focused)
{
  const auto state = m_state;
  *m_voiceFocus = focused;
  if (focused)
    return;
  const auto serial = state->serial.load();
  if (auto *app = QCoreApplication::instance()) {
    QMetaObject::invokeMethod(app, [state, serial] {
      if (state->serial == serial && state->socket)
        state->socket->stopVoice();
    }, Qt::QueuedConnection);
  }
}

void LockClient::stop()
{
  const auto state = m_state;
  *m_voiceFocus = false;
  const auto serial = ++state->serial;
  if (auto *app = QCoreApplication::instance()) {
    QMetaObject::invokeMethod(app, [state, serial] {
      if (state->serial == serial)
        delete state->socket.data();
    }, Qt::QueuedConnection);
  }
}

}
