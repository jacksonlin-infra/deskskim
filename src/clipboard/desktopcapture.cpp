#include "desktopcapture.h"
#include "areacapture.h"
#include "clipboard.h"

#include <QCoreApplication>
#include <QPointer>
#include <atomic>
#include <mutex>
#include <utility>

namespace deskskim {

struct DesktopCapture::State
{
  std::atomic<quint64> serial{0};
  QPointer<AreaCapture> selector;
  std::mutex mutex;
  std::optional<ClipboardCapture> result;
  QByteArray image;
};

DesktopCapture::DesktopCapture() : m_state(std::make_shared<State>()) {}
DesktopCapture::~DesktopCapture() { cancel(); }

void DesktopCapture::start(ClipboardCapture request, bool returnImage)
{
  const auto state = m_state;
  cancel();
  const auto serial = state->serial.load();
  QMetaObject::invokeMethod(QCoreApplication::instance(), [state, request, serial, returnImage] {
    if (state->serial != serial)
      return;
    auto *selector = new AreaCapture(QCoreApplication::instance());
    state->selector = selector;
    const auto original = returnImage ? std::nullopt : clipboardRevision();
    const auto finish = [state, request, serial, original, returnImage, selector](AreaCapture::Result status, QByteArray bytes) {
      selector->deleteLater();
      if (state->serial != serial)
        return;
      using Phase = ClipboardCapture::Phase;
      auto phase = Phase::Unavailable;
      if (status == AreaCapture::Result::Cancelled)
        phase = Phase::Cancelled;
      if (status == AreaCapture::Result::Expired)
        phase = Phase::Expired;
      if (status == AreaCapture::Result::Captured && returnImage) {
        phase = Phase::Captured;
      } else if (status == AreaCapture::Result::Captured && original) {
        QString error;
        const auto pixels = decodeImage(bytes, error);
        if (!pixels.isNull() && state->serial == serial && publishClipboard(bytes, pixels, error, original))
          phase = Phase::Captured;
      }
      std::lock_guard guard(state->mutex);
      if (state->serial == serial) {
        state->result = {request.id, request.focusEpoch, phase, 0};
        if (returnImage && phase == Phase::Captured)
          state->image = std::move(bytes);
      }
    };
    if ((!returnImage && !original) || !selector->start(request.timeoutMs, finish))
      finish(AreaCapture::Result::Failed, {});
  }, Qt::QueuedConnection);
}

void DesktopCapture::cancel()
{
  const auto state = m_state;
  ++state->serial;
  {
    std::lock_guard guard(state->mutex);
    state->result.reset();
    state->image.clear();
  }
  if (auto *app = QCoreApplication::instance()) {
    QMetaObject::invokeMethod(app, [state] {
      if (state->selector)
        state->selector->cancel();
    }, Qt::QueuedConnection);
  }
}

std::optional<ClipboardCapture> DesktopCapture::takeResult(QByteArray *image)
{
  std::lock_guard guard(m_state->mutex);
  if (image)
    *image = std::exchange(m_state->image, {});
  return std::exchange(m_state->result, std::nullopt);
}

}
