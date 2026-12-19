// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QUuid>
#include <chrono>
#include <optional>
#include <vector>

namespace deskskim {

using AudioTime = std::chrono::steady_clock::time_point;
inline constexpr auto audioLeaseDuration = std::chrono::milliseconds(500);

enum class AudioMode { FollowFocus, Fixed, Paused };

struct AudioPeer
{
  QUuid session;
  bool online = false;
  bool authorized = false;
};

struct AudioSelection
{
  bool captureEnabled = false;
  AudioMode mode = AudioMode::Paused;
  AudioPeer focus;
  AudioPeer fixed;
};

struct AudioRouteKey
{
  QUuid recipient;
  quint64 generation = 0;
  bool operator==(const AudioRouteKey &) const = default;
};

struct AudioGrant
{
  AudioRouteKey route;
  quint64 serial = 0;
  bool operator==(const AudioGrant &) const = default;
};

struct AudioRouteCommand
{
  enum class Type { Prepare, Stop };
  Type type;
  AudioRouteKey route;
};

// Call from the authenticated input session's control loop with its local clock.
class AudioRouter
{
public:
  std::vector<AudioRouteCommand> select(const AudioSelection &selection, AudioTime now);
  std::vector<AudioRouteCommand> tick(AudioTime now);
  bool ready(const AudioGrant &grant, AudioTime now);
  std::vector<AudioRouteCommand> stopped(const AudioRouteKey &route, AudioTime now);
  std::optional<AudioGrant> sendGrant(AudioTime now) const;

private:
  struct Route
  {
    AudioRouteKey key;
    AudioTime deadline;
    std::optional<AudioGrant> grant;
    bool stopping = false;
  };

  QUuid m_target;
  quint64 m_generation = 0;
  std::optional<Route> m_route;
};

// Each instance belongs to one authenticated input session. It starts leases
// with its own clock before advertising them to the sender.
class AudioInputLease
{
public:
  explicit AudioInputLease(QUuid session);
  void setAuthorized(bool authorized);
  std::optional<AudioGrant> prepare(const AudioRouteKey &route, AudioTime now);
  std::optional<AudioGrant> renew(AudioTime now);
  bool acceptFrame(const AudioGrant &grant, quint64 sequence, AudioTime now);
  bool mayRender(const AudioGrant &grant, AudioTime now) const;
  std::optional<AudioTime> expiry(const AudioGrant &grant) const;
  bool stop(const AudioRouteKey &route);

private:
  struct TimedGrant
  {
    AudioGrant grant;
    AudioTime expiry;
  };

  void clear();

  QUuid m_session;
  bool m_authorized = false;
  quint64 m_latestGeneration = 0;
  std::optional<TimedGrant> m_current;
  std::optional<TimedGrant> m_pending;
  std::optional<quint64> m_lastFrame;
};

}
