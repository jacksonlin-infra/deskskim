#include "clipboardsession.h"

#include <QCryptographicHash>
#include <QStringDecoder>
#include <QtEndian>

namespace deskskim {
namespace {

enum class Command : quint8 { Offer = 1, Request, Chunk, Commit, Cancel, Decline, Focus, Capture };
constexpr qsizetype itemBytes = 16;
constexpr qsizetype offsetBytes = 4;
constexpr qsizetype offerBytes = itemBytes + 2 * 8 + 1 + 3 * 4 + 32;
constexpr qint64 timeoutMs = 10000;
constexpr qint64 maxTextBytes = 1024 * 1024;

template<typename T>
void append(QByteArray &output, T value)
{
  const auto bytes = qToBigEndian(value);
  output.append(reinterpret_cast<const char *>(&bytes), sizeof(bytes));
}

QByteArray frame(Command command, const QByteArray &body)
{
  QByteArray result(1, static_cast<char>(command));
  append(result, static_cast<quint32>(body.size()));
  return result.append(body);
}

bool valid(const ClipboardOffer &offer, qint64 limit)
{
  if (offer.item.isNull() || offer.revision == 0 || offer.focusEpoch == 0 ||
      offer.length <= 0 || offer.length > limit || offer.sha256.size() != 32)
    return false;
  switch (offer.format) {
  case ClipboardFormat::Png:
    return allowedSize(offer.size);
  case ClipboardFormat::Text:
    return offer.size == QSize(0, 0) && offer.length <= maxTextBytes;
  }
  return false;
}

bool validPayload(ClipboardFormat format, const QByteArray &bytes)
{
  if (format == ClipboardFormat::Png)
    return bytes.startsWith("\x89PNG\r\n\x1a\n");
  QStringDecoder decode(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
  const QString text = decode(bytes);
  return !decode.hasError() && !text.contains(QChar::Null);
}

}

struct ClipboardSession::Incoming
{
  Incoming(const ClipboardOffer &metadata, ClipboardStamp acceptedAt)
      : offer(metadata), stamp(acceptedAt) {}

  ClipboardOffer offer;
  ClipboardStamp stamp;
  QDeadlineTimer deadline{timeoutMs};
  QCryptographicHash digest{QCryptographicHash::Sha256};
  QByteArray bytes;
  qsizetype requestedThrough = 0;
};

ClipboardSession::ClipboardSession(qint64 limit, Send send)
    : m_limit(qBound<qint64>(0, limit, maxEncodedBytes)), m_send(std::move(send))
{
}

ClipboardSession::~ClipboardSession() = default;

std::optional<ClipboardItem> ClipboardSession::prepare(ClipboardFormat format, QByteArray data, QSize size,
                                                         quint64 revision, quint64 epoch)
{
  const ClipboardOffer offer{{QUuid::createUuid(), revision, size, data.size(),
                               QCryptographicHash::hash(data, QCryptographicHash::Sha256)}, epoch, format};
  if (!valid(offer, maxEncodedBytes) || !validPayload(format, data))
    return std::nullopt;
  return ClipboardItem{offer, std::move(data)};
}

bool ClipboardSession::offer(const ClipboardItem &item)
{
  const auto &metadata = item.offer;
  if (!valid(metadata, m_limit) || metadata.revision <= m_sentRevision || item.bytes.size() != metadata.length)
    return false;

  cancelOutgoing();
  m_outgoing = item;
  m_sentRevision = metadata.revision;
  m_nextOffset = 0;
  m_sendDeadline = QDeadlineTimer(timeoutMs);

  auto body = metadata.item.toRfc4122();
  append(body, metadata.revision);
  append(body, metadata.focusEpoch);
  body.append(static_cast<char>(metadata.format));
  append(body, static_cast<quint32>(metadata.length));
  append(body, static_cast<quint32>(metadata.size.width()));
  append(body, static_cast<quint32>(metadata.size.height()));
  body.append(metadata.sha256);
  m_send(frame(Command::Offer, body));
  return true;
}

void ClipboardSession::cancelOutgoing()
{
  if (m_outgoing) {
    const auto item = m_outgoing->offer.item;
    m_outgoing.reset();
    m_send(frame(Command::Cancel, item.toRfc4122()));
  }
}

void ClipboardSession::invalidateIncoming()
{
  if (m_incoming) {
    const auto item = m_incoming->offer.item;
    m_incoming.reset();
    m_send(frame(Command::Decline, item.toRfc4122()));
  }
}

void ClipboardSession::expire()
{
  if (m_incoming && m_incoming->deadline.hasExpired())
    invalidateIncoming();
  if (m_outgoing && m_sendDeadline.hasExpired())
    cancelOutgoing();
}

void ClipboardSession::announce(const ClipboardFocus &focus)
{
  const auto flags = quint8((focus.enabled ? 1 : 0) | (focus.active ? 2 : 0));
  auto body = focus.generation.toRfc4122();
  append(body, focus.epoch);
  body.append(static_cast<char>(flags));
  m_send(frame(Command::Focus, body));
}

void ClipboardSession::sendCapture(const ClipboardCapture &capture)
{
  auto body = capture.id.toRfc4122();
  append(body, capture.focusEpoch);
  body.append(static_cast<char>(capture.phase));
  append(body, capture.timeoutMs);
  m_send(frame(Command::Capture, body));
}

qsizetype ClipboardSession::frameBytes(QByteArrayView header)
{
  if (header.size() < headerBytes)
    return 0;
  const auto size = qFromBigEndian<quint32>(header.data() + 1);
  if (size < itemBytes || size > maximumFrameBytes)
    return -1;
  return headerBytes + size;
}

bool ClipboardSession::receive(QByteArrayView packet, ClipboardStamp current, const Accept &accept,
                                const Deliver &deliver, const Focus &focus, const Capture &capture)
{
  if (packet.isEmpty() || frameBytes(packet) != packet.size())
    return false;
  const auto command = static_cast<Command>(packet[0]);
  const auto body = packet.sliced(headerBytes);
  const auto item = QUuid::fromRfc4122(body.first(itemBytes));
  if (item.isNull())
    return false;

  expire();
  switch (command) {
  case Command::Offer:
    return receiveOffer(body, item, current, accept);
  case Command::Request:
    return receiveRequest(body, item);
  case Command::Chunk:
    return receiveChunk(body, item, current);
  case Command::Commit:
    return receiveCommit(body, item, current, deliver);
  case Command::Cancel:
    if (body.size() != itemBytes)
      return false;
    if (m_incoming && m_incoming->offer.item == item)
      m_incoming.reset();
    return true;
  case Command::Decline:
    if (body.size() != itemBytes)
      return false;
    if (m_outgoing && m_outgoing->offer.item == item)
      m_outgoing.reset();
    return true;
  case Command::Focus: {
    if (!focus || body.size() != itemBytes + 9)
      return false;
    const auto flags = static_cast<quint8>(body.back());
    const auto epoch = qFromBigEndian<quint64>(body.data() + itemBytes);
    return flags <= 3 && epoch != 0 && focus({item, epoch, bool(flags & 1), bool(flags & 2)});
  }
  case Command::Capture: {
    if (!capture || body.size() != itemBytes + 13)
      return false;
    const auto epoch = qFromBigEndian<quint64>(body.data() + itemBytes);
    const auto phase = static_cast<ClipboardCapture::Phase>(body[itemBytes + 8]);
    const auto timeout = qFromBigEndian<quint32>(body.data() + itemBytes + 9);
    if (epoch == 0 || phase > ClipboardCapture::Phase::Expired ||
        (phase == ClipboardCapture::Phase::Begin ? timeout == 0 || timeout > 120000 : timeout != 0))
      return false;
    capture({item, epoch, phase, timeout});
    return true;
  }
  }
  return false;
}

bool ClipboardSession::receiveOffer(QByteArrayView body, const QUuid &item, ClipboardStamp current,
                                    const Accept &accept)
{
  if (body.size() != offerBytes)
    return false;
  const auto *fields = body.data() + itemBytes;
  const auto width = qFromBigEndian<quint32>(fields + 21);
  const auto height = qFromBigEndian<quint32>(fields + 25);
  if (width > maxPixels || height > maxPixels)
    return false;
  const ClipboardOffer metadata{
      {item, qFromBigEndian<quint64>(fields), QSize(static_cast<int>(width), static_cast<int>(height)),
       qFromBigEndian<quint32>(fields + 17), body.last(32).toByteArray()},
      qFromBigEndian<quint64>(fields + 8), static_cast<ClipboardFormat>(fields[16])};
  if (!valid(metadata, m_limit) || metadata.revision <= m_receivedRevision || !accept(metadata)) {
    m_send(frame(Command::Decline, item.toRfc4122()));
    return true;
  }

  invalidateIncoming();
  m_receivedRevision = metadata.revision;
  m_incoming = std::make_unique<Incoming>(metadata, current);
  requestChunks();
  return true;
}

void ClipboardSession::requestChunks()
{
  // A second in-flight chunk overlaps the reply latency without changing the
  // ordered requests understood by older senders.
  auto &incoming = *m_incoming;
  const auto windowEnd = qMin<qsizetype>(incoming.offer.length, incoming.bytes.size() + 2 * pngChunkBytes);
  while (incoming.requestedThrough < windowEnd) {
    auto body = incoming.offer.item.toRfc4122();
    append(body, static_cast<quint32>(incoming.requestedThrough));
    incoming.requestedThrough = qMin<qsizetype>(incoming.offer.length, incoming.requestedThrough + pngChunkBytes);
    m_send(frame(Command::Request, body));
  }
}

bool ClipboardSession::receiveRequest(QByteArrayView body, const QUuid &item)
{
  if (body.size() != itemBytes + offsetBytes)
    return false;
  if (!m_outgoing || m_outgoing->offer.item != item)
    return true;
  const auto offset = qFromBigEndian<quint32>(body.data() + itemBytes);
  if (offset != m_nextOffset || offset >= m_outgoing->bytes.size()) {
    cancelOutgoing();
    return true;
  }

  auto chunk = item.toRfc4122();
  append(chunk, offset);
  const auto length = qMin(pngChunkBytes, m_outgoing->bytes.size() - offset);
  chunk.append(m_outgoing->bytes.constData() + offset, length);
  m_nextOffset += length;
  m_send(frame(Command::Chunk, chunk));
  if (m_nextOffset == m_outgoing->bytes.size()) {
    m_outgoing.reset();
    m_send(frame(Command::Commit, item.toRfc4122()));
  }
  return true;
}

bool ClipboardSession::receiveChunk(QByteArrayView body, const QUuid &item, ClipboardStamp current)
{
  if (body.size() <= itemBytes + offsetBytes)
    return false;
  if (!m_incoming || m_incoming->offer.item != item)
    return true;

  auto &pending = *m_incoming;
  const auto offset = qFromBigEndian<quint32>(body.data() + itemBytes);
  const auto data = body.sliced(itemBytes + offsetBytes);
  if (current != pending.stamp || offset != pending.bytes.size() || offset >= pending.requestedThrough ||
      data.size() != qMin<qint64>(pngChunkBytes, pending.offer.length - offset)) {
    invalidateIncoming();
    return true;
  }
  pending.bytes.append(data.data(), data.size());
  pending.digest.addData(data);
  requestChunks();
  return true;
}

bool ClipboardSession::receiveCommit(QByteArrayView body, const QUuid &item, ClipboardStamp current,
                                     const Deliver &deliver)
{
  if (body.size() != itemBytes)
    return false;
  if (!m_incoming || m_incoming->offer.item != item)
    return true;

  auto pending = std::move(m_incoming);
  if (current == pending->stamp && pending->bytes.size() == pending->offer.length &&
      pending->digest.result() == pending->offer.sha256 && validPayload(pending->offer.format, pending->bytes))
    deliver({std::move(pending->offer), std::move(pending->bytes)}, current);
  return true;
}

}
