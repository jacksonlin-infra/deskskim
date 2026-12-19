#include "desktopclipboard.h"
#include "clipboard.h"
#include "codecworker.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <mutex>

namespace deskskim {

struct DesktopClipboard::State
{
  struct Write
  {
    ClipboardItem item;
    ClipboardStamp expected;
    quint64 revision;
    bool localCapture;
  };

  struct PreparedWrite
  {
    Write work;
    QByteArray bytes;
  };

  static void writeNext(const std::shared_ptr<State> &state);
  static void readLocal(const std::shared_ptr<State> &state, ClipboardStamp expected, quint64 revision,
                        int emptyRetries);
  static void prepare(const std::shared_ptr<State> &state, ClipboardStamp expected, quint64 revision,
                      ClipboardFormat format, QByteArray raw);
  std::optional<quint64> localRevision() const
  {
    return cached ? std::optional{cachedRevision.load()} : clipboardRevision();
  }

  bool current(const Write &work)
  {
    std::lock_guard lock(mutex);
    return writeRevision == work.revision && mayReceive && epoch == work.expected.focusEpoch &&
           localRevision() == work.expected.localRevision;
  }

  bool cached = false;
  std::atomic<quint64> cachedRevision{1};
  std::atomic_bool enabled{false};
  std::atomic_bool mayReceive{false};
  std::atomic_bool reading{false};
  std::atomic_bool committing{false};
  std::atomic<quint64> epoch{0};
  std::atomic<quint64> lastPublication{0};
  std::mutex mutex;
  std::optional<ClipboardItem> captured;
  quint64 capturedAt = 0;
  bool writing = false;
  quint64 writeRevision = 0;
  std::optional<Write> pending;
  std::optional<PreparedWrite> preparedWrite;
};

DesktopClipboard::DesktopClipboard(CachedAccess cached) : m_cached(std::move(cached)), m_state(std::make_shared<State>())
{
  m_state->cached = bool(m_cached.read) && bool(m_cached.write);
}

DesktopClipboard::~DesktopClipboard()
{
  route(0, false, false);
}

bool DesktopClipboard::supported()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  return clipboardRevision().has_value();
#else
  return false;
#endif
}

ClipboardStamp DesktopClipboard::stamp() const
{
  return {m_state->localRevision().value_or(0), m_state->epoch};
}

void DesktopClipboard::localSelectionChanged()
{
  ++m_state->cachedRevision;
}

bool DesktopClipboard::readyToReceive() const
{
  const auto revision = m_state->localRevision();
  std::lock_guard lock(m_state->mutex);
  return m_state->mayReceive && revision && !m_state->reading && !m_state->captured &&
         (m_observed == revision || m_state->lastPublication == *revision);
}

void DesktopClipboard::route(quint64 epoch, bool enabled, bool mayReceive)
{
  const bool focusChanged = m_state->epoch.exchange(epoch) != epoch;
  const bool ready = enabled && mayReceive;
  const bool receiveChanged = m_state->mayReceive.exchange(ready) != ready;
  if (focusChanged || receiveChanged)
    invalidatePublication();
  if (m_state->enabled.exchange(enabled) != enabled)
    m_observed = m_state->localRevision();
}

std::optional<ClipboardItem> DesktopClipboard::poll()
{
  const auto state = m_state;
  if (!state->enabled || state->committing)
    return std::nullopt;
  const auto current = state->localRevision();
  if (!current)
    return std::nullopt;

  if (state->cached) {
    std::optional<State::PreparedWrite> prepared;
    {
      std::lock_guard lock(state->mutex);
      prepared = std::exchange(state->preparedWrite, {});
    }
    if (prepared) {
      if (state->current(prepared->work) && m_cached.write(prepared->work.item.offer.format, prepared->bytes)) {
        state->lastPublication = *current;
        if (prepared->work.localCapture) {
          std::lock_guard lock(state->mutex);
          state->capturedAt = *current;
          state->captured = std::move(prepared->work.item);
        }
      }
      State::writeNext(state);
    }
  }

  {
    std::lock_guard lock(state->mutex);
    if (state->captured) {
      auto item = std::exchange(state->captured, std::nullopt);
      if (state->capturedAt == *current)
        return item;
    }
  }

  if (m_observed == current || state->lastPublication == *current || state->reading.exchange(true))
    return std::nullopt;
  m_observed = current;
  const auto observed = *current;
  const auto epoch = state->epoch.load();
  const auto revision = ++m_revision;

  if (state->cached) {
    auto [format, bytes] = m_cached.read();
    State::prepare(state, {observed, epoch}, revision, format, std::move(bytes));
    return std::nullopt;
  }
  QMetaObject::invokeMethod(QCoreApplication::instance(), [state, expected = ClipboardStamp{observed, epoch}, revision] {
#ifdef Q_OS_MACOS
    State::readLocal(state, expected, revision, 5);
#else
    State::readLocal(state, expected, revision, 0);
#endif
  }, Qt::QueuedConnection);
  return std::nullopt;
}

void DesktopClipboard::State::readLocal(const std::shared_ptr<State> &state, ClipboardStamp expected,
                                        quint64 revision, int emptyRetries)
{
  if (!state->enabled || clipboardRevision() != expected.localRevision) {
    state->reading = false;
    return;
  }
  QString error;
  auto raw = readClipboard(error);
  auto format = ClipboardFormat::Png;
  if (raw.isEmpty()) {
    raw = readClipboardText();
    format = ClipboardFormat::Text;
  }
  if (raw.isEmpty() && emptyRetries > 0 && clipboardRevision() == expected.localRevision) {
    // AppKit can change ownership before the new owner supplies data under that revision.
    QTimer::singleShot(50, QCoreApplication::instance(), [state, expected, revision, emptyRetries] {
      readLocal(state, expected, revision, emptyRetries - 1);
    });
    return;
  }
  prepare(state, expected, revision, format, std::move(raw));
}

void DesktopClipboard::State::prepare(const std::shared_ptr<State> &state, ClipboardStamp expected, quint64 revision,
                                      ClipboardFormat format, QByteArray raw)
{
  if (raw.isEmpty() || raw.size() > maxEncodedBytes || state->localRevision() != expected.localRevision) {
    state->reading = false;
    return;
  }

  QThreadPool::globalInstance()->start([state, expected, revision, format, raw = std::move(raw)]() mutable {
    QSize size(0, 0);
    if (format == ClipboardFormat::Png) {
      auto decoded = runImageCodec(raw, CodecOutput::Png);
      raw = std::move(decoded.png);
      size = decoded.size;
    }
    auto item = ClipboardSession::prepare(format, std::move(raw), size, revision, expected.focusEpoch);
    if (item && state->enabled) {
      std::lock_guard lock(state->mutex);
      state->capturedAt = expected.localRevision;
      state->captured = std::move(item);
    }
    state->reading = false;
  });
}

void DesktopClipboard::publish(ClipboardItem item, ClipboardStamp expected)
{
  if (!readyToReceive() || stamp() != expected)
    return;
  enqueue(std::move(item), expected, false);
}

bool DesktopClipboard::publishCapture(QByteArray png, ClipboardStamp expected)
{
  if (!m_state->cached || !readyToReceive() || stamp() != expected)
    return false;
  QBuffer buffer(&png);
  buffer.open(QIODevice::ReadOnly);
  const auto size = QImageReader(&buffer, "png").size();
  auto item = ClipboardSession::prepare(ClipboardFormat::Png, std::move(png), size, ++m_revision, expected.focusEpoch);
  if (!item)
    return false;
  enqueue(std::move(*item), expected, true);
  return true;
}

void DesktopClipboard::enqueue(ClipboardItem item, ClipboardStamp expected, bool localCapture)
{
  const auto state = m_state;
  {
    std::lock_guard lock(state->mutex);
    state->pending = State::Write{std::move(item), expected, ++state->writeRevision, localCapture};
    if (state->writing)
      return;
    state->writing = true;
  }
  State::writeNext(state);
}

void DesktopClipboard::invalidatePublication()
{
  std::lock_guard lock(m_state->mutex);
  ++m_state->writeRevision;
  m_state->pending.reset();
}

void DesktopClipboard::State::writeNext(const std::shared_ptr<State> &state)
{
  std::optional<Write> work;
  {
    std::lock_guard lock(state->mutex);
    work = std::exchange(state->pending, std::nullopt);
    if (!work) {
      state->writing = false;
      return;
    }
  }
  QThreadPool::globalInstance()->start([state, work = std::move(*work)] {
    QImage pixels;
    if (work.item.offer.format == ClipboardFormat::Png) {
#ifdef Q_OS_MACOS
      constexpr auto format = CodecOutput::Dimensions;
#else
      constexpr auto format = CodecOutput::Pixels;
#endif
      auto verified = runImageCodec(work.item.bytes, format);
      if (verified.size != work.item.offer.size) {
        writeNext(state);
        return;
      }
      pixels = std::move(verified.pixels);
    }

    if (state->cached) {
      QByteArray bytes = work.item.bytes;
      if (work.item.offer.format == ClipboardFormat::Png) {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        if (!pixels.save(&buffer, "BMP") || buffer.data().size() <= 14) {
          writeNext(state);
          return;
        }
        bytes = buffer.data().mid(14);
      }
      std::lock_guard lock(state->mutex);
      state->preparedWrite = PreparedWrite{work, std::move(bytes)};
      return;
    }

    QMetaObject::invokeMethod(QCoreApplication::instance(),
      [state, work = std::move(work), pixels = std::move(pixels)] {
        bool current;
        {
          std::lock_guard lock(state->mutex);
          current = state->writeRevision == work.revision;
        }
        const auto &expected = work.expected;
        if (current && state->mayReceive && state->epoch == expected.focusEpoch && clipboardRevision() == expected.localRevision) {
          state->committing = true;
          QString error;
          const bool applied = work.item.offer.format == ClipboardFormat::Png
              ? publishClipboard(work.item.bytes, pixels, error, expected.localRevision)
              : publishClipboardText(work.item.bytes, expected.localRevision);
          if (applied)
            state->lastPublication = clipboardRevision().value_or(0);
          state->committing = false;
        }
        writeNext(state);
      }, Qt::QueuedConnection);
  });
}

}
