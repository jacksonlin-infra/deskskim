#pragma once

#include "image.h"

#include <QByteArrayView>
#include <QUuid>
#include <memory>
#include <optional>

class QIODevice;

namespace deskskim {

inline constexpr qsizetype pngChunkBytes = 64 * 1024;

struct PngOffer
{
  QUuid item;
  quint64 revision = 0;
  QSize size;
  qint64 length = 0;
  QByteArray sha256;
};

struct ClipboardStamp
{
  quint64 localRevision = 0;
  quint64 focusEpoch = 0;
  bool operator==(const ClipboardStamp &) const = default;
};

struct ReceivedPng
{
  QByteArray bytes;
  QImage pixels;
};

// Each receiver belongs to one authenticated connection generation.
class PngTransferReceiver
{
public:
  explicit PngTransferReceiver(qint64 byteLimit = maxEncodedBytes, qint64 pixelLimit = maxPixels);
  ~PngTransferReceiver();

  bool begin(const PngOffer &offer, ClipboardStamp stamp, QString &error);
  bool append(const QUuid &item, qint64 offset, QByteArrayView data, QString &error);
  std::optional<ReceivedPng> commit(const QUuid &item, ClipboardStamp current, QString &error);
  void cancel(const QUuid &item);

private:
  struct Staging;
  std::unique_ptr<Staging> m_staging;
  const qint64 m_byteLimit;
  const qint64 m_pixelLimit;
  quint64 m_latestRevision = 0;
};

// The local worker reads the same bounded frame bodies that the authenticated channel delivers.
std::optional<ReceivedPng> receivePngStream(QIODevice &stream, ClipboardStamp stamp, QString &error);
bool sendPngStream(QIODevice &stream, const QImage &image, quint64 revision, QString &error);

}
