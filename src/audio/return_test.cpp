// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_controller.h"
#include "return_synthetic.h"

#include <QTest>
#include <QtEndian>
#include <deque>
#include <random>
#include <thread>

using namespace deskskim;
using namespace std::chrono_literals;

namespace {
const QUuid mac("{00000000-0000-0000-0000-000000000001}");
const QUuid ubuntu("{00000000-0000-0000-0000-000000000002}");
const QUuid nobody;
constexpr qsizetype commandSize = returnPrefixBytes + returnCommandBytes;
constexpr qsizetype frameSize = returnPrefixBytes + returnFrameBytes;

// A frame of a tone, so that a click shows as a break in it.
ReturnFrame frame(quint64 generation, quint64 number, double hz = returnToneHz)
{
  ReturnFrame result;
  result.generation = generation;
  result.captureNs = qint64(number) * 10'000'000;
  for (int i = 0; i < returnFrameSamples; ++i) {
    const auto sample = double((number * returnFrameSamples + i) % returnRate);
    result.pcm[2 * i] = result.pcm[2 * i + 1] =
        qint16(std::lround(8192 * std::sin(2 * 3.14159265358979 * hz * sample / returnRate)));
  }
  return result;
}

float peak(const std::vector<float> &samples)
{
  float result = 0;
  for (const float value : samples)
    result = std::max(result, std::abs(value));
  return result;
}

class FakeOutput final : public ReturnOutput
{
public:
  struct Shared
  {
    ReturnBuffer *buffer = nullptr;
    int starts = 0;
  };
  explicit FakeOutput(std::shared_ptr<Shared> shared) : m_shared(std::move(shared)) {}
  void start(ReturnBuffer &buffer) override
  {
    m_shared->starts += !m_shared->buffer;
    m_shared->buffer = &buffer;
  }
  void stop() override { m_shared->buffer = nullptr; }
  State state() const override { return m_shared->buffer ? State::Playing : State::Idle; }

private:
  std::shared_ptr<Shared> m_shared;
};

// A controller with a clock of its own. Devices answer like the real ones as long as they are in `obedient`.
struct Room
{
  std::shared_ptr<FakeOutput::Shared> device = std::make_shared<FakeOutput::Shared>();
  std::map<QUuid, QList<ReturnCommand>> sent;
  std::map<QUuid, ReturnLease> leases;
  std::map<QUuid, quint64> numbers;
  ReturnTime now{std::chrono::hours(1)};
  ReturnController controller{std::make_unique<FakeOutput>(device), [this](const QUuid &session, const QByteArray &bytes) {
                                QCOMPARE(bytes.size(), commandSize);
                                QCOMPARE(returnBodyLength(bytes), returnCommandBytes);
                                const auto command = decodeReturnCommand(QByteArrayView(bytes).sliced(returnPrefixBytes));
                                QVERIFY(command);
                                sent[session].append(*command);
                                leases[session].command(*command, now);
                              }};

  // Passes time with the mouse at one computer, returns what came out of the speakers.
  std::vector<float> pass(const QUuid &focus, std::chrono::milliseconds time)
  {
    std::vector<float> heard;
    for (auto left = time; left > 0ms; left -= 10ms) {
      controller.focus(focus, now);
      for (auto &[session, lease] : leases) {
        if (lease.active(now) && accepted)
          travelling[session].push_back(make(lease.generation(), numbers[session]++));
        for (auto &frames = travelling[session]; !stalled && accepted && !frames.empty(); frames.pop_front())
          accepted = controller.receive(session, encodeReturnFrame(frames.front()), now);
      }
      if (device->buffer) {
        std::vector<float> out(returnFrameValues);
        device->buffer->pull(out.data(), returnFrameSamples, returnNanoseconds(now));
        heard.insert(heard.end(), out.begin(), out.end());
      }
      now += 10ms;
    }
    return heard;
  }
  int count(const QUuid &session, ReturnMessage type)
  {
    return int(std::ranges::count_if(sent[session], [type](const auto &command) { return command.type == type; }));
  }
  bool accepted = true;
  bool stalled = false; // the network holds everything back
  std::map<QUuid, std::deque<ReturnFrame>> travelling;
  std::function<ReturnFrame(quint64, quint64)> make = [](quint64 generation, quint64 number) {
    return frame(generation, number);
  };
};
}

class AudioReturnTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  // Ten simulated minutes for each kind of network.
  void playoutCoversTheNetwork_data()
  {
    QTest::addColumn<double>("jitterMs");
    QTest::addColumn<double>("stallMs");
    QTest::addColumn<double>("stallEvery");
    QTest::addColumn<double>("ppm");
    QTest::addColumn<int>("seconds");
    QTest::addColumn<bool>("devicePause");
    QTest::addColumn<double>("spikeMs");
    QTest::newRow("wired") << 1. << 0. << 0. << 0. << 600 << false << 0.;
    QTest::newRow("wired, clocks 100 ppm apart") << 1. << 0. << 0. << 100. << 600 << false << 0.;
    QTest::newRow("jitter 0-80 ms, sender slower") << 80. << 0. << 0. << 100. << 600 << false << 0.;
    QTest::newRow("jitter 0-80 ms, sender faster") << 80. << 0. << 0. << -100. << 600 << false << 0.;
    QTest::newRow("300 ms stall twice a minute") << 5. << 300. << 30. << 50. << 600 << false << 0.;
    QTest::newRow("jitter and stalls") << 80. << 300. << 30. << 100. << 600 << false << 0.;
    QTest::newRow("output device reopened") << 5. << 0. << 0. << 50. << 300 << true << 0.;
    QTest::newRow("35 ms spike now and then") << 4. << 0. << 0. << 20. << 600 << false << 35.;
    QTest::newRow("60 ms spike now and then") << 4. << 0. << 0. << 20. << 600 << false << 60.;
  }
  void playoutCoversTheNetwork()
  {
    QFETCH(double, jitterMs);
    QFETCH(double, stallMs);
    QFETCH(double, stallEvery);
    QFETCH(double, ppm);
    QFETCH(int, seconds);
    QFETCH(bool, devicePause);
    QFETCH(double, spikeMs);
    struct Packet
    {
      qint64 arrival, capture;
      std::array<qint16, returnFrameValues> pcm;
    };
    ReturnPlayout play;
    std::mt19937 random(7);
    const auto jitter = [&] { return jitterMs * double(random()) / 4294967296.; };
    std::deque<Packet> network;
    const double tick = 1e7 / (1 + ppm * 1e-6); // the sender's 10 ms on the clock of the player
    const double w = 2 * 3.14159265358979 * returnToneHz / returnRate;
    double nextSend = 0, lastArrival = 0, worstStep = 0, before1 = 0, before2 = 0, highestLevel = 0, lastDepth = 0;
    quint64 number = 0, lateGaps = 0;
    std::vector<float> out(returnFrameValues);
    for (qint64 now = 0; now < qint64(seconds) * 1'000'000'000; now += 10'000'000) {
      while (nextSend <= double(now)) {
        double at = nextSend + 1e7 + jitter() * 1e6;
        if (stallMs > 0 && nextSend > 5e9) {
          const double phase = std::fmod(nextSend / 1e9, stallEvery) * 1000;
          if (phase < stallMs)
            at = std::max(at, nextSend + (stallMs - phase) * 1e6);
        }
        if (const double phase = std::fmod(nextSend / 1e6, 100000) - 20000; phase >= 0 && phase < spikeMs)
          at = std::max(at, nextSend + 1e7 + (spikeMs - phase) * 1e6);
        lastArrival = at = std::max(at, lastArrival);
        Packet packet{qint64(at), qint64(number) * 10'000'000, {}};
        for (int i = 0; i < returnFrameSamples; ++i)
          packet.pcm[2 * i] = packet.pcm[2 * i + 1] =
              qint16(std::lround(8192 * std::sin(w * double(number * returnFrameSamples + i))));
        network.push_back(packet);
        ++number;
        nextSend += tick;
      }
      while (!network.empty() && network.front().arrival <= now) {
        play.push(network.front().pcm.data(), returnFrameSamples, 1, network.front().capture, network.front().arrival);
        network.pop_front();
      }
      // For 300 ms nobody pulls: sound piles up and has to be skipped without a click.
      if (devicePause && now % 20'000'000'000 > 19'700'000'000)
        continue;
      const auto before = play.stats().underruns;
      play.pull(out.data(), returnFrameSamples, now);
      const auto &stats = play.stats();
      for (int i = 0; i < returnFrameSamples; ++i) {
        const double x = out[2 * i];
        worstStep = std::max(worstStep, std::abs(x - 2 * std::cos(w) * before1 + before2)); // zero for a pure tone
        before2 = before1;
        before1 = x;
      }
      if (now > 15'000'000'000) {
        if (stats.playing)
          highestLevel = std::max(highestLevel, stats.levelMs);
        lateGaps += stats.underruns != before;
      }
      lastDepth = stats.depthMs;
    }
    const auto &stats = play.stats();
    // No buffer covers a stall of 300 ms, so each may cost one gap, and so may the first spike beyond the starting
    // target. Nothing else may after the first 15 seconds.
    const quint64 allowed = stallMs > 0 ? quint64(seconds / stallEvery) - 1 : spikeMs > 40 ? 1 : 0;
    QVERIFY2(lateGaps <= allowed, qPrintable(QStringLiteral("%1 gaps").arg(lateGaps)));
    if (allowed == 0 && !devicePause)
      QCOMPARE(stats.underruns, quint64(0));
    const double limit = stallMs > 0 || spikeMs > 0 ? 0.07 : devicePause ? 0.1 : 0.01;
    QVERIFY2(worstStep < limit, qPrintable(QStringLiteral("step of %1").arg(worstStep)));
    QVERIFY2(highestLevel <= 201, qPrintable(QStringLiteral("%1 ms queued").arg(highestLevel)));
    QCOMPARE(stats.jumps > 0, devicePause);
    QVERIFY2(lastDepth < stats.targetMs + 15, qPrintable(QStringLiteral("%1 ms late").arg(lastDepth)));
  }

  // The buffer starts with 60 ms to keep the delay low. On a network that is worse than that it has to learn first, which
  // may cost a gap in the first seconds, but never later.
  void learnsABadNetworkWithinSeconds()
  {
    std::vector<float> out(returnFrameValues);
    for (const double jitterMs : {40., 80.}) {
      for (unsigned seed = 1; seed <= 40; ++seed) {
        ReturnPlayout play;
        std::mt19937 random(seed);
        std::deque<std::pair<qint64, quint64>> network;
        qint64 last = 0;
        quint64 early = 0;
        for (quint64 number = 0; number < 800; ++number) {
          const auto now = qint64(number) * 10'000'000;
          last = std::max(last, now + 10'000'000 + qint64(jitterMs * 1e6 * double(random()) / 4294967296.));
          network.emplace_back(last, number);
          while (!network.empty() && network.front().first <= now) {
            const auto next = frame(1, network.front().second);
            play.push(next.pcm.data(), returnFrameSamples, 1, next.captureNs, network.front().first);
            network.pop_front();
          }
          play.pull(out.data(), returnFrameSamples, now);
          if (number == 500)
            early = play.stats().underruns;
        }
        QCOMPARE(play.stats().underruns, early);
        QVERIFY(early <= (jitterMs > 40 ? 2 : 0));
        QVERIFY(play.stats().playing);
      }
    }
  }

  // One stall seen up close: the sound comes back, and the delay is where it was soon after.
  void delayReturnsAfterAStall()
  {
    ReturnBuffer buffer;
    buffer.select(1);
    std::vector<float> out(returnFrameValues);
    quint64 number = 0;
    qint64 now = 1'000'000'000'000;
    std::deque<quint64> held;
    const auto run = [&](int ticks, bool arriving) {
      for (int i = 0; i < ticks; ++i, now += 10'000'000) {
        held.push_back(number++);
        while (arriving && !held.empty()) {
          QVERIFY(buffer.offer(frame(1, held.front()), now));
          held.pop_front();
        }
        buffer.pull(out.data(), returnFrameSamples, now);
      }
    };
    run(1000, true);
    const auto before = buffer.stats();
    QVERIFY(before.playing);
    QCOMPARE(before.underruns, quint64(0));
    run(30, false);
    QVERIFY(!buffer.stats().playing);
    run(50, true);
    QVERIFY(buffer.stats().playing);
    QCOMPARE(buffer.stats().underruns, quint64(1));
    run(1000, true);
    QCOMPARE(buffer.stats().underruns, quint64(1));
    QVERIFY(std::abs(buffer.stats().depthMs - before.depthMs) < 15);
    QVERIFY(peak(out) > 0.2f);
  }

  void messagesHaveOneForm()
  {
    const auto start = encodeReturnCommand({ReturnMessage::Start, 0x0102030405060708});
    QCOMPARE(start, QByteArray::fromHex("0009" "01" "0102030405060708"));
    const auto body = start.sliced(returnPrefixBytes);
    QCOMPARE(decodeReturnCommand(body)->generation, quint64(0x0102030405060708));
    for (const auto &bad : {QByteArray(), body.chopped(1), body + 'x', QByteArray("\x03") + body.sliced(1),
                            QByteArray(1, '\0') + body.sliced(1), body.first(1) + QByteArray(8, '\0')})
      QVERIFY(!decodeReturnCommand(bad));

    const auto sound = frame(7, 3);
    const auto bytes = encodeReturnFrame(sound);
    QCOMPARE(bytes.size(), frameSize);
    QCOMPARE(returnBodyLength(bytes), returnFrameBytes);
    ReturnFrame decoded;
    const auto content = bytes.sliced(returnPrefixBytes);
    QVERIFY(decodeReturnFrame(content, decoded));
    QCOMPARE(decoded.generation, quint64(7));
    QCOMPARE(decoded.captureNs, sound.captureNs);
    QVERIFY(decoded.pcm == sound.pcm);
    // The samples are little endian on every system.
    QCOMPARE(qFromLittleEndian<qint16>(content.constData() + 17 + 2 * 100), sound.pcm[100]);
    auto noGeneration = content, negativeTime = content, wrongType = content;
    noGeneration.replace(1, 8, QByteArray(8, '\0'));
    negativeTime[9] = char(0x80);
    wrongType[0] = 1;
    for (const auto &bad : {QByteArray(), content.chopped(2), content + "xx", noGeneration, negativeTime, wrongType})
      QVERIFY(!decodeReturnFrame(bad, decoded));
  }

  void capturingNeedsRenewals()
  {
    ReturnLease lease;
    ReturnTime now;
    QVERIFY(!lease.active(now));
    lease.command({ReturnMessage::Start, 5}, now);
    QVERIFY(lease.active(now + 999ms));
    QVERIFY(!lease.active(now + 1s));
    for (int i = 0; i < 20; ++i)
      lease.command({ReturnMessage::Start, 5}, now += returnRenewEvery);
    QVERIFY(lease.active(now + 999ms));
    // It ran out because the network stood still, and goes on when the controller is heard again.
    now += 3s;
    QVERIFY(!lease.active(now));
    lease.command({ReturnMessage::Start, 5}, now);
    QVERIFY(lease.active(now));
    // Nothing brings back what was stopped, only a new start does.
    lease.command({ReturnMessage::Stop, 5}, now);
    QVERIFY(!lease.active(now));
    lease.command({ReturnMessage::Start, 5}, now);
    lease.command({ReturnMessage::Start, 4}, now);
    QVERIFY(!lease.active(now));
    lease.command({ReturnMessage::Start, 6}, now);
    QVERIFY(lease.active(now));
    lease.command({ReturnMessage::Stop, 5}, now);
    QVERIFY(lease.active(now));
    // The stop may overtake a start that was never sent.
    lease.command({ReturnMessage::Stop, 8}, now);
    lease.command({ReturnMessage::Start, 7}, now);
    QVERIFY(!lease.active(now));
  }

  void soundFollowsTheMouse()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.joined(ubuntu, room.now);
    QVERIFY(room.pass(nobody, 500ms).empty());
    QVERIFY(room.sent.empty());
    QCOMPARE(room.controller.output(), ReturnOutput::State::Idle);

    QVERIFY(peak(room.pass(mac, 500ms)) > 0.2f);
    QCOMPARE(room.controller.heard(), mac);
    QCOMPARE(room.sent[mac].first().generation, quint64(1));
    QVERIFY(room.sent[ubuntu].isEmpty());

    room.controller.focus(ubuntu, room.now);
    QVERIFY(room.controller.heard().isNull());
    QVERIFY(peak(room.pass(ubuntu, 500ms)) > 0.2f);
    QCOMPARE(room.controller.heard(), ubuntu);
    QCOMPARE(room.sent[mac].last().type, ReturnMessage::Stop);
    QCOMPARE(room.count(mac, ReturnMessage::Stop), 1);
    QCOMPARE(room.sent[ubuntu].first().generation, quint64(2));

    // At the controller itself: silence within 20 ms, and later the output device is given back.
    const auto after = room.pass(nobody, 190ms);
    QVERIFY(peak({after.begin(), after.begin() + 2 * returnFrameValues}) > 0);
    QCOMPARE(peak({after.begin() + 2 * returnFrameValues, after.end()}), 0.f);
    QVERIFY(room.controller.heard().isNull());
    QCOMPARE(room.count(ubuntu, ReturnMessage::Stop), 0);
    room.pass(nobody, 500ms);
    QCOMPARE(room.count(ubuntu, ReturnMessage::Stop), 1);
    QCOMPARE(room.controller.output(), ReturnOutput::State::Idle);
    QVERIFY(!room.controller.idle());

    // Every visit has a generation of its own.
    room.pass(mac, 100ms);
    QCOMPARE(room.sent[mac].last().generation, quint64(3));
    QVERIFY(room.accepted);
  }

  void oneDeviceIsHeardWhereverTheMouseIs()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.joined(ubuntu, room.now);
    room.controller.stick(mac);
    QVERIFY(peak(room.pass(nobody, 500ms)) > 0.2f);
    QCOMPARE(room.controller.heard(), mac);
    // The other one is never asked for its sound, so it keeps using its own speakers.
    room.pass(ubuntu, 2s);
    room.pass(mac, 500ms);
    room.pass(nobody, 2s);
    QCOMPARE(room.controller.heard(), mac);
    QVERIFY(room.sent[ubuntu].isEmpty());
    QCOMPARE(room.count(mac, ReturnMessage::Stop), 0);
    QCOMPARE(room.sent[mac].last().generation, quint64(1));
    QCOMPARE(room.device->starts, 1);

    // Another choice replaces it, and without one the sound follows the mouse again.
    room.controller.stick(ubuntu);
    room.pass(mac, 500ms);
    QCOMPARE(room.controller.heard(), ubuntu);
    QCOMPARE(room.count(mac, ReturnMessage::Stop), 1);
    room.controller.stick({});
    room.pass(mac, 500ms);
    QCOMPARE(room.controller.heard(), mac);
    QCOMPARE(room.count(ubuntu, ReturnMessage::Stop), 1);
    room.pass(nobody, 500ms);
    QVERIFY(room.controller.heard().isNull());
    QCOMPARE(room.controller.output(), ReturnOutput::State::Idle);
    QVERIFY(room.accepted);
  }

  void soundFollowsTheMouseWhileTheChosenDeviceIsAway()
  {
    Room room;
    room.controller.stick(mac);
    room.controller.joined(ubuntu, room.now);
    room.pass(ubuntu, 500ms);
    QCOMPARE(room.controller.heard(), ubuntu);
    room.controller.joined(mac, room.now);
    room.pass(ubuntu, 500ms);
    QCOMPARE(room.controller.heard(), mac);
    room.controller.departed(mac);
    room.leases.erase(mac);
    room.travelling.erase(mac);
    room.pass(ubuntu, 500ms);
    QCOMPARE(room.controller.heard(), ubuntu);
    QVERIFY(room.accepted);
  }

  void fadesWithoutAStep()
  {
    Room room;
    room.controller.joined(mac, room.now);
    auto heard = room.pass(mac, 1s);
    const auto rest = room.pass(nobody, 100ms);
    heard.insert(heard.end(), rest.begin(), rest.end());
    float step = 0;
    for (std::size_t i = 2; i < heard.size(); ++i)
      step = std::max(step, std::abs(heard[i] - heard[i - 2]));
    // Between two samples the tone itself moves by 0.033 at most.
    QVERIFY2(step < 0.045f, qPrintable(QString::number(step)));
    QCOMPARE(heard.back(), 0.f);
  }

  void aShortDetourDoesNotStopTheDevice()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.pass(mac, 500ms);
    for (int i = 0; i < 5; ++i) {
      room.pass(nobody, 190ms);
      room.pass(mac, 300ms);
      QCOMPARE(room.controller.heard(), mac);
    }
    QCOMPARE(room.count(mac, ReturnMessage::Stop), 0);
    QCOMPARE(room.sent[mac].last().generation, quint64(1));
    QCOMPARE(room.device->starts, 1);
    room.pass(nobody, 220ms);
    QCOMPARE(room.count(mac, ReturnMessage::Stop), 1);
    // Nothing more is sent to a device that was stopped.
    const auto messages = room.sent[mac].size();
    room.pass(nobody, 3s);
    QCOMPARE(room.sent[mac].size(), messages);
  }

  // Also when the mouse was at another device that is heard: what follows is silence as long as the detour, not longer.
  void theSoundIsBackAtOnceAfterAShortDetour()
  {
    for (const auto &elsewhere : {nobody, ubuntu}) {
      Room room;
      room.controller.joined(mac, room.now);
      room.controller.joined(ubuntu, room.now);
      room.pass(mac, 1s);
      for (const auto away : {10ms, 80ms, 190ms}) {
        room.pass(elsewhere, away);
        const auto back = room.pass(mac, 20ms);
        QVERIFY2(peak({back.begin() + returnFrameValues, back.end()}) > 0.2f, qPrintable(QString::number(away.count())));
        // The delay is what it was, and nothing runs dry afterwards.
        room.pass(mac, 1s);
        QCOMPARE(room.controller.stats().underruns, quint64(0));
        QCOMPARE(room.controller.stats().jumps, quint64(0));
        QVERIFY(std::abs(room.controller.stats().depthMs - room.controller.stats().targetMs) < 15);
      }
      QCOMPARE(room.count(mac, ReturnMessage::Stop), 0);
      // After a real stop nothing old is left.
      room.pass(nobody, 1s);
      room.leases.clear();
      room.controller.focus(mac, room.now);
      room.leases.clear();
      QCOMPARE(peak(room.pass(mac, 100ms)), 0.f);
    }
  }

  // The sound only ever goes forward, also when the network holds frames back while the mouse goes and comes.
  void nothingIsHeardTwiceAfterAShortDetour()
  {
    for (const auto &elsewhere : {nobody, ubuntu}) {
      for (const auto away : {0ms, 10ms, 50ms, 120ms}) {
        for (auto late = 0ms; late <= 80ms; late += 10ms) {
          Room room;
          // The value of a sample says when it was captured.
          room.make = [](quint64 generation, quint64 number) {
            auto result = frame(generation, number);
            for (int i = 0; i < returnFrameValues; ++i)
              result.pcm[i] = qint16(2000 + (number * returnFrameSamples + quint64(i / 2)) / 8);
            return result;
          };
          room.controller.joined(mac, room.now);
          room.controller.joined(ubuntu, room.now);
          room.pass(mac, 500ms);
          // The buffer learns what this network does.
          room.stalled = true;
          room.pass(mac, 80ms);
          room.stalled = false;
          room.pass(mac, 1s);
          room.stalled = late > 0ms;
          const auto before = room.pass(mac, std::max(late, 10ms));
          const auto starts = room.controller.stats().starts;
          QCOMPARE(room.controller.stats().underruns, quint64(1));
          if (away == 0ms) // gone and back before the output asks again
            room.controller.focus(elsewhere, room.now);
          room.pass(elsewhere, away);
          auto after = room.pass(mac, 10ms);
          const auto name = QStringLiteral("away %1 ms, frames %2 ms late").arg(away.count()).arg(late.count());
          // What has not been heard yet is there at once. With more held back the buffer is about to run dry anyway.
          if (late <= 70ms)
            QVERIFY2(room.controller.stats().starts > starts, qPrintable(name));
          room.stalled = false;
          const auto rest = room.pass(mac, 500ms);
          after.insert(after.end(), rest.begin(), rest.end());
          QVERIFY2(peak(rest) > 0.2f, qPrintable(name));
          // Behind the fade in, nothing is from before what had been heard.
          const float heard = peak(before);
          const auto first = std::ranges::find_if(after, [heard](float value) { return value >= heard; });
          QVERIFY2(first != after.end(), qPrintable(name));
          int full = 0;
          for (auto i = after.begin(); i != first; ++i)
            full += *i > 0.9f * heard;
          QVERIFY2(full < 2 * 120, qPrintable(QStringLiteral("%1: %2 samples again").arg(name).arg(full / 2)));
        }
      }
    }
  }

  void startsAreRepeatedWellWithinTheLease()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.pass(mac, 10s);
    QCOMPARE(room.count(mac, ReturnMessage::Start), 40);
    // Also while the mouse is only away for a moment.
    QVERIFY(room.leases[mac].active(room.now + 700ms));
  }

  void onlyTheFocusedDeviceIsHeard()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.joined(ubuntu, room.now);
    // Has been asked for sound before and just keeps sending while the mouse is elsewhere.
    room.pass(ubuntu, 300ms);
    room.pass(nobody, 1s);
    room.leases.clear();
    for (int i = 0; i < 200; ++i) {
      QVERIFY(room.controller.receive(ubuntu, encodeReturnFrame(frame(1, i)), room.now));
      QCOMPARE(peak(room.pass(nobody, 10ms)), 0.f);
    }
    // Now the mouse is at another device that stays silent.
    room.controller.focus(mac, room.now);
    room.leases.clear();
    for (int i = 200; i < 280; ++i) {
      QVERIFY(room.controller.receive(ubuntu, encodeReturnFrame(frame(1, i)), room.now));
      room.leases.clear();
      room.controller.focus(mac, room.now);
      std::vector<float> out(returnFrameValues);
      room.device->buffer->pull(out.data(), returnFrameSamples, returnNanoseconds(room.now));
      QCOMPARE(peak(out), 0.f);
      room.now += 10ms;
    }
    QVERIFY(room.controller.heard().isNull());
    // Sending on for seconds after the stop ends the connection.
    bool open = true;
    for (int i = 280; i < 320 && open; ++i) {
      open = room.controller.receive(ubuntu, encodeReturnFrame(frame(1, i)), room.now);
      room.now += 10ms;
    }
    QVERIFY(!open);
  }

  void aDeviceCannotSpeakForAnother()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.joined(ubuntu, room.now);
    // Over to the second device and back at once: the first one goes on with its older generation.
    room.pass(mac, 100ms);
    room.pass(ubuntu, 50ms);
    room.controller.focus(mac, room.now);
    QCOMPARE(room.sent[mac].last().generation, quint64(1));
    QCOMPARE(room.sent[ubuntu].last().generation, quint64(2));
    for (int i = 0; i < 100; ++i) {
      QVERIFY(room.controller.receive(ubuntu, encodeReturnFrame(frame(1, i)), room.now));
      room.controller.focus(mac, room.now);
      std::vector<float> out(returnFrameValues);
      room.device->buffer->pull(out.data(), returnFrameSamples, returnNanoseconds(room.now));
      // At first the sound of the first device goes on from what had arrived.
      if (i > 10)
        QCOMPARE(peak(out), 0.f);
      room.now += 10ms;
    }
  }

  void anOldGenerationIsNotPlayed()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.pass(mac, 200ms);
    room.pass(nobody, 1s);
    room.controller.focus(mac, room.now);
    const auto current = room.sent[mac].last().generation;
    QCOMPARE(current, quint64(2));
    for (int i = 0; i < 100; ++i) {
      QVERIFY(room.controller.receive(mac, encodeReturnFrame(frame(1, i)), room.now));
      std::vector<float> out(returnFrameValues);
      room.device->buffer->pull(out.data(), returnFrameSamples, returnNanoseconds(room.now));
      QCOMPARE(peak(out), 0.f);
      room.now += 10ms;
    }
    // One that was never asked for ends the connection.
    QVERIFY(!room.controller.receive(mac, encodeReturnFrame(frame(3, 0)), room.now));
  }

  void soundNobodyAskedForEndsTheConnection()
  {
    Room room;
    room.controller.joined(mac, room.now);
    QVERIFY(!room.controller.receive(mac, encodeReturnFrame(frame(1, 0)), room.now));
  }

  void anEndedSessionIsSilent()
  {
    Room room;
    // Never authorized: there is no such session.
    QVERIFY(!room.controller.receive(mac, encodeReturnFrame(frame(1, 0)), room.now));
    QVERIFY(room.pass(mac, 100ms).empty());
    QVERIFY(room.sent.empty());

    room.controller.joined(mac, room.now);
    QVERIFY(peak(room.pass(mac, 500ms)) > 0.2f);
    room.controller.departed(mac);
    QVERIFY(!room.controller.receive(mac, encodeReturnFrame(frame(1, 100)), room.now));
    room.leases.clear();
    const auto after = room.pass(mac, 100ms);
    QCOMPARE(peak({after.begin() + 2 * returnFrameValues, after.end()}), 0.f);
    room.pass(mac, 200ms);
    QVERIFY(room.controller.idle());
    // The same device with its next input session starts over.
    room.controller.joined(ubuntu, room.now);
    QVERIFY(peak(room.pass(ubuntu, 500ms)) > 0.2f);
    QCOMPARE(room.sent[ubuntu].first().generation, quint64(2));
  }

  void malformedMessagesEndTheConnection_data()
  {
    QTest::addColumn<QByteArray>("bytes");
    const auto good = encodeReturnFrame(frame(1, 0));
    const auto length = [](quint16 value) {
      QByteArray bytes(2, 0);
      qToBigEndian(value, bytes.data());
      return bytes;
    };
    QTest::newRow("empty") << length(0);
    QTest::newRow("too long") << length(quint16(returnFrameBytes + 1));
    QTest::newRow("longest") << length(0xffff);
    QTest::newRow("too short") << length(quint16(returnFrameBytes - 1));
    QTest::newRow("a command") << encodeReturnCommand({ReturnMessage::Start, 1});
    auto type = good;
    type[2] = 9;
    QTest::newRow("unknown type") << type;
    auto generation = good;
    generation.replace(3, 8, QByteArray(8, '\0'));
    QTest::newRow("no generation") << generation;
    auto time = good;
    time.replace(11, 8, QByteArray(8, char(0xff)));
    QTest::newRow("impossible time") << time;
    QTest::newRow("second message") << good + length(3);
  }
  void malformedMessagesEndTheConnection()
  {
    QFETCH(QByteArray, bytes);
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.focus(mac, room.now);
    QVERIFY(!room.controller.receive(mac, bytes, room.now));
  }

  void messagesMayArriveInPieces()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.focus(mac, room.now);
    QByteArray stream;
    for (int i = 0; i < 20; ++i)
      stream += encodeReturnFrame(frame(1, i));
    for (qsizetype at = 0, size = 1; at < stream.size(); at += size, size = size * 3 % 5003 + 1)
      QVERIFY(room.controller.receive(mac, stream.sliced(at, std::min(size, stream.size() - at)), room.now));
    std::vector<float> out(10 * returnFrameValues);
    room.device->buffer->pull(out.data(), 10 * returnFrameSamples, returnNanoseconds(room.now));
    QVERIFY(peak(out) > 0.2f);
  }

  void aFloodEndsTheConnection()
  {
    Room room;
    room.controller.joined(mac, room.now);
    room.controller.focus(mac, room.now);
    // What a stalled network delivers at once is fine, and so is real time after it.
    int number = 0;
    for (; number < 150; ++number)
      QVERIFY(room.controller.receive(mac, encodeReturnFrame(frame(1, number)), room.now));
    for (; number < 1000; ++number, room.now += 10ms)
      QVERIFY(room.controller.receive(mac, encodeReturnFrame(frame(1, number)), room.now));
    // Twice as fast as sound is made is not.
    bool open = true;
    int more = 0;
    for (; more < 2000 && open; ++more, room.now += 5ms)
      open = room.controller.receive(mac, encodeReturnFrame(frame(1, number++)), room.now);
    QVERIFY(!open);
    QVERIFY(more < 700);
  }

  void aMissingOutputDeviceKeepsNothingOld()
  {
    ReturnBuffer buffer;
    buffer.select(1);
    qint64 now = 1'000'000'000'000;
    for (int i = 0; i < 1000; ++i, now += 10'000'000)
      QVERIFY(buffer.offer(frame(1, i), now));
    std::vector<float> out(returnFrameValues);
    for (int i = 1000; i < 1300; ++i, now += 10'000'000) {
      QVERIFY(buffer.offer(frame(1, i), now));
      buffer.pull(out.data(), returnFrameSamples, now);
    }
    QVERIFY(buffer.stats().playing);
    QVERIFY(buffer.stats().levelMs < 201);
    QVERIFY(!buffer.offer(frame(2, 0), now));
    buffer.select(0);
    QVERIFY(!buffer.offer(frame(1, 1300), now));
    QVERIFY(!buffer.offer(frame(0, 1300), now));
  }

  // Both ends with their threads: the tone goes in on one side and comes out on the other.
  void theToneArrives()
  {
    struct Sink final : ReturnCaptureSink
    {
      void captured(const qint16 *pcm, qint64 captureNs) noexcept override
      {
        std::lock_guard guard(lock);
        ReturnFrame frame;
        frame.generation = generation;
        frame.captureNs = captureNs;
        std::copy_n(pcm, returnFrameValues, frame.pcm.data());
        stream += encodeReturnFrame(frame);
      }
      std::mutex lock;
      QByteArray stream;
      quint64 generation = 0;
    } sink;
    const auto capture = makeSyntheticReturnCapture();
    std::mutex lock;
    std::vector<float> heard;
    ReturnController controller(makeSilentReturnOutput([&](const float *samples, int count) {
                                  std::lock_guard guard(lock);
                                  heard.insert(heard.end(), samples, samples + 2 * count);
                                }),
                                [&](const QUuid &, const QByteArray &bytes) {
                                  const auto command = decodeReturnCommand(QByteArrayView(bytes).sliced(returnPrefixBytes));
                                  if (command->type == ReturnMessage::Stop) {
                                    capture->stop();
                                  } else {
                                    std::lock_guard guard(sink.lock);
                                    sink.generation = command->generation;
                                    capture->start(sink);
                                  }
                                });
    const auto run = [&](const QUuid &focus, std::chrono::milliseconds time) {
      for (const auto end = std::chrono::steady_clock::now() + time; std::chrono::steady_clock::now() < end;) {
        const auto now = std::chrono::steady_clock::now();
        controller.focus(focus, now);
        QByteArray bytes;
        {
          std::lock_guard guard(sink.lock);
          bytes = std::exchange(sink.stream, {});
        }
        QVERIFY(controller.receive(mac, bytes, now));
        std::this_thread::sleep_for(5ms);
      }
    };
    controller.joined(mac, std::chrono::steady_clock::now());
    QVERIFY(capture->idle());
    run(mac, 1500ms);
    QCOMPARE(controller.heard(), mac);
    QCOMPARE(controller.output(), ReturnOutput::State::Playing);
    {
      std::lock_guard guard(lock);
      int crossings = 0;
      const auto second = heard.end() - 2 * returnRate / 2;
      for (auto i = second; i < heard.end() - 2; i += 2)
        crossings += i[0] < 0 && i[2] >= 0;
      QVERIFY2(std::abs(crossings - 498) <= 6, qPrintable(QString::number(crossings)));
      QVERIFY(peak({second, heard.end()}) < 0.26f);
    }
    run(nobody, 600ms);
    QVERIFY(controller.heard().isNull());
    QTRY_VERIFY(capture->idle());
    QTRY_COMPARE(controller.output(), ReturnOutput::State::Idle);
    std::lock_guard guard(lock);
    QCOMPARE(peak({heard.end() - returnFrameValues, heard.end()}), 0.f);
  }

  void testsCanReplaceBothEnds()
  {
    qputenv(returnSyntheticVariable, "1");
    QVERIFY(makeReturnCapture());
    QVERIFY(makeReturnOutput());
    qunsetenv(returnSyntheticVariable);
  }
};

QTEST_GUILESS_MAIN(AudioReturnTests)
#include "return_test.moc"
