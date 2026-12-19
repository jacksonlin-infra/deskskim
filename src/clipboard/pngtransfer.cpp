#include "pngtransfer.h"

#include <QCryptographicHash>
#include <QIODevice>
#include <QtEndian>
#include <algorithm>

namespace deskskim {

struct PngTransferReceiver::Staging
{
  Staging(const PngOffer &metadata, ClipboardStamp acceptedAt) : offer(metadata), stamp(acceptedAt) {}

  PngOffer offer;
  ClipboardStamp stamp;
  QByteArray payload;
  QCryptographicHash digest{QCryptographicHash::Sha256};
};

PngTransferReceiver::PngTransferReceiver(qint64 byteLimit, qint64 pixelLimit)
    : m_byteLimit(std::min(byteLimit, maxEncodedBytes)),
      m_pixelLimit(std::min(pixelLimit, maxPixels))
{
}

PngTransferReceiver::~PngTransferReceiver() = default;

bool PngTransferReceiver::begin(const PngOffer &offer, ClipboardStamp stamp, QString &error)
{
  if (offer.item.isNull() || offer.revision <= m_latestRevision ||
      offer.sha256.size() != QCryptographicHash::hashLength(QCryptographicHash::Sha256) ||
      offer.length <= 0 || offer.length > m_byteLimit || !allowedSize(offer.size) ||
      qint64(offer.size.width()) * offer.size.height() > m_pixelLimit) {
    error = QStringLiteral("Invalid, older, or oversized image offer.");
    return false;
  }

  m_staging = std::make_unique<Staging>(offer, stamp);
  m_latestRevision = offer.revision;
  return true;
}

bool PngTransferReceiver::append(const QUuid &item, qint64 offset, QByteArrayView data, QString &error)
{
  if (!m_staging || m_staging->offer.item != item) {
    error = QStringLiteral("Image chunk has no current offer.");
    return false;
  }
  auto &section = *m_staging;
  if (data.empty() || data.size() > pngChunkBytes || offset != section.payload.size() ||
      data.size() > section.offer.length - offset) {
    m_staging.reset();
    error = QStringLiteral("Invalid image chunk offset or size.");
    return false;
  }

  section.payload.append(data.data(), data.size());
  section.digest.addData(data);
  return true;
}

std::optional<ReceivedPng> PngTransferReceiver::commit(const QUuid &item, ClipboardStamp current, QString &error)
{
  if (!m_staging || m_staging->offer.item != item) {
    error = QStringLiteral("Image commit has no current offer.");
    return std::nullopt;
  }
  auto section = std::move(m_staging);
  if (current != section->stamp || section->payload.size() != section->offer.length ||
      section->digest.result() != section->offer.sha256) {
    error = QStringLiteral("Image changed, expired, or did not match the offered data.");
    return std::nullopt;
  }

  auto bytes = std::move(section->payload);
  if (!bytes.startsWith("\x89PNG\r\n\x1a\n")) {
    error = QStringLiteral("Image staging data is incomplete or not PNG.");
    return std::nullopt;
  }

  error.clear();
  auto pixels = decodeImage(bytes, error);
  if (pixels.isNull() || pixels.size() != section->offer.size) {
    if (error.isEmpty())
      error = QStringLiteral("PNG dimensions do not match the offer.");
    return std::nullopt;
  }
  return ReceivedPng{std::move(bytes), std::move(pixels)};
}

void PngTransferReceiver::cancel(const QUuid &item)
{
  if (m_staging && m_staging->offer.item == item)
    m_staging.reset();
}

namespace {
enum class Command : quint8
{
  Offer = 1,
  Chunk,
  Commit,
  Cancel
};

constexpr qsizetype itemBytes = 16;
constexpr qsizetype offsetBytes = 4;
constexpr qsizetype offerBytes = itemBytes + 8 + 3 * 4 + 32;

QByteArray readExact(QIODevice &stream, qint64 length)
{
  QByteArray bytes;
  while (bytes.size() < length) {
    const auto part = stream.read(length - bytes.size());
    if (part.isEmpty())
      return {};
    bytes.append(part);
  }
  return bytes;
}

PngOffer readOffer(const QByteArray &frame, const QUuid &item)
{
  const auto *body = frame.constData() + itemBytes;
  const auto revision = qFromBigEndian<quint64>(body);
  const auto length = qFromBigEndian<quint32>(body + 8);
  const auto width = qFromBigEndian<quint32>(body + 12);
  const auto height = qFromBigEndian<quint32>(body + 16);
  if (width > static_cast<quint32>(maxPixels) || height > static_cast<quint32>(maxPixels))
    return {};

  return {item, revision, QSize(static_cast<int>(width), static_cast<int>(height)), length, frame.last(32)};
}
template <typename T>
void appendField(QByteArray &output, T value)
{
  const auto bytes = qToBigEndian(value);
  output.append(reinterpret_cast<const char *>(&bytes), sizeof(bytes));
}

bool writeAll(QIODevice &stream, QByteArrayView bytes)
{
  while (!bytes.empty()) {
    const auto count = stream.write(bytes.data(), bytes.size());
    if (count <= 0)
      return false;
    bytes = bytes.sliced(count);
  }
  return true;
}

bool writeFrame(QIODevice &stream, Command command, const QByteArray &body)
{
  QByteArray header(1, static_cast<char>(command));
  appendField(header, static_cast<quint32>(body.size()));
  return writeAll(stream, header) && writeAll(stream, body);
}

}

std::optional<ReceivedPng> receivePngStream(QIODevice &stream, ClipboardStamp stamp, QString &error)
{
  PngTransferReceiver receiver;
  QUuid current;

  for (;;) {
    const auto header = readExact(stream, 5);
    if (header.size() != 5)
      break;
    const auto command = static_cast<Command>(header[0]);
    const auto length = qFromBigEndian<quint32>(header.constData() + 1);
    if (length < itemBytes || length > itemBytes + offsetBytes + pngChunkBytes)
      break;
    const auto frame = readExact(stream, length);
    if (frame.size() != length)
      break;
    const auto item = QUuid::fromRfc4122(frame.first(itemBytes));
    if (item.isNull())
      break;

    switch (command) {
    case Command::Offer:
      if (frame.size() != offerBytes) {
        error = QStringLiteral("Incorrect PNG offer size.");
        return std::nullopt;
      }
      if (!receiver.begin(readOffer(frame, item), stamp, error))
        return std::nullopt;
      current = item;
      break;
    case Command::Chunk:
      if (frame.size() <= itemBytes + offsetBytes) {
        error = QStringLiteral("Incorrect PNG chunk size.");
        return std::nullopt;
      }
      if (item == current) {
        const QByteArrayView view(frame);
        const auto offset = qFromBigEndian<quint32>(view.data() + itemBytes);
        if (!receiver.append(item, offset, view.sliced(itemBytes + offsetBytes), error))
          return std::nullopt;
      }
      break;
    case Command::Commit:
      if (frame.size() != itemBytes) {
        error = QStringLiteral("Incorrect PNG commit size.");
        return std::nullopt;
      }
      if (item == current) {
        if (!stream.read(1).isEmpty()) {
          error = QStringLiteral("Unexpected data after image commit.");
          return std::nullopt;
        }
        return receiver.commit(item, stamp, error);
      }
      break;
    case Command::Cancel:
      if (frame.size() != itemBytes) {
        error = QStringLiteral("Incorrect PNG cancel size.");
        return std::nullopt;
      }
      receiver.cancel(item);
      if (item == current)
        current = {};
      break;
    default:
      error = QStringLiteral("Unknown image frame.");
      return std::nullopt;
    }
  }
  error = QStringLiteral("Image stream ended before a complete commit.");
  return std::nullopt;
}

bool sendPngStream(QIODevice &stream, const QImage &image, quint64 revision, QString &error)
{
  if (revision == 0) {
    error = QStringLiteral("Image offer requires a nonzero revision.");
    return false;
  }
  const auto png = encodePng(image, error);
  if (png.isEmpty())
    return false;

  const auto item = QUuid::createUuid().toRfc4122();
  auto offer = item;
  appendField(offer, revision);
  appendField(offer, static_cast<quint32>(png.size()));
  appendField(offer, static_cast<quint32>(image.width()));
  appendField(offer, static_cast<quint32>(image.height()));
  offer.append(QCryptographicHash::hash(png, QCryptographicHash::Sha256));
  if (!writeFrame(stream, Command::Offer, offer)) {
    error = QStringLiteral("Could not send image offer.");
    return false;
  }

  for (qsizetype offset = 0; offset < png.size(); offset += pngChunkBytes) {
    auto chunk = item;
    appendField(chunk, static_cast<quint32>(offset));
    const auto length = qMin(pngChunkBytes, png.size() - offset);
    chunk.append(png.constData() + offset, length);
    if (!writeFrame(stream, Command::Chunk, chunk)) {
      error = QStringLiteral("Could not send image chunk.");
      return false;
    }
  }

  if (!writeFrame(stream, Command::Commit, item)) {
    error = QStringLiteral("Could not send image commit.");
    return false;
  }
  return true;
}

}
