// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "route.h"

#include <utility>

namespace deskskim {
namespace {
constexpr auto prepareTimeout = std::chrono::seconds(1);

QUuid desiredTarget(const AudioSelection &selection)
{
  if (!selection.captureEnabled || selection.mode == AudioMode::Paused)
    return {};
  const auto &peer = selection.mode == AudioMode::FollowFocus ? selection.focus : selection.fixed;
  return peer.online && peer.authorized ? peer.session : QUuid{};
}
}

std::vector<AudioRouteCommand> AudioRouter::select(const AudioSelection &selection, AudioTime now)
{
  m_target = desiredTarget(selection);
  return tick(now);
}

std::vector<AudioRouteCommand> AudioRouter::tick(AudioTime now)
{
  using Type = AudioRouteCommand::Type;
  std::vector<AudioRouteCommand> commands;
  if (m_route) {
    auto &old = *m_route;
    const bool expired = now >= old.deadline;
    if (!old.stopping && (expired || old.key.recipient != m_target)) {
      old.stopping = true;
      commands.push_back({Type::Stop, old.key});
    }
    if (!old.stopping || (old.grant && !expired))
      return commands;
    m_route.reset();
  }

  if (!m_target.isNull()) {
    const AudioRouteKey key{m_target, ++m_generation};
    m_route = Route{key, now + prepareTimeout, std::nullopt};
    commands.push_back({Type::Prepare, key});
  }
  return commands;
}

bool AudioRouter::ready(const AudioGrant &grant, AudioTime now)
{
  if (!m_route || m_route->stopping || now >= m_route->deadline || m_route->key != grant.route ||
      m_target != grant.route.recipient || grant.serial == 0 ||
      (m_route->grant && m_route->grant->serial >= grant.serial))
    return false;

  m_route->grant = grant;
  // The receiver started this lease before sending Ready. Its latest possible
  // expiry is therefore one lease duration after our receipt of Ready.
  m_route->deadline = now + audioLeaseDuration;
  return true;
}

std::vector<AudioRouteCommand> AudioRouter::stopped(const AudioRouteKey &route, AudioTime now)
{
  if (!m_route || !m_route->stopping || m_route->key != route)
    return {};
  m_route.reset();
  return tick(now);
}

std::optional<AudioGrant> AudioRouter::sendGrant(AudioTime now) const
{
  if (!m_route || m_route->stopping || now >= m_route->deadline)
    return {};
  return m_route->grant;
}

AudioInputLease::AudioInputLease(QUuid session) : m_session(std::move(session)) {}

void AudioInputLease::setAuthorized(bool authorized)
{
  m_authorized = authorized;
  if (!authorized)
    clear();
}

std::optional<AudioGrant> AudioInputLease::prepare(const AudioRouteKey &route, AudioTime now)
{
  if (!m_authorized || m_session.isNull() || route.recipient != m_session || route.generation <= m_latestGeneration)
    return {};

  clear();
  m_latestGeneration = route.generation;
  m_current = TimedGrant{{route, 1}, now + audioLeaseDuration};
  return m_current->grant;
}

std::optional<AudioGrant> AudioInputLease::renew(AudioTime now)
{
  if (!m_current || now >= m_current->expiry)
    return {};
  if (m_pending)
    return now < m_pending->expiry ? std::optional{m_pending->grant} : std::nullopt;

  m_pending = TimedGrant{{m_current->grant.route, m_current->grant.serial + 1}, now + audioLeaseDuration};
  return m_pending->grant;
}

bool AudioInputLease::acceptFrame(const AudioGrant &grant, quint64 sequence, AudioTime now)
{
  if (m_lastFrame && sequence <= *m_lastFrame)
    return false;

  if (m_pending && m_pending->grant == grant && now < m_pending->expiry)
    m_current = std::exchange(m_pending, {});

  if (!mayRender(grant, now))
    return false;
  m_lastFrame = sequence;
  return true;
}

bool AudioInputLease::mayRender(const AudioGrant &grant, AudioTime now) const
{
  return m_authorized && m_current && grant == m_current->grant && now < m_current->expiry;
}

std::optional<AudioTime> AudioInputLease::expiry(const AudioGrant &grant) const
{
  if (!m_authorized || !m_current || grant != m_current->grant)
    return {};
  return m_current->expiry;
}

bool AudioInputLease::stop(const AudioRouteKey &route)
{
  if (!m_current || m_current->grant.route != route)
    return false;
  clear();
  return true;
}

void AudioInputLease::clear()
{
  m_current.reset();
  m_pending.reset();
  m_lastFrame.reset();
}

}
