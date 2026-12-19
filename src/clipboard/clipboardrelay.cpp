#include "clipboardrelay.h"

namespace deskskim {

void ClipboardRelay::reset()
{
  ++m_epoch;
  m_previousEpoch = 0;
  m_pending.reset();
  m_owner.reset();
  m_latest.reset();
  m_deliveryPending = false;
}

void ClipboardRelay::focus(const QUuid &participant)
{
  if (participant == m_active)
    return;
  m_previousEpoch = m_epoch++;
  m_previous = m_active;
  m_active = participant;
  m_deliveryPending = true;
}

bool ClipboardRelay::reserve(const QUuid &origin, const ClipboardOffer &offer)
{
  const bool leftFocus = origin == m_previous && offer.focusEpoch == m_previousEpoch;
  if (offer.item.isNull() || (offer.focusEpoch != m_epoch && !leftFocus))
    return false;

  m_pending = Source{origin, offer.item};
  m_deliveryPending = false;
  return true;
}

bool ClipboardRelay::commit(const QUuid &origin, ClipboardItem item)
{
  if (m_pending != Source{origin, item.offer.item})
    return false;

  m_owner = m_pending;
  m_latest = std::move(item);
  m_pending.reset();
  m_deliveryPending = true;
  return true;
}

void ClipboardRelay::departed(const QUuid &participant)
{
  if (m_pending && m_pending->participant == participant)
    m_pending.reset();
  if (m_owner && m_owner->participant == participant) {
    m_owner.reset();
    m_latest.reset();
    m_deliveryPending = false;
  }
}

std::optional<ClipboardItem> ClipboardRelay::delivery()
{
  if (!m_deliveryPending || m_pending || !m_latest || !m_owner || m_active == m_owner->participant)
    return std::nullopt;

  m_deliveryPending = false;
  auto forwarded = *m_latest;
  forwarded.offer.revision = ++m_revision;
  forwarded.offer.focusEpoch = m_epoch;
  return forwarded;
}

}
