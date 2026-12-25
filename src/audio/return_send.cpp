// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// deskskim-audio-sender: sends the sound of this computer to the controller while the mouse is here.
//   deskskim-audio-sender HOST PORT CERTIFICATE FINGERPRINT   the credential comes on stdin; ends when stdin closes
//   deskskim-audio-sender --check                             whether this computer can do it, prints the state
#include "return_protocol.h"
#include "return_state.h"
#include "return_tap.h"
#include "net/AudioAssociation.h"
#include "net/ExtensionProtocol.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSocketNotifier>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <atomic>
#include <cstdlib>
#include <thread>
#include <unistd.h>

namespace ext = deskflow::extension;
using namespace deskskim;
using namespace std::chrono_literals;

namespace {
constexpr int maximumAttempts = 6;
constexpr auto stopWithin = 700ms;
constexpr qsizetype maximumPending = 40 * (returnPrefixBytes + returnFrameBytes); // 400 ms

void report(ReturnState state)
{
  const auto name = returnStateName(state);
  const auto path = qEnvironmentVariable(returnStateVariable);
  QSaveFile file(path);
  if (!path.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(name.toLatin1()) > 0)
    file.commit();
  // Last, so that whoever reads this finds the same in the file.
  qInfo("DeskSkim event: return-%s", qPrintable(name));
}

ReturnState stateOf(ReturnProblem problem)
{
  switch (problem) {
  case ReturnProblem::Unsupported: return ReturnState::Unsupported;
  case ReturnProblem::NoPermission: return ReturnState::NoPermission;
  default: return ReturnState::Failed;
  }
}

// From the capture thread to the main one, without locks.
class Queue final : public ReturnCaptureSink
{
public:
  void captured(const qint16 *pcm, qint64 captureNs) noexcept override
  {
    const auto end = m_end.load(std::memory_order_relaxed);
    if (end - m_begin.load(std::memory_order_acquire) == size)
      return;
    auto &frame = m_frames[end % size];
    frame.captureNs = captureNs;
    std::copy_n(pcm, returnFrameValues, frame.pcm.data());
    m_end.store(end + 1, std::memory_order_release);
  }

  ReturnFrame *front()
  {
    const auto begin = m_begin.load(std::memory_order_relaxed);
    return begin == m_end.load(std::memory_order_acquire) ? nullptr : &m_frames[begin % size];
  }
  void pop() { m_begin.store(m_begin.load(std::memory_order_relaxed) + 1, std::memory_order_release); }
  void clear()
  {
    while (front())
      pop();
  }

private:
  static constexpr quint64 size = 32;
  std::array<ReturnFrame, size> m_frames;
  std::atomic<quint64> m_begin{0}, m_end{0};
};

class Sender : public QObject
{
public:
  Sender(QString host, quint16 port, QByteArray pin, const QSslConfiguration &tls, ReturnCapture &capture, Queue &queue)
      : m_host(std::move(host)), m_port(port), m_pin(std::move(pin)), m_capture(capture), m_queue(queue)
  {
    m_socket.setSslConfiguration(tls);
    m_socket.setReadBufferSize(64 * (returnPrefixBytes + returnCommandBytes));
    connect(&m_parent, &QSocketNotifier::activated, this, [this] { readParent(); });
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
        close(ReturnExitRefused, ReturnState::Failed);
        return;
      }
      m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
      m_socket.write(m_offer);
      m_offered = true;
    });
    connect(&m_socket, &QSslSocket::readyRead, this, [this] { read(); });
    connect(&m_socket, &QSslSocket::disconnected, this, [this] { lost(); });
    connect(&m_socket, &QSslSocket::errorOccurred, this, [this](auto) { lost(); });
    m_handshake.setSingleShot(true);
    connect(&m_handshake, &QTimer::timeout, this, [this] {
      m_offered = false;
      lost();
    });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, [this] { connectToHost(); });
    m_tick.setTimerType(Qt::PreciseTimer);
    m_tick.setInterval(5ms);
    connect(&m_tick, &QTimer::timeout, this, [this] { tick(); });
    m_stopping.setSingleShot(true);
    connect(&m_stopping, &QTimer::timeout, this, [this] {
      // Whatever the system is still doing for it must not take the sound of this computer away later.
      if (!m_closing && !m_capture.idle()) {
        show(stateOf(m_capture.abandon()));
        std::_Exit(ReturnExitLost);
      }
    });
  }

private:
  bool authenticatedPeer() const { return m_socket.peerCertificate().digest(QCryptographicHash::Sha256) == m_pin; }

  void readParent()
  {
    char data[ext::TokenSize];
    const auto size = ::read(STDIN_FILENO, data, sizeof(data));
    if (size <= 0) {
      close(size == 0 ? ReturnExitNormal : ReturnExitUsage, {});
      return;
    }
    if (!m_offer.isEmpty() || m_token.size() + size > ext::TokenSize) {
      close(ReturnExitUsage, {});
      return;
    }
    m_token.append(data, size);
    if (m_token.size() != ext::TokenSize)
      return;
    m_offer = ext::offer(returnAssociation(m_token), 0, 0);
    m_offer.replace(0, 4, returnChannelMagic);
    m_token.fill('\0');
    show(ReturnState::Connecting);
    connectToHost();
  }

  void connectToHost()
  {
    ++m_attempts;
    m_offered = false;
    m_handshake.start(4000);
    m_socket.connectToHostEncrypted(m_host, m_port);
  }

  void lost()
  {
    if (m_closing || m_retry.isActive())
      return;
    if (m_authorized) {
      close(ReturnExitLost, ReturnState::Disconnected);
    } else if (m_offered && ++m_unanswered == 2) {
      // An older controller refuses what it does not know, but may close the connection before the answer has left.
      close(ReturnExitControllerTooOld, ReturnState::ControllerTooOld);
    } else if (m_attempts >= maximumAttempts) {
      close(m_unauthorized ? ReturnExitRefused : ReturnExitLost, ReturnState::Failed);
    } else {
      m_handshake.stop();
      m_retry.start(500);
      const QSignalBlocker blocked(&m_socket);
      m_socket.abort();
    }
  }

  void read()
  {
    if (!m_authorized) {
      if (m_retry.isActive() || m_socket.bytesAvailable() < ext::ReplySize)
        return;
      const auto reply = m_socket.read(ext::ReplySize);
      m_offered = false;
      const auto status = reply.startsWith("DSKR") ? static_cast<ext::Status>(reply[4]) : ext::Status::Accepted;
      if (status == ext::Status::Invalid) {
        close(ReturnExitControllerTooOld, ReturnState::ControllerTooOld);
      } else if (status == ext::Status::Incompatible) {
        close(ReturnExitControllerCannotPlay, ReturnState::ControllerCannotPlay);
      } else if (status == ext::Status::Unauthorized) {
        // The input session may not be admitted yet.
        m_unauthorized = true;
        lost();
      } else if (!ext::acceptedReply(reply)) {
        close(ReturnExitRefused, ReturnState::Failed);
      } else {
        m_authorized = true;
        m_handshake.stop();
        m_offer.fill('\0');
        show(ReturnState::Standby);
      }
      if (!m_authorized)
        return;
    }
    while (m_socket.bytesAvailable() >= returnPrefixBytes + returnCommandBytes) {
      const auto message = m_socket.read(returnPrefixBytes + returnCommandBytes);
      const auto command = returnBodyLength(message) == returnCommandBytes ?
                               decodeReturnCommand(QByteArrayView(message).sliced(returnPrefixBytes)) : std::nullopt;
      if (!command) {
        close(ReturnExitRefused, ReturnState::Failed);
        return;
      }
      m_lease.command(*command, std::chrono::steady_clock::now());
    }
    tick();
  }

  // Follows the lease: captures while it is active and never otherwise.
  void tick()
  {
    if (m_closing)
      return;
    const bool active = m_lease.active(std::chrono::steady_clock::now()) && m_lease.generation() != m_failed;
    if (!active) {
      if (m_capturing) {
        stopCapture();
        if (m_state == ReturnState::Playing)
          show(ReturnState::Standby);
      }
      return;
    }
    if (m_generation != m_lease.generation()) {
      m_generation = m_lease.generation();
      m_queue.clear();
    }
    if (!m_capturing) {
      m_queue.clear();
      m_capturing = true;
      m_stopping.stop(); // the user is back, and can answer what the system may still be asking
      m_capture.start(m_queue);
      m_tick.start();
    }
    if (const auto problem = m_capture.problem(); problem != ReturnProblem::None) {
      // Until the mouse comes here the next time, that is with another generation.
      m_failed = m_lease.generation();
      stopCapture();
      show(stateOf(problem));
      return;
    }
    while (auto *frame = m_queue.front()) {
      // What the network cannot take now would only be late.
      if (m_socket.bytesToWrite() + m_socket.encryptedBytesToWrite() < maximumPending) {
        frame->generation = m_generation;
        m_socket.write(encodeReturnFrame(*frame));
        show(ReturnState::Playing);
      }
      m_queue.pop();
    }
  }

  void stopCapture()
  {
    m_capture.stop();
    m_capturing = false;
    m_tick.stop();
    m_stopping.start(stopWithin);
  }

  void show(ReturnState state)
  {
    if (m_state == state)
      return;
    m_state = state;
    report(state);
  }

  // Without a state when the parent ends it: the next sender may be running already, and the parent knows.
  void close(int status, std::optional<ReturnState> state)
  {
    if (m_closing)
      return;
    m_closing = true;
    m_parent.setEnabled(false);
    m_tick.stop();
    m_capture.stop();
    if (state)
      show(*state);
    m_socket.blockSignals(true);
    m_socket.abort();
    // The capture may be stuck in a system call. The system undoes what it did when the process ends.
    for (const auto end = std::chrono::steady_clock::now() + stopWithin;
         !m_capture.idle() && std::chrono::steady_clock::now() < end;)
      std::this_thread::sleep_for(10ms);
    if (!m_capture.idle()) {
      m_capture.abandon();
      std::_Exit(status);
    }
    QCoreApplication::exit(status);
  }

  const QString m_host;
  const quint16 m_port;
  const QByteArray m_pin;
  ReturnCapture &m_capture;
  Queue &m_queue;
  QSocketNotifier m_parent{STDIN_FILENO, QSocketNotifier::Read};
  QSslSocket m_socket;
  QTimer m_handshake, m_retry, m_tick, m_stopping;
  QByteArray m_token, m_offer;
  ReturnLease m_lease;
  std::optional<ReturnState> m_state;
  quint64 m_generation = 0, m_failed = 0;
  int m_attempts = 0, m_unanswered = 0;
  bool m_offered = false, m_unauthorized = false, m_authorized = false, m_capturing = false, m_closing = false;
};
}

int main(int argc, char **argv)
{
#ifdef Q_OS_MACOS
  if (argc == 2 && qstrcmp(argv[1], returnToneArgument) == 0)
    return playReturnTone();
#endif
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  const bool check = args.size() == 2 && args[1] == QStringLiteral("--check");
  if (!check && args.size() != 5)
    return ReturnExitUsage;

  Queue queue; // outlives the capture
  const auto capture = makeReturnCapture();
  if (!capture || capture->problem() == ReturnProblem::Unsupported) {
    report(ReturnState::Unsupported);
    return ReturnExitUnsupported;
  }
  if (check) {
    const auto problem = capture->check();
    report(problem == ReturnProblem::None ? ReturnState::Standby : stateOf(problem));
    return problem == ReturnProblem::None ? ReturnExitNormal : 1;
  }

  bool validPort = false;
  const auto port = args[2].toUShort(&validPort);
  const auto pin = QByteArray::fromHex(args[4].toLatin1());
  QFile identity(args[3]);
  if (!validPort || !port || pin.size() != 32 || args[4].size() != 64 || !identity.open(QIODevice::ReadOnly) ||
      identity.size() > 128 * 1024)
    return ReturnExitUsage;
  // The pinned connection requires client ALPN and a local TLS identity.
  if (!QSslSocket::setActiveBackend(QStringLiteral("openssl")) || !QSslSocket::supportsSsl() ||
      !QSslSocket::isFeatureSupported(QSsl::SupportedFeature::ClientSideAlpn)) {
    qWarning("DeskSkim audio requires an OpenSSL backend with client ALPN support");
    return ReturnExitUsage;
  }
  auto pem = identity.readAll();
  const QSslCertificate cert(pem);
  auto key = QSslKey(pem, QSsl::Rsa);
  if (key.isNull())
    key = QSslKey(pem, QSsl::Ec);
  pem.fill('\0');
  if (cert.isNull() || key.isNull())
    return ReturnExitUsage;

  auto tls = QSslConfiguration::defaultConfiguration();
  tls.setProtocol(QSsl::TlsV1_2OrLater);
  tls.setLocalCertificate(cert);
  tls.setPrivateKey(key);
  tls.setAllowedNextProtocols({ext::Alpn});
  Sender sender(args[1], port, pin, tls, *capture, queue);
  return app.exec();
}
