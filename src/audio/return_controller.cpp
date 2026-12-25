// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_controller.h"

#include <algorithm>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
constexpr auto lingering = 200ms;
// A sender stops within a second when it does not hear from us, so a stalled network delivers little more than that at
// once. Beyond it a device sends faster than sound is made.
constexpr double burstFrames = 300;
constexpr double framesPerSecond = 110;
constexpr int framesAfterStop = 300;
constexpr std::size_t recentFrames = 20; // more than the buffer ever waits for
}

ReturnController::ReturnController(std::unique_ptr<ReturnOutput> output, Send send)
    : m_output(std::move(output)), m_send(std::move(send))
{
}

ReturnController::~ReturnController() = default;

void ReturnController::joined(const QUuid &session, ReturnTime now)
{
  Peer peer;
  peer.allowance = burstFrames;
  peer.allowanceAt = now;
  m_peers.insert_or_assign(session, std::move(peer));
}

void ReturnController::departed(const QUuid &session)
{
  if (!m_peers.erase(session) || m_target != session)
    return;
  m_target = {};
  m_buffer.select(0);
}

void ReturnController::command(const QUuid &session, Peer &peer, ReturnMessage type)
{
  m_send(session, encodeReturnCommand({type, peer.generation}));
}

void ReturnController::focus(const QUuid &session, ReturnTime now)
{
  const auto next = m_peers.find(m_peers.contains(m_stick) ? m_stick : session);
  const auto target = next == m_peers.end() ? QUuid{} : next->first;
  if (target != m_target) {
    if (const auto old = m_peers.find(m_target); old != m_peers.end())
      old->second.left = now;
    m_target = target;
    if (next == m_peers.end()) {
      m_buffer.select(0);
    } else {
      auto &peer = next->second;
      peer.left.reset();
      if (!peer.capturing) {
        peer.capturing = true;
        peer.generation = ++m_generation;
        peer.renewAt = now;
      }
      m_buffer.select(peer.generation, peer.recent);
      m_output->start(m_buffer);
      m_started = true;
    }
  }

  bool capturing = false;
  for (auto &[id, peer] : m_peers) {
    if (!peer.capturing)
      continue;
    if (peer.left && now - *peer.left >= lingering) {
      command(id, peer, ReturnMessage::Stop);
      peer.capturing = false;
      peer.left.reset();
      peer.afterStop = 0;
      peer.recent.clear();
      continue;
    }
    capturing = true;
    if (now >= peer.renewAt) {
      command(id, peer, ReturnMessage::Start);
      peer.renewAt = now + returnRenewEvery;
    }
  }
  if (capturing) {
    m_wanted = now;
  } else if (m_started && now - m_wanted >= lingering) {
    // Not at once: when a device disappears, what was heard still has to fade out.
    m_output->stop();
    m_started = false;
  }
}

bool ReturnController::receive(const QUuid &session, QByteArrayView bytes, ReturnTime now)
{
  const auto found = m_peers.find(session);
  if (found == m_peers.end())
    return false;
  auto &peer = found->second;
  if (!peer.partial.isEmpty()) {
    peer.partial.append(bytes);
    bytes = peer.partial;
  }
  while (bytes.size() >= returnPrefixBytes) {
    // The only thing a controlled computer sends is frames, and they are all the same size.
    if (returnBodyLength(bytes) != returnFrameBytes)
      return false;
    if (bytes.size() < returnPrefixBytes + returnFrameBytes)
      break;
    if (!accept(session, peer, bytes.sliced(returnPrefixBytes, returnFrameBytes), now))
      return false;
    bytes = bytes.sliced(returnPrefixBytes + returnFrameBytes);
  }
  peer.partial = bytes.toByteArray();
  return true;
}

bool ReturnController::accept(const QUuid &session, Peer &peer, QByteArrayView body, ReturnTime now)
{
  const auto passed = std::chrono::duration<double>(now - peer.allowanceAt).count();
  peer.allowance = std::min(burstFrames, peer.allowance + std::max(passed, 0.0) * framesPerSecond);
  peer.allowanceAt = now;
  if ((peer.allowance -= 1) < 0 || !decodeReturnFrame(body, m_frame))
    return false;
  // Nobody asked for this one.
  if (m_frame.generation > peer.generation)
    return false;
  if (!peer.capturing)
    return ++peer.afterStop <= framesAfterStop; // on its way when the stop was sent
  if (m_frame.generation != peer.generation)
    return true;
  const auto arrivalNs = returnNanoseconds(now);
  if (peer.recent.size() == recentFrames)
    peer.recent.pop_front();
  peer.recent.emplace_back(m_frame, arrivalNs);
  if (session == m_target)
    m_buffer.offer(m_frame, arrivalNs);
  return true;
}

QUuid ReturnController::heard() const
{
  return !m_target.isNull() && m_buffer.stats().playing ? m_target : QUuid{};
}

}
