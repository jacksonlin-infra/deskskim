#pragma once

#include "clipboardsession.h"

namespace deskskim {

// Main-controller state. The transport must register only authorized input-session
// generations and notify the relay when the group or its focus changes.
class ClipboardRelay
{
public:
  void reset();
  void focus(const QUuid &participant);
  quint64 focusEpoch() const { return m_epoch; }
  bool reserve(const QUuid &origin, const ClipboardOffer &offer);
  bool commit(const QUuid &origin, ClipboardItem item);
  void departed(const QUuid &participant);
  std::optional<ClipboardItem> delivery();

private:
  struct Source
  {
    QUuid participant;
    QUuid item;
    bool operator==(const Source &) const = default;
  };

  quint64 m_epoch = 1;
  quint64 m_previousEpoch = 0;
  quint64 m_revision = 0;
  QUuid m_active;
  QUuid m_previous;
  std::optional<Source> m_pending;
  std::optional<Source> m_owner;
  std::optional<ClipboardItem> m_latest;
  bool m_deliveryPending = false;
};

}
