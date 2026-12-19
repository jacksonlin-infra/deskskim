// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "pcm.h"
#include "wire.h"

#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <utility>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
constexpr auto captureStartup = 12s;
constexpr auto captureStall = 3s;
constexpr auto queueAge = 120ms;
constexpr std::size_t maxFrames = 12;
constexpr qsizetype preambleSize = 4;
constexpr qsizetype uuidSize = 16;
constexpr qsizetype generationOffset = preambleSize + uuidSize;
constexpr qsizetype grantOffset = generationOffset + sizeof(quint64);
constexpr qsizetype sequenceOffset = grantOffset + sizeof(quint64);
constexpr qsizetype timestampOffset = sequenceOffset + sizeof(quint64);
constexpr qsizetype countOffset = timestampOffset + sizeof(quint64);
constexpr qsizetype headerSize = countOffset + sizeof(quint16);

bool validPcm(qsizetype bytes)
{
  return bytes % 2 == 0 && bytes >= 2 * pcmMinSamples && bytes <= 2 * pcmMaxSamples;
}

bool validGrant(const AudioGrant &grant)
{
  return !grant.route.recipient.isNull() && grant.route.generation != 0 && grant.serial != 0;
}
}

void applyAudioVolume(QByteArray &samples, int percent)
{
  percent = std::clamp(percent, 0, audioMaxVolume);
  if (percent == 100)
    return;
  const float gain = percent / 100.0f;
  // Peaks approach 97% of full scale, leaving the virtual device some headroom.
  constexpr float knee = 0.8f, ceiling = 0.97f;
  auto *data = samples.data();
  for (qsizetype offset = 0; offset + 1 < samples.size(); offset += 2) {
    auto value = qFromLittleEndian<qint16>(data + offset) / 32768.0f * gain;
    if (const auto magnitude = std::abs(value); gain > 1 && magnitude > knee)
      value = std::copysign(knee + (ceiling - knee) * std::tanh((magnitude - knee) / (ceiling - knee)), value);
    const auto sample = std::lround(std::clamp(value * 32768.0f, -32768.0f, 32767.0f));
    qToLittleEndian<qint16>(static_cast<qint16>(sample), data + offset);
  }
}

int audioLevel(QByteArrayView samples)
{
  int peak = 0;
  for (qsizetype offset = 0; offset + 1 < samples.size(); offset += 2)
    peak = std::max(peak, std::abs(int(qFromLittleEndian<qint16>(samples.data() + offset))));
  if (!peak)
    return 0;
  const auto decibels = 20 * std::log10(peak / 32768.0);
  return std::clamp(int(std::lround((decibels + 60) * 100 / 60)), 0, 100);
}

QByteArray encodeAudioFrame(const AudioFrame &frame)
{
  if (!validGrant(frame.grant) || !validPcm(frame.samples.size()))
    return {};

  QByteArray packet("DSA1", preambleSize);
  packet.append(frame.grant.route.recipient.toRfc4122());
  packet.resize(headerSize);
  qToBigEndian(frame.grant.route.generation, packet.data() + generationOffset);
  qToBigEndian(frame.grant.serial, packet.data() + grantOffset);
  qToBigEndian(frame.sequence, packet.data() + sequenceOffset);
  qToBigEndian(frame.captureMicros, packet.data() + timestampOffset);
  qToBigEndian(static_cast<quint16>(frame.samples.size() / 2), packet.data() + countOffset);
  packet.append(frame.samples);
  return packet;
}

std::optional<AudioFrame> decodeAudioFrame(QByteArrayView packet)
{
  if (packet.size() < headerSize || !validPcm(packet.size() - headerSize) || !packet.startsWith("DSA1"))
    return {};
  const auto *bytes = packet.data();
  if (2 * qFromBigEndian<quint16>(bytes + countOffset) != packet.size() - headerSize)
    return {};
  const AudioGrant grant{{QUuid::fromRfc4122(packet.sliced(preambleSize, uuidSize)),
                           qFromBigEndian<quint64>(bytes + generationOffset)},
                          qFromBigEndian<quint64>(bytes + grantOffset)};
  if (!validGrant(grant))
    return {};
  return AudioFrame{grant, qFromBigEndian<quint64>(bytes + sequenceOffset),
                    qFromBigEndian<quint64>(bytes + timestampOffset), packet.sliced(headerSize).toByteArray()};
}

void AudioCaptureBuffer::start(AudioTime now)
{
  m_started = now;
  m_lastCapture.reset();
  m_frames.clear();
}

void AudioCaptureBuffer::stop()
{
  m_started.reset();
  m_lastCapture.reset();
  route(std::nullopt, {});
}

void AudioCaptureBuffer::route(std::optional<AudioRouteKey> route, AudioTime now)
{
  if (m_route == route)
    return;
  m_route = std::move(route);
  m_routeSince = now;
  m_sequence = 0;
  m_frames.clear();
}

bool AudioCaptureBuffer::captured(QByteArray samples, AudioTime now)
{
  if (!m_started || now < *m_started || (m_lastCapture && now < *m_lastCapture) || !validPcm(samples.size()))
    return false;
  m_lastCapture = now;
  if (m_route && now >= m_routeSince) {
    if (m_frames.size() == maxFrames)
      m_frames.pop_front();
    m_frames.push_back({now, std::move(samples)});
  }
  return true;
}

std::optional<AudioFrame> AudioCaptureBuffer::take(const AudioGrant &grant, AudioTime now)
{
  if (!validGrant(grant) || m_route != grant.route || health(now) != Health::Streaming)
    return {};
  while (!m_frames.empty() && now - m_frames.front().time >= queueAge)
    m_frames.pop_front();
  if (m_frames.empty())
    return {};
  auto capture = std::move(m_frames.front());
  m_frames.pop_front();
  const auto timestamp = std::chrono::duration_cast<std::chrono::microseconds>(capture.time - *m_started).count();
  return AudioFrame{grant, m_sequence++, static_cast<quint64>(timestamp), std::move(capture.samples)};
}

AudioCaptureBuffer::Health AudioCaptureBuffer::health(AudioTime now) const
{
  if (!m_started)
    return Health::Closed;
  if (!m_lastCapture)
    return now - *m_started >= captureStartup ? Health::StartupTimeout : Health::Starting;
  return now - *m_lastCapture >= captureStall ? Health::Stalled : Health::Streaming;
}

std::vector<AudioRouteCommand> AudioSender::select(const AudioSelection &selection, AudioTime now)
{
  if (!selection.captureEnabled) {
    m_capture.stop();
    m_nextSyntheticFrame.reset();
  } else if (m_capture.health(now) == AudioCaptureBuffer::Health::Closed) {
    m_capture.start(now);
  }

  auto commands = m_router.select(selection, now);
  updateCaptureRoute(now);
  return commands;
}

std::vector<AudioRouteCommand> AudioSender::tick(AudioTime now)
{
  auto commands = m_router.tick(now);
  updateCaptureRoute(now);
  return commands;
}

bool AudioSender::ready(const AudioGrant &grant, AudioTime now)
{
  const bool accepted = m_router.ready(grant, now);
  updateCaptureRoute(now);
  return accepted;
}

std::vector<AudioRouteCommand> AudioSender::stopped(const AudioRouteKey &key, AudioTime now)
{
  auto commands = m_router.stopped(key, now);
  updateCaptureRoute(now);
  return commands;
}

bool AudioSender::captured(QByteArray samples, AudioTime capturedAt)
{
  return m_capture.captured(std::move(samples), capturedAt);
}

void AudioSender::captureSynthetic(quint64 &sampleIndex, AudioTime now)
{
  // The sender can wake up less often than the 10 ms audio frames.
  // Preserve their spacing while keeping recovery within the capture age limit.
  if (!m_nextSyntheticFrame || now - *m_nextSyntheticFrame >= queueAge)
    m_nextSyntheticFrame = now;
  while (*m_nextSyntheticFrame <= now) {
    captured(syntheticAudioFrame(sampleIndex), *m_nextSyntheticFrame);
    *m_nextSyntheticFrame += 10ms;
  }
}

QByteArray AudioSender::packet(AudioTime now)
{
  const auto grant = m_router.sendGrant(now);
  const auto frame = grant ? m_capture.take(*grant, now) : std::nullopt;
  return frame ? encodeAudioFrame(*frame) : QByteArray{};
}

bool AudioSender::sendingTo(const QUuid &session, AudioTime now) const
{
  const auto grant = m_router.sendGrant(now);
  return grant && grant->route.recipient == session && captureHealth(now) == AudioCaptureBuffer::Health::Streaming;
}

AudioCaptureBuffer::Health AudioSender::captureHealth(AudioTime now) const
{
  return m_capture.health(now);
}

void AudioSender::updateCaptureRoute(AudioTime now)
{
  const auto grant = m_router.sendGrant(now);
  m_capture.route(grant ? std::optional{grant->route} : std::nullopt, now);
}

}
