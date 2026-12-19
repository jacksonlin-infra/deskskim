#pragma once

#include "clipboardsession.h"

#include <functional>

namespace deskskim {

// Bridges the core event loop to the GUI clipboard without waiting for image codecs.
class DesktopClipboard
{
public:
  // The native core already tracks selection ownership on Linux. The callbacks
  // read and replace its cached selection on the core event loop.
  struct CachedAccess
  {
    std::function<std::pair<ClipboardFormat, QByteArray>()> read;
    std::function<bool(ClipboardFormat, const QByteArray &)> write;
  };

  explicit DesktopClipboard(CachedAccess cached = {});
  ~DesktopClipboard();

  static bool supported();
  void localSelectionChanged();
  ClipboardStamp stamp() const;
  bool readyToReceive() const;
  void route(quint64 epoch, bool enabled, bool mayReceive);
  std::optional<ClipboardItem> poll();
  void publish(ClipboardItem item, ClipboardStamp expected);
  bool publishCapture(QByteArray png, ClipboardStamp expected);
  void invalidatePublication();

private:
  void enqueue(ClipboardItem item, ClipboardStamp expected, bool localCapture);
  struct State;
  CachedAccess m_cached;
  std::shared_ptr<State> m_state;
  std::optional<quint64> m_observed;
  quint64 m_revision = 0;
};

}
