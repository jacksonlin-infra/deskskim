// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "route.h"

#include <QByteArray>
#include <deque>

namespace deskskim {

inline constexpr int pcmSampleRate = 48000;
inline constexpr int pcmMinSamples = pcmSampleRate / 100;
inline constexpr int pcmMaxSamples = pcmSampleRate / 50;

struct AudioFrame
{
  AudioGrant grant;
  quint64 sequence;
  quint64 captureMicros;
  QByteArray samples;
};

inline constexpr int audioMaxVolume = 200;

QByteArray encodeAudioFrame(const AudioFrame &frame);
// Scales 16-bit PCM by a percentage. Above 100% loud peaks bend below full scale instead of clipping.
void applyAudioVolume(QByteArray &samples, int percent);
// Peak loudness from 0 (silent, or quieter than -60 dBFS) to 100 (full scale).
int audioLevel(QByteArrayView samples);
std::optional<AudioFrame> decodeAudioFrame(QByteArrayView packet);

class AudioCaptureBuffer
{
public:
  enum class Health { Closed, Starting, Streaming, StartupTimeout, Stalled };

  void start(AudioTime now);
  void stop();
  void route(std::optional<AudioRouteKey> route, AudioTime now);
  bool captured(QByteArray samples, AudioTime now);
  std::optional<AudioFrame> take(const AudioGrant &grant, AudioTime now);
  Health health(AudioTime now) const;

private:
  struct Capture
  {
    AudioTime time;
    QByteArray samples;
  };

  std::optional<AudioTime> m_started;
  std::optional<AudioTime> m_lastCapture;
  std::optional<AudioRouteKey> m_route;
  AudioTime m_routeSince;
  quint64 m_sequence = 0;
  std::deque<Capture> m_frames;
};

// The capture callback supplies PCM and its observation time. The transport
// receives a packet only after the selected session grants a live lease.
class AudioSender
{
public:
  std::vector<AudioRouteCommand> select(const AudioSelection &selection, AudioTime now);
  std::vector<AudioRouteCommand> tick(AudioTime now);
  bool ready(const AudioGrant &grant, AudioTime now);
  std::vector<AudioRouteCommand> stopped(const AudioRouteKey &key, AudioTime now);
  bool captured(QByteArray samples, AudioTime capturedAt);
  void captureSynthetic(quint64 &sampleIndex, AudioTime now);
  QByteArray packet(AudioTime now);
  bool sendingTo(const QUuid &session, AudioTime now) const;
  AudioCaptureBuffer::Health captureHealth(AudioTime now) const;

private:
  void updateCaptureRoute(AudioTime now);

  AudioRouter m_router;
  AudioCaptureBuffer m_capture;
  std::optional<AudioTime> m_nextSyntheticFrame;
};

}
