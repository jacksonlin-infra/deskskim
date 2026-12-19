#pragma once

#include "pngtransfer.h"

#include <QDeadlineTimer>
#include <functional>

namespace deskskim {

enum class ClipboardFormat : quint8 { Png = 1, Text = 2 };

struct ClipboardOffer : PngOffer
{
  quint64 focusEpoch = 0;
  ClipboardFormat format = ClipboardFormat::Png;
};

struct ClipboardItem
{
  ClipboardOffer offer;
  QByteArray bytes;
};

struct ClipboardFocus
{
  QUuid generation;
  quint64 epoch = 0;
  bool enabled = false;
  bool active = false;
};

struct ClipboardCapture
{
  enum class Phase : quint8 { Begin, Cancel, Captured, Cancelled, Unavailable, Expired };
  QUuid id;
  quint64 focusEpoch = 0;
  Phase phase = Phase::Unavailable;
  quint32 timeoutMs = 0;
};

// The caller owns the authenticated connection and supplies the current local
// clipboard stamp. This protocol shares one revision sequence for text and PNG.
class ClipboardSession
{
public:
  using Send = std::function<void(const QByteArray &)>;
  using Accept = std::function<bool(const ClipboardOffer &)>;
  using Deliver = std::function<void(ClipboardItem, ClipboardStamp)>;
  using Focus = std::function<bool(ClipboardFocus)>;
  using Capture = std::function<void(ClipboardCapture)>;

  static constexpr quint32 capability = 1;
  static constexpr quint32 captureCapability = 2;
  static constexpr qsizetype headerBytes = 5;
  static constexpr qsizetype maximumFrameBytes = 16 + 4 + pngChunkBytes;

  ClipboardSession(qint64 limit, Send send);
  ~ClipboardSession();

  bool offer(const ClipboardItem &item);
  void cancelOutgoing();
  void invalidateIncoming();
  void expire();
  void announce(const ClipboardFocus &focus);
  void sendCapture(const ClipboardCapture &capture);
  // Pass one complete frame. A false result indicates a framing violation.
  bool receive(QByteArrayView frame, ClipboardStamp current, const Accept &accept, const Deliver &deliver,
               const Focus &focus = {}, const Capture &capture = {});
  static std::optional<ClipboardItem> prepare(ClipboardFormat format, QByteArray data, QSize size,
                                               quint64 revision, quint64 epoch);
  static qsizetype frameBytes(QByteArrayView header);

private:
  struct Incoming;
  void requestChunks();
  bool receiveOffer(QByteArrayView body, const QUuid &item, ClipboardStamp current, const Accept &accept);
  bool receiveChunk(QByteArrayView body, const QUuid &item, ClipboardStamp current);
  bool receiveCommit(QByteArrayView body, const QUuid &item, ClipboardStamp current, const Deliver &deliver);
  bool receiveRequest(QByteArrayView body, const QUuid &item);

  const qint64 m_limit;
  const Send m_send;
  std::unique_ptr<Incoming> m_incoming;
  std::optional<ClipboardItem> m_outgoing;
  QDeadlineTimer m_sendDeadline;
  quint64 m_receivedRevision = 0;
  quint64 m_sentRevision = 0;
  qsizetype m_nextOffset = 0;
};

}
