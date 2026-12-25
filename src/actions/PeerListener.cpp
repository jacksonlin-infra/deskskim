#include "base/Log.h"
#include "common/Settings.h"
#include "net/ExtensionProtocol.h"
#include "net/LockAction.h"
#include "net/SecureSocket.h"
#include "peer_process.h"
#include "peer_store.h"
#include "server/ClientListener.h"
#include "server/Server.h"
#include <QSslCertificate>

using namespace deskskim::peer;
void ClientListener::startDesktopPeer()
{
  if (m_securityLevel == SecurityLevel::PlainText || !Settings::value(Settings::Security::CheckPeers).toBool() ||
      !Settings::value(Settings::Security::ExtensionChannel).toBool())
    return;
  m_peer = std::make_unique<deskskim::PeerProcess>();
  const auto certificates = QSslCertificate::fromPath(Settings::value(Settings::Security::Certificate).toString());
  const auto identity = certificates.isEmpty() ? QString() :
                        desktopIdentity(certificates.first().digest(QCryptographicHash::Sha256));
  m_peer->start({{"op", "init"}, {"host", true}, {"name", m_server->primaryScreenName()}, {"identity", identity},
                 {"trust", Settings::tlsTrustedClientsDb()}});
  m_peerTimer = m_events->newTimer(0.012, nullptr);
  m_events->addHandler(EventTypes::Timer, m_peerTimer, [this](const auto &) { tickDesktopPeer(); });
}
void ClientListener::stopDesktopPeer()
{
  m_peer.reset();
}
void ClientListener::lightScreens()
{
  // Like locking, it works on this computer whether or not others can be reached.
  LOG_INFO("display asked to light up: %s", deskskim::requestDisplayOn() ? "requested" : "not supported on this desktop");
  if (!m_peer || !m_peer->send({{"op", "lightScreens"}}))
    LOG_WARN("cannot light the displays of other computers without the paired connection");
}

void ClientListener::acceptDesktop(SecureSocket *socket, const QByteArray &request, bool data)
{
  namespace ext = deskflow::extension;
  auto &c = m_extensions.at(socket);
  auto caps = ext::capabilities(request, true);
  if (m_peer && request[4] == ext::ProtocolMajor && request[5] == 0 && !(caps & ~15u) &&
      ext::payloadLimit(request, true) == 0)
    c.generation = m_server->claimDesktop(socket->verifiedPeer().data, request.last(ext::TokenSize), data);
  c.replied = true;
  bool accepted = !c.generation.isNull();
  const auto reply = ext::reply(accepted ? ext::Status::Accepted : ext::Status::Unauthorized, c.generation);
  socket->write(reply.constData(), reply.size());
  if (!accepted)
    return;
  c.desktop = data ? 2 : 1;
  c.keyCapabilities = caps;
  if (data) {
    for (const auto &target : m_server->lockTargets())
      if (target.inputSession == c.generation) {
        m_peer->send(
            {{"op", "peerUp"},
             {"peer", generation(c.generation)},
             {"name", target.name},
             {"caps", int(caps)},
             {"identity", desktopIdentity(socket->verifiedPeer().data)}}
        );
        break;
      }
  }
}
bool ClientListener::readDesktop(SecureSocket *socket)
{
  auto &c = m_extensions.at(socket);
  if (!m_peer || !m_server->hasInputGeneration(c.generation))
    return false;
  char buffer[8192];
  for (int i = 0; i < 8 && socket->getSize(); ++i) {
    auto n = socket->read(buffer, std::min<size_t>(sizeof buffer, socket->getSize()));
    if (!n)
      break;
    c.peerBuffer.append(buffer, n);
    qsizetype end;
    while ((end = c.peerBuffer.indexOf('\n')) >= 0) {
      if (end >= maxFrame)
        return false;
      auto envelope = QJsonDocument::fromJson(c.peerBuffer.first(end)).object();
      c.peerBuffer.remove(0, end + 1);
      auto body = envelope["body"].toObject();
      if (body.isEmpty() || ((body["op"] == "chunk") != (c.desktop == 2)))
        return false;
      if (!m_peer->send(
              {{"op", "wire"}, {"from", generation(c.generation)}, {"to", envelope["to"].toString()}, {"body", body}}
          ))
        return false;
    }
    if (c.peerBuffer.size() >= maxFrame)
      return false;
  }
  return true;
}
void ClientListener::tickDesktopPeer()
{
  // StreamInputReady only fires on an empty-to-nonempty transition. Resume
  // bounded reads when a burst left bytes in the input buffer.
  for (auto it = m_extensions.begin(); it != m_extensions.end();) {
    const auto current = it++;
    auto *socket = current->first;
    if (current->second.desktop && socket->getSize() && !readDesktop(socket))
      closeExtension(socket);
  }
  m_peer->drain([this](QJsonObject msg) {
    if (msg["op"] != "wire")
      return;
    const auto body = msg["body"].toObject();
    auto target = QUuid(msg["to"].toString());
    if (target.isNull() || !m_server->hasInputGeneration(target))
      return;
    for (const auto &[socket, c] : m_extensions)
      if (c.generation == target && c.desktop == (body["op"] == "chunk" ? 2 : 1)) {
        if (socket->outputPending() > 4 * maxFrame) {
          closeExtension(socket);
          return;
        }
        const auto bytes = line({{"from", msg["from"]}, {"body", body}});
        socket->write(bytes.constData(), bytes.size());
        return;
      }
  });
}
