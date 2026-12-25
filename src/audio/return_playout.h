// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Playback buffer for audio sent over a network. Platform independent, no allocation after construction.
//
// "Depth" is how long a sample would wait here if it had taken the fastest recent path. Unlike the
// raw level it does not move with jitter, only with clock drift, so it is what the speed control uses.
// "Level" is the audio actually queued.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

namespace deskskim {

class ReturnPlayout
{
public:
  static constexpr int rate = 48000;
  struct Config
  {
    double startMs = 60, minTargetMs = 40, maxTargetMs = 150, jumpMs = 200;
    double maxSpeed = 0.005;    // 0.5 %
    double fullSpeedErrorMs = 30; // depth error that uses the full speed range
    double marginMs = 20;       // one 10 ms pull plus scheduling slack
    double decayMsPerSec = 1;   // once the late arrivals behind a high target are forgotten
  };
  struct Stats
  {
    uint64_t underruns = 0, jumps = 0, starts = 0, stalls = 0, sourceGaps = 0, frames = 0;
    double levelMs = 0, depthMs = 0, targetMs = 0, jitterMs = 0, speed = 1;
    double lateMs = 0; // latest frame since takeLate(), over the fastest path
    bool playing = false;
  };

  ReturnPlayout() : ReturnPlayout(Config{}) {}
  explicit ReturnPlayout(Config c) : m_c(c), m_ring(size_t(cap) * 2), m_table(size_t(phases + 1) * taps), m_target(c.startMs)
  {
    buildTable();
  }

  // pcm: interleaved stereo. captureNs: sender clock. arrivalNs: local clock.
  void push(const int16_t *pcm, int n, uint64_t gen, int64_t captureNs, int64_t arrivalNs)
  {
    if (!m_haveGen || gen != m_gen) {
      m_haveGen = true;
      m_gen = gen;
      m_genStart = m_w;
      m_flush = true;
      m_bucketCount = 0;
      m_inStall = false;
    } else if (std::llabs(captureNs - m_endNs) > 5'000'000) {
      ++m_s.sourceGaps;
    }
    for (int i = 0; i < n; ++i, ++m_w) {
      m_ring[size_t(m_w & mask) * 2] = pcm[i * 2] / 32768.f;
      m_ring[size_t(m_w & mask) * 2 + 1] = pcm[i * 2 + 1] / 32768.f;
    }
    m_endNs = captureNs + int64_t(n) * 1'000'000'000 / rate;
    ++m_s.frames;
    observe(double(arrivalNs - captureNs) / 1e6, arrivalNs);
    if (m_w - m_r > cap - 4096) // far beyond the jump limit: nobody is pulling
      m_r = m_w - samples(m_target);
  }

  // The sender was told to stop: what follows is silence on purpose, not an underrun.
  // Returns the capture time up to which this generation will have been heard once it has faded out, nothing if none of
  // it was heard.
  std::optional<int64_t> finish()
  {
    std::optional<int64_t> heard;
    if (m_haveGen && !m_pendingStart) {
      const int64_t end = m_state == Play      ? m_r + fadeLen
                          : m_state == FadeOut ? std::max(m_resume, m_r) + m_fadeOut
                                               : m_r;
      heard = m_endNs - (m_w - std::min(end, m_w)) * 1'000'000'000 / rate;
    }
    m_haveGen = false;
    m_genStart = m_w;
    m_flush = true;
    m_floorNs = INT64_MIN;
    m_goOn = false;
    return heard;
  }

  // Before finish(), when nobody has listened for a while: what would fade out now is long over.
  void cut()
  {
    m_state = Fill;
    m_cross = 0;
  }

  // After finish(): the generation that follows was heard up to here before. Nothing older is played again, and what is
  // queued behind it goes on at once, because its delay is still the one it had.
  void resume(int64_t heardNs)
  {
    m_floorNs = heardNs;
    m_goOn = true;
  }

  void pull(float *out, int n, int64_t nowNs)
  {
    if (m_flush) {
      m_flush = false;
      if (m_state == Play)
        beginFadeOut(m_genStart);
      m_pendingStart = true;
    }
    if (m_state == Play)
      control(n, nowNs);
    for (int i = 0; i < n; ++i) {
      if (m_state == Fill && i % 48 == 0)
        tryStart();
      float l = 0, r = 0;
      // Nothing can arrive while this call runs, so if the queue ends inside it the gap is certain:
      // fade out over the last real samples instead of stopping dead.
      if (m_state == Play && left() < n - i + 2 && left() <= fadeLen + 2) {
        ++m_s.underruns;
        beginFadeOut(m_w - half - 1);
      }
      if (m_state == Play) {
        read(m_r, m_frac, l, r);
        if (m_cross > 0) {
          float a, b;
          read(m_oldR, m_oldFrac, a, b);
          const float g = float(m_cross) / crossLen; // old side, linear: both sides are the same programme
          l = l * (1 - g) + a * g;
          r = r * (1 - g) + b * g;
          advance(m_oldR, m_oldFrac, m_speed);
          --m_cross;
        }
        if (m_fadeIn > 0) {
          const float g = ramp(1 - double(m_fadeIn) / fadeLen);
          l *= g, r *= g;
          --m_fadeIn;
        }
        advance(m_r, m_frac, m_speed);
      } else if (m_state == FadeOut) {
        // If the real samples run out first, turn around and play them backwards: no step, no click.
        read(m_r, m_frac, l, r);
        m_back = m_back || m_r + 1 >= m_limit;
        m_r += m_back ? -1 : 1;
        m_resume = std::max(m_resume, m_r);
        const float g = ramp(double(m_fadeOut) / fadeLen) * m_fadeGain;
        l *= g, r *= g;
        if (--m_fadeOut == 0) {
          m_state = Fill;
          m_r = m_resume;
        }
      }
      out[i * 2] = l;
      out[i * 2 + 1] = r;
    }
    m_s.levelMs = m_state == Play ? ms(m_w - m_r) : ms(m_w - fillFrom());
    m_s.targetMs = m_target;
    m_s.speed = m_state == Play ? m_speed : 1;
    m_s.playing = m_state == Play;
  }

  const Stats &stats() const { return m_s; }
  void takeLate() { m_s.lateMs = 0; }
  // Capture time (sender clock) of the next sample to be played.
  int64_t headCaptureNs() const { return m_endNs - int64_t(double(m_w - m_r) - m_frac) * 1'000'000'000 / rate; }

private:
  static constexpr int cap = 1 << 16, mask = cap - 1;
  static constexpr int taps = 48, half = taps / 2, phases = 512;
  static constexpr int fadeLen = 240, crossLen = 480;
  static constexpr int buckets = 10;                 // seconds the fastest path is remembered
  static constexpr int spans = 30, spanSeconds = 10; // five minutes for how late frames can be
  enum State { Fill, Play, FadeOut };

  static double ms(int64_t s) { return double(s) * 1000 / rate; }
  static int64_t samples(double v) { return int64_t(v * rate / 1000); }
  static float ramp(double x) { return float(0.5 - 0.5 * std::cos(3.14159265358979 * std::clamp(x, 0.0, 1.0))); }
  static void advance(int64_t &pos, double &frac, double by)
  {
    frac += by;
    const auto whole = int64_t(frac);
    pos += whole;
    frac -= double(whole);
  }

  void buildTable()
  {
    const auto bessel = [](double x) {
      double sum = 1, term = 1;
      for (int k = 1; k < 40; ++k)
        sum += term *= (x / 2 / k) * (x / 2 / k);
      return sum;
    };
    constexpr double beta = 7, pi = 3.14159265358979323846;
    for (int p = 0; p <= phases; ++p) {
      double total = 0;
      for (int t = 0; t < taps; ++t) {
        const double x = t - (half - 1) - double(p) / phases; // distance from the wanted point
        const double w = x / half;
        const double v = (std::abs(x) < 1e-12 ? 1 : std::sin(pi * x) / (pi * x)) *
                         (std::abs(w) >= 1 ? 0 : bessel(beta * std::sqrt(1 - w * w)) / bessel(beta));
        m_table[size_t(p) * taps + t] = float(v);
        total += v;
      }
      for (int t = 0; t < taps; ++t)
        m_table[size_t(p) * taps + t] /= float(total);
    }
  }

  void read(int64_t pos, double frac, float &l, float &r) const
  {
    const double fp = frac * phases;
    const int p = int(fp);
    const float mix = float(fp - p);
    const float *a = &m_table[size_t(p) * taps], *b = a + taps;
    l = r = 0;
    for (int t = 0; t < taps; ++t) {
      const float c = p == phases ? a[t] : a[t] + (b[t] - a[t]) * mix;
      const size_t at = size_t((pos + t - (half - 1)) & mask) * 2;
      l += c * m_ring[at];
      r += c * m_ring[at + 1];
    }
  }

  void observe(double lateMs, int64_t nowNs)
  {
    const int64_t second = nowNs / 1'000'000'000;
    if (m_bucketCount == 0 || second != m_bucketSecond) {
      m_bucketSecond = second;
      m_bucketAt = (m_bucketAt + 1) % buckets;
      m_bucketCount = std::min(m_bucketCount + 1, buckets);
      m_min[m_bucketAt] = lateMs;
    }
    // Remember late frames for minutes, not seconds. In long test runs something held every
    // frame back 25-40 ms about twice a minute; a target that had come down again in between ran dry
    // each time. Kept as excess over the fastest path, so clock drift does not add up.
    if (const int64_t span = nowNs / 1'000'000'000 / spanSeconds; span != m_span) {
      if (m_span == 0) // until we know this network, keep what we started with
        m_excess[0] = m_c.startMs - m_c.marginMs;
      else
        m_excess[m_spanAt = (m_spanAt + 1) % spans] = 0;
      m_span = span;
    }
    m_min[m_bucketAt] = std::min(m_min[m_bucketAt], lateMs);
    m_minLate = 1e18;
    for (int i = 0; i < m_bucketCount; ++i)
      m_minLate = std::min(m_minLate, m_min[(m_bucketAt - i + buckets) % buckets]);

    // A delay no allowed target could cover (and the burst that ends it) says nothing about the
    // target worth keeping: counting it would only add latency.
    const double excess = lateMs - m_minLate;
    m_s.lateMs = std::max(m_s.lateMs, excess);
    if (excess > m_c.maxTargetMs - m_c.marginMs) {
      if (!m_inStall)
        ++m_s.stalls;
      m_inStall = true;
    } else if (excess < m_c.marginMs) {
      m_inStall = false;
    }
    if (!m_inStall)
      m_excess[m_spanAt] = std::max(m_excess[m_spanAt], excess);
    m_s.jitterMs = *std::max_element(m_excess, m_excess + spans);
    const double want = std::clamp(m_s.jitterMs + m_c.marginMs, m_c.minTargetMs, m_c.maxTargetMs);
    if (want >= m_target)
      m_target = want;
    else if (m_lastObserve)
      m_target = std::max(want, m_target - m_c.decayMsPerSec * double(nowNs - m_lastObserve) / 1e9);
    m_lastObserve = nowNs;
  }

  void control(int n, int64_t nowNs)
  {
    const double depth = double(nowNs - headCaptureNs()) / 1e6 - m_minLate;
    const double blend = 1 - std::exp(-double(n) / rate); // about one second
    m_s.depthMs = m_freshDepth ? depth : m_s.depthMs + (depth - m_s.depthMs) * blend;
    m_freshDepth = false;
    const double want = 1 + std::clamp((m_s.depthMs - m_target) / m_c.fullSpeedErrorMs, -1.0, 1.0) * m_c.maxSpeed;
    const double step = 0.02 * double(n) / rate; // reach the full range in a quarter of a second
    m_speed += std::clamp(want - m_speed, -step, step);
    if (ms(m_w - m_r) > m_c.jumpMs && m_cross == 0) {
      ++m_s.jumps;
      m_oldR = m_r, m_oldFrac = m_frac, m_cross = crossLen;
      m_r = m_w - samples(m_target);
      m_frac = 0;
      m_freshDepth = true;
    }
  }

  // Samples that can still be read before the interpolation filter runs past the end.
  int64_t left() const { return m_w - m_r - half - 1; }
  int64_t fillFrom() const { return m_pendingStart ? m_genStart : m_r; }

  void tryStart()
  {
    int64_t from = fillFrom();
    if (m_pendingStart && m_floorNs != INT64_MIN)
      from = std::max(from, m_w - std::max<int64_t>(m_endNs - m_floorNs, 0) * rate / 1'000'000'000);
    // Only right away. If too little is left now, this is a gap like any other.
    const bool goOn = m_goOn && m_w - from > 2 * fadeLen;
    m_goOn = false;
    if (!goOn && m_w - from < samples(m_target))
      return;
    m_r = std::max(from, m_w - samples(m_target) - half);
    m_frac = 0;
    m_pendingStart = false;
    m_state = Play;
    m_fadeIn = fadeLen;
    m_speed = 1;
    m_freshDepth = true;
    ++m_s.starts;
  }

  void beginFadeOut(int64_t limit)
  {
    m_limit = limit;
    m_resume = m_r;
    m_state = FadeOut;
    m_fadeOut = fadeLen;
    m_back = false;
    m_fadeGain = m_fadeIn > 0 ? ramp(1 - double(m_fadeIn) / fadeLen) : 1;
    m_fadeIn = 0;
    m_cross = 0;
  }

  Config m_c;
  Stats m_s;
  std::vector<float> m_ring, m_table;
  int64_t m_w = 0, m_r = 0, m_oldR = 0, m_limit = 0, m_resume = 0, m_genStart = 0, m_endNs = 0, m_floorNs = INT64_MIN, m_lastObserve = 0, m_span = 0, m_bucketSecond = 0;
  double m_frac = 0, m_oldFrac = 0, m_speed = 1, m_target, m_minLate = 0;
  double m_min[buckets]{}, m_excess[spans]{};
  int m_spanAt = 0, m_bucketAt = 0, m_bucketCount = 0, m_fadeIn = 0, m_fadeOut = 0, m_cross = 0;
  float m_fadeGain = 1;
  uint64_t m_gen = 0;
  bool m_haveGen = false, m_flush = false, m_pendingStart = true, m_goOn = false, m_inStall = false, m_back = false, m_freshDepth = true;
  State m_state = Fill;
};
}
