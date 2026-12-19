// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "pcm.h"
#include "net/AudioAssociation.h"

namespace deskskim {

enum class AudioMessage : quint8 { Prepare = 1, Stop, Ready, Stopped, Suspended };

struct AudioControlFrame
{
  AudioMessage type;
  AudioGrant grant;
};

inline constexpr qsizetype audioControlBytes = 1 + 16 + 8 + 8;
inline constexpr qsizetype audioMediaPrefix = 2;
inline constexpr qsizetype maximumAudioPacket = 54 + 2 * pcmMaxSamples;

QByteArray encodeAudioControl(const AudioControlFrame &frame);
std::optional<AudioControlFrame> decodeAudioControl(QByteArrayView bytes);
QByteArray frameAudioPacket(QByteArray packet);
qsizetype audioPacketLength(QByteArrayView prefix);
QByteArray syntheticAudioFrame(quint64 &sampleIndex);

}
