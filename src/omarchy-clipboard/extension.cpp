// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/ExtensionProtocol.h"
#include "areacapture.h"
#include "codecworker.h"
#include "helper.h"
#include "lock_client.h"
#include "peer_process.h"
#include "return_helper.h"
#include "return_state.h"
#include "net/KeyAction.h"
#include "waylandselection.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSocketNotifier>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <cstdio>
#include <memory>
#include <unistd.h>

using namespace deskskim;
namespace ext = deskflow::extension;

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() != 5)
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
  const auto cert = QSslCertificate(pem);
  auto key = QSslKey(pem, QSsl::Rsa);
  if (key.isNull())
    key = QSslKey(pem, QSsl::Ec);
  pem.fill('\0');
  if (cert.isNull() || key.isNull())
    return 2;

  QSslSocket socket;
  socket.setReadBufferSize(2 * ClipboardSession::maximumFrameBytes);
  auto tls = socket.sslConfiguration();
  tls.setProtocol(QSsl::TlsV1_2OrLater);
  tls.setLocalCertificate(cert);
  tls.setPrivateKey(key);
  tls.setAllowedNextProtocols({ext::Alpn});
  socket.setSslConfiguration(tls);

  QByteArray token;
  AudioHelper audio;
  ReturnHelper returnAudio;
  LockClient lock;
  std::unique_ptr<PeerProcess> peer;
  std::unique_ptr<ClipboardSession> channel;
  ClipboardFocus focus;
  ClipboardCapture request;
  bool publishingCapture = false;
  QUuid lastCapture;
  AreaCapture selector;
  const bool clipboardAllowed = qEnvironmentVariable("DESKSKIM_ENABLE_CLIPBOARD") != QStringLiteral("0");
  const bool captureAllowed = qEnvironmentVariable("DESKSKIM_ENABLE_CAPTURE") != QStringLiteral("0");
  const auto capabilities = ClipboardSession::capability | (captureAllowed ? ClipboardSession::captureCapability : 0u);
  bool supportsCapture = false;
  bool online = clipboardAllowed;
  bool inputAlive = true;
  const bool audioRequested = !qEnvironmentVariableIsEmpty("DESKSKIM_AUDIO_OUTPUT");
  const bool returnRequested = qEnvironmentVariableIntValue(returnAudioVariable) == 1;
  const bool lockRequested = qEnvironmentVariableIntValue("DESKSKIM_ENABLE_REMOTE_LOCK") == 1 || enabledKeyActions();
  bool ownSelection = false;
  quint64 revision = 0;
  quint64 nativeRevision = 0;
  quint64 externalRevision = 0;
  std::unique_ptr<WaylandSelection> clipboard;
  const auto clipboardChanged = [&](WaylandSelection::Change change) {
    nativeRevision = change.revision;
    if (!change.own)
      externalRevision = change.revision;
    ownSelection = change.own;
    if (!online && !ownSelection && (!inputAlive || (!peer && !audioRequested && !returnRequested && !lockRequested))) {
      app.quit();
      return;
    }
    if (!channel || !focus.enabled || change.own || !change.format)
      return;
    const auto epoch = focus.epoch;
    clipboard->read(change.revision, [&, change, epoch](QByteArray bytes) {
      if (!channel || !focus.enabled || nativeRevision != change.revision || bytes.isEmpty())
        return;
      QSize size(0, 0);
      if (change.format == ClipboardFormat::Png) {
        auto item = runImageCodec(bytes, CodecOutput::Png);
        if (item.png.isEmpty())
          return;
        bytes = std::move(item.png);
        size = item.size;
      }
      if (auto item = ClipboardSession::prepare(*change.format, std::move(bytes), size, ++revision, epoch)) {
        channel->offer(*item);
      }
    });
  };
  if (clipboardAllowed)
    clipboard = std::make_unique<WaylandSelection>(clipboardChanged);

  auto disconnect = [&] {
    if (!online)
      return;
    online = false;
    focus.enabled = false;
    request = {};
    selector.cancel();
    clipboard->cancelPublication();
    channel.reset();
    socket.abort();
    // The local selection still needs a Wayland owner after the TLS session ends.
    QTimer::singleShot(500, &app, [&] {
      if (!ownSelection && (!inputAlive || (!peer && !audioRequested && !returnRequested && !lockRequested)))
        app.quit();
    });
  };

  QSocketNotifier parent(STDIN_FILENO, QSocketNotifier::Read);
  QObject::connect(&parent, &QSocketNotifier::activated, &app, [&] {
    char data[ext::TokenSize];
    const auto size = ::read(STDIN_FILENO, data, sizeof(data));
    if (size <= 0 || token.size() + size > ext::TokenSize || socket.state() != QAbstractSocket::UnconnectedState) {
      parent.setEnabled(false);
      inputAlive = false;
      peer.reset();
      audio.stop();
      returnAudio.stop();
      lock.stop();
      disconnect();
      if (!ownSelection)
        app.quit();
      return;
    }
    token.append(data, size);
    if (token.size() == ext::TokenSize) {
      peer=std::make_unique<PeerProcess>();
      peer->startClient(args[1],port,args[3],pin,token);
      audio.start(args[1], port, args[3], pin, token);
      if (returnRequested)
        returnAudio.start(args[1], port, args[3], pin, token, qEnvironmentVariable(returnStateVariable));
      if (lockRequested)
        lock.start(args[1], port, args[3], pin, token);
      if (clipboardAllowed) {
        socket.connectToHostEncrypted(args[1], port);
      } else {
        token.fill('\0');
      }
    }
  });
  QObject::connect(&socket, &QSslSocket::sslErrors, &app, [&](const QList<QSslError> &errors) {
    if (socket.peerCertificate().digest(QCryptographicHash::Sha256) != pin)
      return;
    for (const auto &error : errors) {
      if (error.error() != QSslError::SelfSignedCertificate && error.error() != QSslError::UnableToGetLocalIssuerCertificate &&
          error.error() != QSslError::UnableToVerifyFirstCertificate && error.error() != QSslError::HostNameMismatch)
        return;
    }
    socket.ignoreSslErrors(errors);
  });
  QObject::connect(&socket, &QSslSocket::encrypted, &app, [&] {
    if (socket.peerCertificate().digest(QCryptographicHash::Sha256) != pin ||
        socket.sslConfiguration().nextNegotiatedProtocol() != ext::Alpn || token.size() != ext::TokenSize) {
      app.exit(3);
      return;
    }
    auto initial = ext::offer(token, capabilities);
    socket.write(initial);
    initial.fill('\0');
    token.fill('\0');
  });
  QObject::connect(&socket, &QSslSocket::readyRead, &app, [&] {
    if (!channel) {
      if (socket.bytesAvailable() < ext::ReplySize)
        return;
      const auto reply = socket.read(ext::ReplySize);
      if (!ext::acceptedReply(reply, capabilities) ||
          !(ext::capabilities(reply, false) & ClipboardSession::capability)) {
        disconnect();
        return;
      }
      supportsCapture = ext::capabilities(reply, false) & ClipboardSession::captureCapability;
      focus.generation = QUuid::fromRfc4122(reply.mid(7, 16));
      channel = std::make_unique<ClipboardSession>(ext::payloadLimit(reply, false), [&](const QByteArray &packet) {
        if (socket.bytesToWrite() > 2 * ClipboardSession::maximumFrameBytes)
          app.exit(3);
        else
          socket.write(packet);
      });
      std::fprintf(stderr, "DeskSkim Omarchy authenticated clipboard channel authorized\n");
    }
    while (socket.bytesAvailable() >= ClipboardSession::headerBytes) {
      const auto length = ClipboardSession::frameBytes(socket.peek(ClipboardSession::headerBytes));
      if (length <= 0) {
        app.exit(3);
        return;
      }
      if (socket.bytesAvailable() < length)
        return;
      if (!channel->receive(socket.read(length), {externalRevision, focus.epoch},
            [&](const auto &offer) {
              if (!focus.enabled || !focus.active || offer.focusEpoch != focus.epoch)
                return false;
              clipboard->cancelPublication();
              return true;
            },
            [&](auto item, auto) {
              if (item.offer.format == ClipboardFormat::Png) {
                if (runImageCodec(item.bytes, CodecOutput::Dimensions).size != item.offer.size)
                  return;
              }
              // The Wayland publication barrier still checks the full compositor revision.
              clipboard->publish(item.offer.format, std::move(item.bytes), nativeRevision, [](bool written) {
                if (written)
                  std::fprintf(stderr, "DeskSkim Omarchy clipboard committed\n");
              });
            },
            [&](auto next) {
              if (next.generation != focus.generation || next.epoch <= focus.epoch)
                return false;
              if (!next.active) {
                // A selected region can still be encoding or waiting for the
                // compositor when the pointer crosses to the destination.
                if (!publishingCapture && !selector.readingSelectedRegion()) {
                  request = {};
                  selector.cancel();
                  clipboard->cancelPublication();
                }
                channel->invalidateIncoming();
              }
              focus = next;
              return true;
            },
            [&](auto action) {
              using Phase = ClipboardCapture::Phase;
              if (!supportsCapture)
                return;
              if (action.phase == Phase::Cancel && action.id == request.id) {
                if (publishingCapture || selector.readingSelectedRegion())
                  return;
                request = {};
                selector.cancel();
                clipboard->cancelPublication();
                return;
              }
              if (action.phase != Phase::Begin || !focus.enabled || !focus.active || action.focusEpoch != focus.epoch ||
                  !request.id.isNull() || action.id == lastCapture)
                return;
              lastCapture = action.id;
              request = action;
              const auto expected = nativeRevision;
              const auto result = [&, action](Phase phase) {
                if (!channel || action.id != request.id)
                  return;
                request = {};
                publishingCapture = false;
                channel->sendCapture({action.id, action.focusEpoch, phase, 0});
              };
              if (!selector.start(action.timeoutMs, [&, expected, result](auto status, auto png) {
                    if (status == AreaCapture::Result::Captured && !request.id.isNull()) {
                      const auto size = runImageCodec(png, CodecOutput::Dimensions).size;
                      auto item = ClipboardSession::prepare(ClipboardFormat::Png, png, size, ++revision, request.focusEpoch);
                      if (!item) {
                        result(Phase::Unavailable);
                        return;
                      }
                      publishingCapture = true;
                      auto committed = [&, result, id = request.id, item = std::move(*item)](bool written) {
                        // A capture is a local copy even though our Wayland source owns it.
                        const bool shared = written && channel && request.id == id && channel->offer(item);
                        result(shared ? Phase::Captured : Phase::Unavailable);
                      };
                      if (!clipboard->publish(ClipboardFormat::Png, std::move(png), expected, std::move(committed)))
                        result(Phase::Unavailable);
                    } else if (status == AreaCapture::Result::Cancelled) {
                      result(Phase::Cancelled);
                    } else if (status == AreaCapture::Result::Expired) {
                      result(Phase::Expired);
                    } else {
                      result(Phase::Unavailable);
                    }
                  }))
                result(Phase::Unavailable);
            })) {
        app.exit(3);
        return;
      }
    }
  });
  QObject::connect(&socket, &QSslSocket::disconnected, &app, disconnect);
  QObject::connect(&socket, &QSslSocket::errorOccurred, &app, [&](auto error) {
    std::fprintf(stderr, "DeskSkim Omarchy clipboard socket closed (%d)\n", int(error));
    disconnect();
  });
  QTimer expiry;
  QObject::connect(&expiry, &QTimer::timeout, &app, [&] { if (channel) channel->expire(); });
  expiry.start(250);
  QTimer::singleShot(8000, &app, [&] { if (online && !channel) disconnect(); });
  return app.exec();
}
