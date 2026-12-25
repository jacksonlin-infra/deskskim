// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "route.h"
#include "output.h"
#include "pcm.h"
#include "pipewire_tools.h"
#include "wire.h"
#include "net/AudioReceiverAvailability.h"

#include <QtTest>
#include <QTemporaryDir>

using namespace deskskim;
using namespace std::chrono_literals;

namespace {
const QUuid mac("{00000000-0000-0000-0000-000000000001}");
const QUuid omarchy("{00000000-0000-0000-0000-000000000002}");
const AudioTime start;
using Command = AudioRouteCommand::Type;

AudioSelection follow(const QUuid &peer)
{
  return {true, AudioMode::FollowFocus, {peer, true, true}, {}};
}

#ifdef Q_OS_UNIX
// Stand-ins for the tools of PipeWire. The old ones refuse the options that are not known there.
class PipeWireTools
{
public:
  explicit PipeWireTools(bool old, const char *beforeAnswer = "")
  {
    const auto refuse = old ? QByteArray("for a; do case $a in --raw|--channel-map) exit 1;; esac; done\n") : QByteArray();
    write("pw-cat", "[ \"$2\" = --version ] && { " + QByteArray(beforeAnswer) + " :; }\n" + refuse +
                    "[ \"$2\" = --version ] && exit 0\nprintf '%s\\n' \"$@\" > \"$here/arguments\"\nexec cat > \"$here/sound\"\n");
    write("pw-loopback", refuse + "printf '%s\\n' \"$@\" > \"$here/loopback\"\nexec sleep 20\n");
  }

  QString program() const { return folder.filePath("pw-cat"); }

  QByteArray read(const char *name) const
  {
    QFile file(folder.filePath(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  }

  QTemporaryDir folder;

private:
  void write(const char *name, const QByteArray &script)
  {
    QFile file(folder.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\nhere=${0%/*}\n" + script);
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
  }
};
#endif
}

class AudioRouteTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void pipeWireToolsGetOptionsThatTheyKnow()
  {
    const auto current = pipeWirePlaybackArguments("deskskim-output", true);
    const auto old = pipeWirePlaybackArguments("deskskim-output", false);
    QCOMPARE(current.count("--raw"), 1);
    QCOMPARE(old, QStringList(current).filter(QRegularExpression("^(?!--raw$)")));
    for (const auto &arguments : {current, old}) {
      QCOMPARE(arguments.value(arguments.indexOf("--target") + 1), QString("deskskim-output"));
      QCOMPARE(arguments.last(), QString("-"));
    }
    const auto loopback = pipeWireLoopbackArguments("in", "out");
    QCOMPARE(loopback.value(loopback.indexOf("-m") + 1), QString("[ MONO ]"));
    QVERIFY(!loopback.contains("--channel-map"));
  }

#ifdef Q_OS_UNIX
  void pipeWireRawOptionIsAskedFromTheProgram()
  {
    const auto needed = [](const QString &program, int wait = 5000) {
      PipeWireRawOption option;
      option.check(program);
      option.wait(wait);
      return option.needed();
    };
    QVERIFY(needed(PipeWireTools(false).program()));
    QVERIFY(!needed(PipeWireTools(true).program()));
    // Without an answer nothing changes: too slow, crashed, not there.
    QVERIFY(needed(PipeWireTools(true, "exec sleep 20;").program(), 50));
    QVERIFY(needed(PipeWireTools(true, "kill -9 $$;").program()));
    QVERIFY(needed(QStringLiteral("/nonexistent/pw-cat")));
  }
#endif

#ifdef Q_OS_LINUX
  void pipeWireOutputPlaysWithOldAndNewTools_data()
  {
    QTest::addColumn<bool>("old");
    QTest::addColumn<QByteArray>("beforeAnswer");
    QTest::newRow("current") << false << QByteArray();
    QTest::newRow("old") << true << QByteArray();
    QTest::newRow("current, never answers") << false << QByteArray("exec sleep 20;");
    QTest::newRow("old, answers late") << true << QByteArray("sleep 0.4;");
  }

  void pipeWireOutputPlaysWithOldAndNewTools()
  {
    QFETCH(bool, old);
    QFETCH(QByteArray, beforeAnswer);
    int argc = 1;
    char name[] = "test", *argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    const PipeWireTools tools(old, beforeAnswer.constData());
    const auto path = qgetenv("PATH");
    const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
    qputenv("PATH", tools.folder.path().toLocal8Bit() + ':' + path);

    QElapsedTimer elapsed;
    elapsed.start();
    const auto output = makeAudioOutput("deskskim-native-microphone");
    QVERIFY(output);
    std::optional<bool> ready;
    output->start([&](bool result) { ready = result; });
    QTRY_VERIFY(ready);
    QVERIFY(*ready);
    QVERIFY2(elapsed.elapsed() < 800, qPrintable(QString::number(elapsed.elapsed())));

    AudioFrame frame{};
    frame.samples = QByteArray(2 * pcmMinSamples, 'x');
    QTRY_VERIFY_WITH_TIMEOUT((output->extend(std::chrono::steady_clock::now() + 500ms),
                              output->write(frame, std::chrono::steady_clock::now()),
                              tools.read("sound").startsWith(frame.samples)), 5000);
    QCOMPARE(tools.read("arguments").contains("--raw\n"), !old);
    QTRY_VERIFY(tools.read("loopback").contains("-m\n[ MONO ]\n"));
  }
#endif

  void receivingVolumeScalesAndBendsLoudPeaks()
  {
    const auto pcm = [](std::initializer_list<qint16> values) {
      QByteArray bytes;
      for (const auto value : values) {
        char sample[2];
        qToLittleEndian(value, sample);
        bytes.append(sample, 2);
      }
      return bytes;
    };
    const auto sample = [](const QByteArray &bytes, int index) { return qFromLittleEndian<qint16>(bytes.constData() + 2 * index); };
    const auto source = pcm({0, 1000, -1000, 16000, -16000, 30000, -32768});

    auto unchanged = source;
    applyAudioVolume(unchanged, 100);
    QCOMPARE(unchanged, source);

    auto muted = source;
    applyAudioVolume(muted, 0);
    QCOMPARE(muted, QByteArray(source.size(), '\0'));

    auto half = source;
    applyAudioVolume(half, 50);
    QCOMPARE(sample(half, 1), qint16(500));
    QCOMPARE(sample(half, 2), qint16(-500));
    QCOMPARE(sample(half, 5), qint16(15000));

    auto doubled = source;
    applyAudioVolume(doubled, audioMaxVolume);
    // Quiet speech is doubled exactly; loud peaks stay below full scale and keep their order and sign.
    QCOMPARE(sample(doubled, 1), qint16(2000));
    QCOMPARE(sample(doubled, 2), qint16(-2000));
    QVERIFY(sample(doubled, 3) > 26000 && sample(doubled, 3) < sample(doubled, 5));
    QVERIFY(sample(doubled, 5) <= 31786);
    QVERIFY(sample(doubled, 6) < -26000 && sample(doubled, 6) >= -31786);
    QCOMPARE(sample(doubled, 4), qint16(-sample(doubled, 3)));

    auto tooLoud = source;
    applyAudioVolume(tooLoud, 1000);
    QCOMPARE(tooLoud, doubled);
  }

  void levelFollowsPeakLoudness()
  {
    QByteArray samples(2 * pcmMinSamples, '\0');
    QCOMPARE(audioLevel(samples), 0);
    const auto peak = [&samples](qint16 value) {
      qToLittleEndian(value, samples.data() + samples.size() / 2);
      return audioLevel(samples);
    };
    QCOMPARE(peak(30), 0);
    QCOMPARE(peak(-32768), 100);
    QCOMPARE(peak(32767), 100);
    const auto quiet = peak(330), speech = peak(3300), loud = peak(16400);
    QVERIFY(quiet > 0 && quiet < speech && speech < loud && loud < 100);
    QCOMPARE(speech, 67);
  }

  void suspendedReceiverRequiresFreshGrantAfterRetry()
  {
    AudioSender sender;
    AudioReceiverAvailability availability;
    const auto initial = sender.select(follow(mac), start).front().route;
    QVERIFY(sender.ready({initial, 1}, start));

    availability.suspend(start + 10ms);
    QVERIFY(!availability.canPrepare(start + 500ms));
    const auto stop = sender.select({}, start + 10ms);
    QCOMPARE(stop.size(), 1u);
    QCOMPARE(stop.front().type, Command::Stop);
    QVERIFY(sender.stopped(initial, start + 20ms).empty());
    QVERIFY(!sender.ready({initial, 2}, start + 30ms));
    QVERIFY(sender.packet(start + 30ms).isEmpty());

    const auto retry = start + 1010ms;
    QVERIFY(availability.canPrepare(retry));
    QVERIFY(availability.suspended());
    const auto next = sender.select(follow(mac), retry).front().route;
    QVERIFY(next.generation > initial.generation);
    QVERIFY(sender.packet(retry).isEmpty());
    QVERIFY(sender.ready({next, 1}, retry));
    availability.ready();
    QVERIFY(!availability.suspended());
  }

  void syntheticFramesKeepTheirCadenceWithCoarseWakeups()
  {
    AudioSender sender;
    const auto route = sender.select(follow(mac), start).front().route;
    QVERIFY(sender.ready({route, 1}, start));
    quint64 sampleIndex = 0;
    sender.captureSynthetic(sampleIndex, start);
    sender.captureSynthetic(sampleIndex, start + 16ms);
    sender.captureSynthetic(sampleIndex, start + 32ms);
    QCOMPARE(sampleIndex, quint64{4 * pcmMinSamples});
    for (const auto captureMicros : {0u, 10000u, 20000u, 30000u}) {
      const auto frame = decodeAudioFrame(sender.packet(start + 32ms));
      QVERIFY(frame);
      QCOMPARE(frame->captureMicros, quint64{captureMicros});
    }
    QVERIFY(sender.packet(start + 32ms).isEmpty());
    sender.captureSynthetic(sampleIndex, start + 300ms);
    QCOMPARE(sampleIndex, quint64{5 * pcmMinSamples});
  }

  void separatesControlAndMediaCredentialsAndFrames()
  {
    const QByteArray association(32, 'a');
    const auto control = audioAssociation(AudioStream::Control, association);
    const auto media = audioAssociation(AudioStream::Media, association);
    QCOMPARE(control.size(), 32);
    QCOMPARE(media.size(), 32);
    QVERIFY(control != media);
    QVERIFY(control != association);
    QVERIFY(audioAssociation(AudioStream::Media, "truncated").isEmpty());

    const AudioGrant ready{{mac, 1}, 2};
    const auto reply = encodeAudioControl({AudioMessage::Ready, ready});
    QCOMPARE(reply.size(), audioControlBytes);
    const auto result = decodeAudioControl(reply);
    QVERIFY(result && result->grant == ready && result->type == AudioMessage::Ready);
    QVERIFY(!decodeAudioControl(QByteArrayView(reply).first(audioControlBytes - 1)));
    QVERIFY(encodeAudioControl({AudioMessage::Stop, ready}).isEmpty());
    QVERIFY(encodeAudioControl({AudioMessage::Suspended, ready}).isEmpty());
    const auto suspended = decodeAudioControl(encodeAudioControl({AudioMessage::Suspended, {ready.route, 0}}));
    QVERIFY(suspended.has_value());
    QVERIFY(suspended->type == AudioMessage::Suspended);
    QVERIFY(suspended->grant.route == ready.route);

    quint64 index = 0;
    const auto pcm = syntheticAudioFrame(index);
    QCOMPARE(pcm.size(), pcmMinSamples * 2);
    const auto packet = encodeAudioFrame({ready, 5, 10, pcm});
    const auto framed = frameAudioPacket(packet);
    QCOMPARE(audioPacketLength(QByteArrayView(framed).first(audioMediaPrefix)), packet.size());
    QVERIFY(!audioPacketLength(QByteArray::fromHex("ffff")));
    QCOMPARE(framed.sliced(audioMediaPrefix), packet);
  }

  void stopsOldFocusBeforePreparingTheNext()
  {
    AudioRouter sender;
    AudioInputLease oldInput(mac), nextInput(omarchy);
    oldInput.setAuthorized(true);
    nextInput.setAuthorized(true);

    const auto first = sender.select(follow(mac), start);
    QCOMPARE(first.size(), 1);
    QCOMPARE(first.front().type, Command::Prepare);
    const auto oldRoute = first.front().route;
    QVERIFY(!sender.sendGrant(start));
    const auto oldGrant = oldInput.prepare(oldRoute, start + 1ms);
    QVERIFY(oldGrant && sender.ready(*oldGrant, start + 2ms));
    QCOMPARE(sender.sendGrant(start + 3ms), oldGrant);
    QVERIFY(oldInput.acceptFrame(*oldGrant, 0, start + 3ms));
    QVERIFY(!nextInput.acceptFrame(*oldGrant, 0, start + 3ms));

    const auto switchCommands = sender.select(follow(omarchy), start + 10ms);
    QCOMPARE(switchCommands.size(), 1);
    QCOMPARE(switchCommands.front().type, Command::Stop);
    QVERIFY(switchCommands.front().route == oldRoute);
    QVERIFY(!sender.sendGrant(start + 10ms));
    QVERIFY(sender.tick(start + 11ms).empty());
    QVERIFY(sender.stopped({omarchy, oldRoute.generation}, start + 12ms).empty());

    QVERIFY(oldInput.stop(oldRoute));
    QVERIFY(!oldInput.mayRender(*oldGrant, start + 13ms));
    QVERIFY(!oldInput.acceptFrame(*oldGrant, 1, start + 13ms));
    const auto next = sender.stopped(oldRoute, start + 14ms);
    QCOMPARE(next.size(), 1);
    QCOMPARE(next.front().type, Command::Prepare);
    QCOMPARE(next.front().route.recipient, omarchy);
    QVERIFY(next.front().route.generation > oldRoute.generation);
    QVERIFY(!sender.ready(*oldGrant, start + 14ms));
    const auto nextGrant = nextInput.prepare(next.front().route, start + 15ms);
    QVERIFY(nextGrant && sender.ready(*nextGrant, start + 16ms));
    QVERIFY(nextInput.acceptFrame(*nextGrant, 0, start + 17ms));
    QVERIFY(!oldInput.acceptFrame(*nextGrant, 0, start + 17ms));
  }

  void missingStopAcknowledgementWaitsForTheReceiverFence()
  {
    AudioRouter sender;
    AudioInputLease oldInput(mac);
    oldInput.setAuthorized(true);
    const auto first = sender.select(follow(mac), start);
    QCOMPARE(first.size(), 1);
    const auto grant = oldInput.prepare(first.front().route, start + 40ms);
    QVERIFY(grant && sender.ready(*grant, start + 50ms));
    QVERIFY(oldInput.acceptFrame(*grant, 100, start + 60ms));
    const auto stopped = sender.select(follow(omarchy), start + 100ms);
    QCOMPARE(stopped.size(), 1);
    QCOMPARE(stopped.front().type, Command::Stop);
    QVERIFY(!sender.sendGrant(start + 100ms));
    QVERIFY(!sender.ready(*grant, start + 125ms));
    QVERIFY(oldInput.mayRender(*grant, start + 539ms));
    QVERIFY(!oldInput.mayRender(*grant, start + 540ms));
    QVERIFY(sender.tick(start + 549ms).empty());
    const auto commands = sender.tick(start + 550ms);
    QCOMPARE(commands.size(), 1);
    QCOMPARE(commands.front().type, Command::Prepare);
    QCOMPARE(commands.front().route.recipient, omarchy);
    QVERIFY(!sender.sendGrant(start + 551ms));
  }

  void fixedTargetPauseAndRevocation()
  {
    AudioRouter sender;
    auto selection = follow(mac);
    selection.mode = AudioMode::Fixed;
    selection.fixed = {omarchy, true, true};
    AudioInputLease input(omarchy);
    QVERIFY(!input.prepare({omarchy, 1}, start));
    input.setAuthorized(true);

    const auto commands = sender.select(selection, start);
    QCOMPARE(commands.size(), 1);
    QCOMPARE(commands.front().route.recipient, omarchy);
    const auto grant = input.prepare(commands.front().route, start + 1ms);
    QVERIFY(grant && sender.ready(*grant, start + 2ms));
    QVERIFY(input.acceptFrame(*grant, 0, start + 3ms));
    selection.focus = {};
    QVERIFY(sender.select(selection, start + 4ms).empty());
    QCOMPARE(sender.sendGrant(start + 4ms), grant);

    input.setAuthorized(false);
    selection.fixed.authorized = false;
    const auto revoke = sender.select(selection, start + 6ms);
    QCOMPARE(revoke.size(), 1);
    QCOMPARE(revoke.front().type, Command::Stop);
    QVERIFY(!input.mayRender(*grant, start + 6ms));
    QVERIFY(!sender.sendGrant(start + 6ms));
    QVERIFY(!input.acceptFrame(*grant, 1, start + 7ms));
    QVERIFY(!input.prepare(grant->route, start + 7ms));
    QVERIFY(sender.tick(start + 502ms).empty());

    selection.fixed.authorized = true;
    selection.mode = AudioMode::Paused;
    QVERIFY(sender.select(selection, start + 600ms).empty());
    selection.mode = AudioMode::Fixed;
    selection.captureEnabled = false;
    QVERIFY(sender.select(selection, start + 601ms).empty());
    selection.captureEnabled = true;
    selection.fixed.online = false;
    QVERIFY(sender.select(selection, start + 602ms).empty());
  }

  void renewsWithoutAcceptingReplayOrLateFrames()
  {
    AudioRouter sender;
    AudioInputLease input(mac);
    input.setAuthorized(true);
    const auto commands = sender.select(follow(mac), start);
    QCOMPARE(commands.size(), 1);
    const auto first = input.prepare(commands.front().route, start);
    QVERIFY(first && sender.ready(*first, start + 30ms));
    QVERIFY(input.acceptFrame(*first, 0, start + 31ms));

    const auto next = input.renew(start + 300ms);
    QVERIFY(next && next != first);
    QCOMPARE(input.renew(start + 320ms), next);
    QVERIFY(input.acceptFrame(*first, 1, start + 325ms));
    QVERIFY(sender.ready(*next, start + 335ms));
    QVERIFY(!sender.ready(*first, start + 336ms));
    QVERIFY(!input.acceptFrame(*next, 1, start + 336ms));
    QVERIFY(input.acceptFrame(*next, 2, start + 337ms));
    QVERIFY(!input.mayRender(*first, start + 338ms));
    QVERIFY(!input.acceptFrame(*next, 2, start + 339ms));
    QVERIFY(!input.acceptFrame(*first, 3, start + 340ms));
    QVERIFY(input.mayRender(*next, start + 799ms));
    QVERIFY(!input.mayRender(*next, start + 800ms));
    QVERIFY(!input.acceptFrame(*next, 3, start + 800ms));
    QVERIFY(!input.renew(start + 801ms));
    QVERIFY(!sender.ready(*next, start + 810ms));
    QVERIFY(!sender.sendGrant(start + 835ms));
    QVERIFY(input.stop(next->route));
    QVERIFY(!input.prepare(next->route, start + 836ms));
  }

  void lateReadyNeverAuthorizesTheWrongSession()
  {
    AudioRouter sender;
    const auto old = sender.select(follow(mac), start);
    QCOMPARE(old.size(), 1);
    const auto next = sender.select(follow(omarchy), start + 20ms);
    QCOMPARE(next.size(), 2);
    QCOMPARE(next[0].type, Command::Stop);
    QCOMPARE(next[1].type, Command::Prepare);
    QVERIFY(!sender.ready({old.front().route, 1}, start + 21ms));
    QVERIFY(!sender.ready({next[1].route, 1}, start + 1020ms));
    QVERIFY(!sender.sendGrant(start + 1020ms));
    const auto retried = sender.tick(start + 1021ms);
    QCOMPARE(retried.size(), 2);
    QCOMPARE(retried.back().type, Command::Prepare);
    QVERIFY(retried.back().route.generation > next[1].route.generation);
  }

  void syntheticPcmUsesTheActiveGrant()
  {
    AudioRouter sender;
    AudioInputLease input(mac), other(omarchy);
    AudioCaptureBuffer buffer;
    input.setAuthorized(true);
    other.setAuthorized(true);
    buffer.start(start);
    const auto prepare = sender.select(follow(mac), start);
    QCOMPARE(prepare.size(), 1);
    buffer.route(prepare.front().route, start);

    const auto grant = input.prepare(prepare.front().route, start + 1ms);
    QVERIFY(grant && sender.ready(*grant, start + 2ms));
    auto sample = QByteArray(2 * pcmMinSamples, '\0');
    sample[19] = '\x2a';
    QVERIFY(buffer.captured(sample, start + 3ms));
    const auto frame = buffer.take(*sender.sendGrant(start + 4ms), start + 4ms);
    QVERIFY(frame);
    const auto packet = encodeAudioFrame(*frame);
    QVERIFY(!packet.isEmpty());
    const auto decoded = decodeAudioFrame(packet);
    QVERIFY(decoded);
    QCOMPARE(decoded->grant, *grant);
    QCOMPARE(decoded->captureMicros, 3000);
    QCOMPARE(decoded->sequence, 0);
    QCOMPARE(decoded->samples, sample);
    QVERIFY(input.acceptFrame(decoded->grant, decoded->sequence, start + 6ms));
    QVERIFY(!other.acceptFrame(decoded->grant, decoded->sequence, start + 6ms));
    QVERIFY(!decodeAudioFrame(packet.chopped(1)));
    QVERIFY(!decodeAudioFrame(packet + '\0'));
    auto invalid = *frame;
    invalid.grant.serial = 0;
    QVERIFY(encodeAudioFrame(invalid).isEmpty());
  }

  void captureQueueDropsOldFramesAndClearsAcrossTargets()
  {
    const AudioGrant old{{mac, 1}, 1}, next{{omarchy, 2}, 1};
    AudioCaptureBuffer buffer;
    buffer.start(start);
    buffer.route(old.route, start);
    for (int i = 0; i < 13; ++i)
      QVERIFY(buffer.captured(QByteArray(2 * pcmMinSamples, static_cast<char>(i)), start + i * 1ms));

    const auto first = buffer.take(old, start + 15ms);
    QVERIFY(first);
    QCOMPARE(first->samples[0], '\1');
    buffer.route(next.route, start + 16ms);
    QVERIFY(buffer.captured(QByteArray(2 * pcmMinSamples, '\0'), start + 15ms));
    QVERIFY(!buffer.take(old, start + 16ms));
    QVERIFY(!buffer.take(next, start + 16ms));
    QVERIFY(buffer.captured(QByteArray(2 * pcmMaxSamples, '\0'), start + 17ms));
    QVERIFY(!buffer.take(next, start + 137ms));

    QVERIFY(buffer.captured(QByteArray(2 * pcmMaxSamples, '\0'), start + 142ms));
    const auto fresh = buffer.take(next, start + 145ms);
    QVERIFY(fresh);
    QVERIFY(fresh->grant == next);
    QCOMPARE(fresh->sequence, 0);
  }

  void silentCallbacksCountAsCaptureProgress()
  {
    using Health = AudioCaptureBuffer::Health;
    AudioCaptureBuffer buffer;
    QCOMPARE(buffer.health(start), Health::Closed);
    buffer.start(start);
    QCOMPARE(buffer.health(start + 11999ms), Health::Starting);
    QCOMPARE(buffer.health(start + 12s), Health::StartupTimeout);
    QVERIFY(!buffer.captured(QByteArray(3, '\0'), start + 12s));
    QCOMPARE(buffer.health(start + 12s), Health::StartupTimeout);
    QVERIFY(buffer.captured(QByteArray(2 * pcmMinSamples, '\0'), start + 12100ms));
    QCOMPARE(buffer.health(start + 15099ms), Health::Streaming);
    QCOMPARE(buffer.health(start + 15100ms), Health::Stalled);
    QVERIFY(buffer.captured(QByteArray(2 * pcmMinSamples, '\0'), start + 16s));
    QCOMPARE(buffer.health(start + 16s), Health::Streaming);
    buffer.stop();
    QCOMPARE(buffer.health(start + 16s), Health::Closed);
    QVERIFY(!buffer.captured(QByteArray(2 * pcmMinSamples, '\0'), start + 16s));
  }

  void senderTransmitsOnlyNewCaptureAfterHandoff()
  {
    AudioSender sender;
    AudioInputLease oldInput(mac), newInput(omarchy);
    oldInput.setAuthorized(true);
    newInput.setAuthorized(true);
    const auto initial = sender.select(follow(mac), start);
    QCOMPARE(initial.size(), 1);
    const auto oldGrant = oldInput.prepare(initial.front().route, start + 1ms);
    QVERIFY(oldGrant && sender.ready(*oldGrant, start + 2ms));
    const QByteArray oldTone(2 * pcmMinSamples, '\x23');
    const QByteArray newTone(2 * pcmMinSamples, '\x44');
    QVERIFY(sender.captured(oldTone, start + 3ms));
    QVERIFY(sender.captured(oldTone, start + 4ms));
    const auto oldFrame = decodeAudioFrame(sender.packet(start + 5ms));
    QVERIFY(oldFrame && oldInput.acceptFrame(oldFrame->grant, oldFrame->sequence, start + 5ms));

    const auto stopping = sender.select(follow(omarchy), start + 10ms);
    QCOMPARE(stopping.size(), 1);
    QVERIFY(sender.packet(start + 11ms).isEmpty());
    QVERIFY(oldInput.stop(stopping.front().route));
    const auto next = sender.stopped(stopping.front().route, start + 12ms);
    QCOMPARE(next.size(), 1);
    QCOMPARE(next.front().route.recipient, omarchy);
    const auto nextGrant = newInput.prepare(next.front().route, start + 13ms);
    QVERIFY(nextGrant && sender.ready(*nextGrant, start + 14ms));
    QVERIFY(sender.captured(oldTone, start + 13ms));
    QVERIFY(sender.packet(start + 15ms).isEmpty());
    QVERIFY(sender.captured(newTone, start + 16ms));
    const auto newFrame = decodeAudioFrame(sender.packet(start + 17ms));
    QVERIFY(newFrame && newInput.acceptFrame(newFrame->grant, newFrame->sequence, start + 17ms));
    QCOMPARE(newFrame->samples, newTone);
    QVERIFY(!oldInput.mayRender(oldFrame->grant, start + 17ms));

    auto closed = follow(omarchy);
    closed.captureEnabled = false;
    const auto release = sender.select(closed, start + 18ms);
    QCOMPARE(release.size(), 1);
    QCOMPARE(sender.captureHealth(start + 18ms), AudioCaptureBuffer::Health::Closed);
    QVERIFY(sender.packet(start + 18ms).isEmpty());
  }

  void restartingCaptureFencesTheOldSourceOnTheSameRecipient()
  {
    AudioSender sender;
    AudioInputLease input(mac);
    input.setAuthorized(true);
    const auto before = sender.select(follow(mac), start);
    QCOMPARE(before.size(), 1);
    const auto oldGrant = input.prepare(before.front().route, start + 1ms);
    QVERIFY(oldGrant && sender.ready(*oldGrant, start + 2ms));
    const QByteArray oldSamples(2 * pcmMinSamples, '\x24');
    QVERIFY(sender.captured(oldSamples, start + 3ms));

    const auto stop = sender.select({}, start + 4ms);
    QCOMPARE(stop.size(), 1);
    QCOMPARE(stop.front().type, Command::Stop);
    QVERIFY(sender.select(follow(mac), start + 4ms).empty());
    QVERIFY(sender.packet(start + 5ms).isEmpty());
    QVERIFY(!sender.ready(*oldGrant, start + 5ms));
    QVERIFY(input.stop(stop.front().route));

    const auto after = sender.stopped(stop.front().route, start + 6ms);
    QCOMPARE(after.size(), 1);
    QCOMPARE(after.front().type, Command::Prepare);
    const auto newGrant = input.prepare(after.front().route, start + 6ms);
    QVERIFY(newGrant && sender.ready(*newGrant, start + 7ms));
    QVERIFY(sender.packet(start + 7ms).isEmpty());
    const QByteArray newSamples(2 * pcmMinSamples, '\x63');
    QVERIFY(sender.captured(newSamples, start + 8ms));
    const auto frame = decodeAudioFrame(sender.packet(start + 9ms));
    QVERIFY(frame && frame->grant == newGrant && frame->samples == newSamples);
  }
};

QTEST_APPLESS_MAIN(AudioRouteTests)
#include "route_test.moc"
