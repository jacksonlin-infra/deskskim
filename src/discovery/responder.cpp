// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "responder.h"

#include "peer_store.h"

#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QUdpSocket>

#ifdef Q_OS_UNIX
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace deskskim::discovery {
namespace {
constexpr int kNetworksValid = 3000;

void send(QUdpSocket &socket, const QByteArray &packet, const QHostAddress &from, const QHostAddress &to, quint16 port)
{
#ifdef Q_OS_UNIX
  // Qt 6.9 puts the sender into a field that Linux and macOS ignore.
  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_port = htons(port);
  target.sin_addr.s_addr = htonl(to.toIPv4Address());
  iovec content{const_cast<char *>(packet.data()), size_t(packet.size())};
  in_pktinfo source{};
  source.ipi_spec_dst.s_addr = htonl(from.toIPv4Address());
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(source))]{};
  msghdr message{};
  message.msg_name = &target;
  message.msg_namelen = sizeof(target);
  message.msg_iov = &content;
  message.msg_iovlen = 1;
  message.msg_control = control;
  message.msg_controllen = sizeof(control);
  auto *header = CMSG_FIRSTHDR(&message);
  header->cmsg_level = IPPROTO_IP;
  header->cmsg_type = IP_PKTINFO;
  header->cmsg_len = CMSG_LEN(sizeof(source));
  std::memcpy(CMSG_DATA(header), &source, sizeof(source));
  sendmsg(int(socket.socketDescriptor()), &message, MSG_DONTWAIT);
#else
  QNetworkDatagram datagram(packet, to, port);
  datagram.setSender(from);
  socket.writeDatagram(datagram);
#endif
}

class Worker : public QObject
{
public:
  Worker(const Responder::Profile &profile, NetworkSource networks) : m_profile(profile), m_source(std::move(networks))
  {
  }

  QString listen(quint16 port)
  {
    // Lives in the thread that the worker was moved to.
    m_socket = new QUdpSocket(this);
    m_clock.start();
    if (!m_socket->bind(QHostAddress::AnyIPv4, port, QUdpSocket::DontShareAddress))
      return m_socket->errorString();
    connect(m_socket, &QUdpSocket::readyRead, this, &Worker::answer);
    return {};
  }

private:
  void answer()
  {
    while (m_socket->hasPendingDatagrams()) {
      const auto query = m_socket->receiveDatagram(kPacketSize + 1);
      const auto token = parseQuery(query.data());
      if (!token || query.senderPort() <= 0)
        continue;
      const auto sender = query.senderAddress();
      // The networks change when a cable is plugged in or an address expires.
      if (m_networksAt < 0 || m_clock.elapsed() - m_networksAt > kNetworksValid) {
        m_networks = m_source();
        m_networksAt = m_clock.elapsed();
      }
      const auto from = answeringAddress(m_networks, sender, query.destinationAddress(), int(query.interfaceIndex()));
      if (from.isNull() || (!m_profile.onlyOn.isNull() && from != m_profile.onlyOn) ||
          !m_limit.allow(sender.toIPv4Address(), m_clock.elapsed()))
        continue;
      send(*m_socket, answerPacket({*token, m_profile.identity, m_profile.system, m_profile.name, m_profile.port}), from,
           sender, quint16(query.senderPort()));
    }
  }

  Responder::Profile m_profile;
  NetworkSource m_source;
  QList<Network> m_networks;
  QUdpSocket *m_socket = nullptr;
  QElapsedTimer m_clock;
  qint64 m_networksAt = -1;
  RateLimit m_limit;
};
} // namespace

QString certificateIdentity(const QString &path)
{
  // The fingerprint is the hash of the DER form, which is what a PEM file contains in Base64.
  constexpr QByteArrayView begin("-----BEGIN CERTIFICATE-----");
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  const auto text = file.readAll();
  const auto start = text.indexOf(begin);
  const auto end = text.indexOf("-----END CERTIFICATE-----", start);
  if (start < 0 || end < 0)
    return {};
  const auto from = start + begin.size();
  const auto der = QByteArray::fromBase64(text.sliced(from, end - from));
  return der.isEmpty() ? QString() : peer::desktopIdentity(QCryptographicHash::hash(der, QCryptographicHash::Sha256));
}

Responder::Responder(const Profile &profile, NetworkSource networks, quint16 port)
{
  if (answerPacket({QByteArray(kTokenSize, '\0'), profile.identity, profile.system, profile.name, profile.port}).isEmpty()) {
    m_error = QStringLiteral("no name or identity to answer with");
    return;
  }
  auto *worker = new Worker(profile, std::move(networks));
  worker->moveToThread(&m_thread);
  QObject::connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
  m_thread.setObjectName(QStringLiteral("discovery"));
  m_thread.start();
  QMetaObject::invokeMethod(worker, [worker, port] { return worker->listen(port); }, Qt::BlockingQueuedConnection,
                            &m_error);
}

Responder::~Responder()
{
  m_thread.quit();
  m_thread.wait();
}
} // namespace deskskim::discovery
