#include "pngtransfer.h"
#include "clipboardsession.h"
#include "clipboardrelay.h"

#include <QCryptographicHash>
#include <QTest>
#include <deque>

using namespace deskskim;

class PngTransferTests : public QObject
{
  Q_OBJECT

private:
  static QImage card()
  {
    QImage image(QSize(6, 5), QImage::Format_RGBA8888);
    image.fill(QColor(14, 70, 220, 123));
    return image;
  }

  static PngOffer offer(const QImage &image, const QByteArray &bytes, quint64 revision)
  {
    return {QUuid::createUuid(), revision, image.size(), bytes.size(),
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
  }

private Q_SLOTS:
  void preservesPixelsAndCommitsOnce()
  {
    QString error;
    const auto source = card();
    const auto png = encodePng(source, error);
    const auto item = offer(source, png, 1);
    PngTransferReceiver receiver;

    QVERIFY(receiver.begin(item, {10, 5}, error));
    const auto view = QByteArrayView(png);
    QVERIFY(receiver.append(item.item, 0, view.first(33), error));
    QVERIFY(receiver.append(item.item, 33, view.sliced(33), error));
    auto output = receiver.commit(item.item, {10, 5}, error);
    QVERIFY2(output.has_value(), qPrintable(error));
    QCOMPARE(output->bytes, png);
    QCOMPARE(output->pixels.convertToFormat(QImage::Format_RGBA8888), source);
    QVERIFY(!receiver.commit(item.item, {10, 5}, error));
  }

  void rejectsSizeDigestAndOffset()
  {
    QString error;
    const auto source = card();
    const auto png = encodePng(source, error);
    const auto item = offer(source, png, 1);

    PngTransferReceiver lowBytes(png.size() - 1);
    QVERIFY(!lowBytes.begin(item, {}, error));
    PngTransferReceiver lowPixels(maxEncodedBytes, source.width() * source.height() - 1);
    QVERIFY(!lowPixels.begin(item, {}, error));

    PngTransferReceiver receiver;
    QVERIFY(receiver.begin(item, {}, error));
    QVERIFY(!receiver.append(item.item, 1, png, error));
    QVERIFY(!receiver.commit(item.item, {}, error));

    auto wrongHash = offer(source, png, 2);
    wrongHash.sha256 = QByteArray(32, 'A');
    QVERIFY(receiver.begin(wrongHash, {}, error));
    QVERIFY(receiver.append(wrongHash.item, 0, png, error));
    QVERIFY(!receiver.commit(wrongHash.item, {}, error));

    auto wrongSize = offer(source, png, 3);
    wrongSize.size = QSize(5, 6);
    QVERIFY(receiver.begin(wrongSize, {}, error));
    QVERIFY(receiver.append(wrongSize.item, 0, png, error));
    QVERIFY(!receiver.commit(wrongSize.item, {}, error));
  }

  void newOfferAndLocalCopyInvalidateOlderData()
  {
    QString error;
    const auto source = card();
    const auto png = encodePng(source, error);
    const auto old = offer(source, png, 1);
    const auto next = offer(source, png, 2);
    const auto localRace = offer(source, png, 3);
    const auto cancelled = offer(source, png, 4);
    PngTransferReceiver receiver;

    QVERIFY(receiver.begin(old, {10, 7}, error));
    QVERIFY(receiver.append(old.item, 0, QByteArrayView(png).first(20), error));
    QVERIFY(receiver.begin(next, {10, 7}, error));
    QVERIFY(!receiver.commit(old.item, {10, 7}, error));
    QVERIFY(!receiver.begin(old, {10, 7}, error));
    receiver.cancel(old.item);
    QVERIFY(receiver.append(next.item, 0, png, error));
    QVERIFY(receiver.commit(next.item, {10, 7}, error));

    QVERIFY(receiver.begin(localRace, {10, 7}, error));
    QVERIFY(receiver.append(localRace.item, 0, png, error));
    QVERIFY(!receiver.commit(localRace.item, {11, 7}, error));

    QVERIFY(receiver.begin(cancelled, {11, 7}, error));
    receiver.cancel(cancelled.item);
    QVERIFY(!receiver.append(cancelled.item, 0, png, error));
    auto switched = offer(source, png, 5);
    QVERIFY(receiver.begin(switched, {11, 7}, error));
    QVERIFY(receiver.append(switched.item, 0, png, error));
    QVERIFY(!receiver.commit(switched.item, {11, 8}, error));
  }

  void networkClipboardSharesRevisionsAndPreservesNewLocalCopies()
  {
    std::deque<QByteArray> toSource, toTarget;
    ClipboardSession source(maxEncodedBytes, [&](const QByteArray &packet) { toTarget.push_back(packet); });
    ClipboardSession target(maxEncodedBytes, [&](const QByteArray &packet) { toSource.push_back(packet); });
    ClipboardStamp targetStamp{1, 4};
    std::vector<ClipboardItem> published;
    auto accept = [](const ClipboardOffer &offer) { return offer.focusEpoch == 4; };
    auto deliver = [&](ClipboardItem item, ClipboardStamp stamp) {
      QCOMPARE(stamp.localRevision, targetStamp.localRevision);
      published.push_back(std::move(item));
    };
    auto sendToSource = [&] {
      auto packet = std::move(toSource.front());
      toSource.pop_front();
      return source.receive(packet, {}, accept, deliver);
    };
    auto sendToTarget = [&] {
      auto packet = std::move(toTarget.front());
      toTarget.pop_front();
      return target.receive(packet, targetStamp, accept, deliver);
    };

    QString error;
    const auto image = card();
    const auto png = encodePng(image, error);
    const auto old = ClipboardSession::prepare(ClipboardFormat::Png, png, image.size(), 1, 4);
    QVERIFY(old);
    QVERIFY(source.offer(*old));
    QVERIFY(sendToTarget());
    QVERIFY(sendToSource());
    QVERIFY(sendToTarget());
    ++targetStamp.localRevision;
    QVERIFY(sendToTarget());
    QVERIFY(published.empty());

    const QByteArray text(pngChunkBytes + 2, 'a');
    const auto next = ClipboardSession::prepare(ClipboardFormat::Text, text, QSize(0, 0), 2, 4);
    QVERIFY(next);
    QVERIFY(source.offer(*next));
    QVERIFY(sendToTarget());
    QVERIFY(sendToSource());
    QCOMPARE(toTarget.size(), 1u);
    QVERIFY(sendToTarget());
    QVERIFY(sendToSource());
    QVERIFY(sendToTarget());
    const auto commit = toTarget.front();
    QVERIFY(sendToTarget());
    QCOMPARE(published.size(), 1u);
    QCOMPARE(published.front().bytes, text);
    QVERIFY(target.receive(commit, targetStamp, accept, deliver));
    QCOMPARE(published.size(), 1u);
    QVERIFY(!source.offer(*old));
    QVERIFY(!ClipboardSession::prepare(ClipboardFormat::Text, "\xe2\x82", QSize(0, 0), 3, 4));
  }

  void networkClipboardOverlapsTwoChunkRequests()
  {
    std::deque<QByteArray> requests, responses;
    ClipboardSession source(maxEncodedBytes, [&](const QByteArray &packet) { responses.push_back(packet); });
    ClipboardSession target(maxEncodedBytes, [&](const QByteArray &packet) { requests.push_back(packet); });
    const ClipboardStamp stamp{1, 4};
    const auto accept = [](const ClipboardOffer &) { return true; };
    QByteArray delivered;
    const auto deliver = [&](ClipboardItem item, ClipboardStamp) { delivered = std::move(item.bytes); };
    const auto drainOne = [&](ClipboardSession &session, std::deque<QByteArray> &queue) {
      auto packet = std::move(queue.front());
      queue.pop_front();
      return session.receive(packet, stamp, accept, deliver);
    };

    // This exercises framing and the digest. Pixel decoding has a separate test.
    QByteArray payload("\x89PNG\r\n\x1a\n");
    payload.append(QByteArray(2 * pngChunkBytes + 13, 'x'));
    const auto offer = ClipboardSession::prepare(ClipboardFormat::Png, payload, QSize(512, 512), 1, 4);
    QVERIFY(offer && source.offer(*offer));
    QVERIFY(drainOne(target, responses));
    QCOMPARE(requests.size(), 2);

    QVERIFY(drainOne(source, requests));
    QVERIFY(drainOne(source, requests));
    QCOMPARE(responses.size(), 2);
    QVERIFY(drainOne(target, responses));
    QCOMPARE(requests.size(), 1);
    QVERIFY(drainOne(target, responses));
    QCOMPARE(requests.size(), 1);
    QVERIFY(delivered.isEmpty());

    QVERIFY(drainOne(source, requests));
    QVERIFY(drainOne(target, responses));
    QVERIFY(drainOne(target, responses));
    QCOMPARE(delivered, payload);
    QVERIFY(requests.empty());
  }

  void networkClipboardDeclinesStaleFocusAndInconsistentPayloads()
  {
    std::deque<QByteArray> toSource, toTarget;
    ClipboardSession source(maxEncodedBytes, [&](const QByteArray &packet) { toTarget.push_back(packet); });
    ClipboardSession target(maxEncodedBytes, [&](const QByteArray &packet) { toSource.push_back(packet); });
    ClipboardStamp stamp{1, 5};
    auto accept = [&](const ClipboardOffer &offer) { return offer.focusEpoch == stamp.focusEpoch; };
    auto deliver = [](ClipboardItem, ClipboardStamp) { QFAIL("Unexpected clipboard publication"); };

    const auto old = ClipboardSession::prepare(ClipboardFormat::Text, "prior focus", QSize(0, 0), 1, 4);
    QVERIFY(old);
    QVERIFY(source.offer(*old));
    QVERIFY(target.receive(toTarget.front(), stamp, accept, deliver));
    toTarget.pop_front();
    QVERIFY(source.receive(toSource.front(), {}, accept, deliver));
    toSource.pop_front();
    QVERIFY(toTarget.empty());

    auto next = ClipboardSession::prepare(ClipboardFormat::Text, "expected", QSize(0, 0), 2, 5);
    QVERIFY(next);
    next->bytes = "modified";
    QVERIFY(source.offer(*next));
    QVERIFY(target.receive(toTarget.front(), stamp, accept, deliver));
    toTarget.pop_front();
    QVERIFY(source.receive(toSource.front(), {}, accept, deliver));
    QVERIFY(target.receive(toTarget.front(), stamp, accept, deliver));
    toTarget.pop_front();
    QVERIFY(target.receive(toTarget.front(), stamp, accept, deliver));
    QVERIFY(!target.receive(QByteArray::fromHex("03ffffffff"), stamp, accept, deliver));
  }

  void newestCopyWinsAcrossConnectedDevices()
  {
    ClipboardRelay relay;
    const auto mac = QUuid::createUuid();
    const auto omarchy = QUuid::createUuid();
    relay.focus(mac);
    const auto first = ClipboardSession::prepare(ClipboardFormat::Text, "Mac", QSize(0, 0), 1, relay.focusEpoch());
    QVERIFY(first);
    relay.focus(omarchy);
    QVERIFY(relay.reserve(mac, first->offer));
    const auto second = ClipboardSession::prepare(ClipboardFormat::Text, "Omarchy", QSize(0, 0), 1, relay.focusEpoch());
    QVERIFY(second);
    QVERIFY(relay.reserve(omarchy, second->offer));
    QVERIFY(!relay.commit(mac, *first));
    QVERIFY(relay.commit(omarchy, *second));
    QVERIFY(!relay.delivery());

    relay.focus(mac);
    const auto forwarded = relay.delivery();
    QVERIFY(forwarded);
    QCOMPARE(forwarded->offer.focusEpoch, relay.focusEpoch());
    QCOMPARE(forwarded->bytes, second->bytes);
    QVERIFY(!relay.delivery());

    relay.departed(omarchy);
    relay.focus({});
    QVERIFY(!relay.delivery());
    relay.reset();
    QVERIFY(!relay.reserve(omarchy, second->offer));
  }

  void selectedScreenshotCanReachDestinationAfterFocusChanges()
  {
    ClipboardRelay relay;
    const auto source = QUuid::createUuid();
    relay.focus(source);
    const auto captureEpoch = relay.focusEpoch();
    QString error;
    const auto image = card();
    const auto png = encodePng(image, error);
    relay.focus({});
    const auto screenshot = ClipboardSession::prepare(ClipboardFormat::Png, png, image.size(), 1, captureEpoch);
    QVERIFY2(screenshot, qPrintable(error));
    QVERIFY(relay.reserve(source, screenshot->offer));
    QVERIFY(relay.commit(source, *screenshot));
    const auto output = relay.delivery();
    QVERIFY(output);
    QCOMPARE(output->offer.format, ClipboardFormat::Png);
    QCOMPARE(output->offer.focusEpoch, relay.focusEpoch());
    QCOMPARE(output->bytes, png);
  }

  void captureControlHasOneGenerationAndABoundedDeadline()
  {
    std::vector<QByteArray> frames;
    ClipboardSession sender(maxEncodedBytes, [&](const QByteArray &frame) { frames.push_back(frame); });
    ClipboardSession receiver(maxEncodedBytes, [](const QByteArray &) {});
    const auto generation = QUuid::createUuid();
    const auto request = QUuid::createUuid();
    sender.announce({generation, 12, true, true});
    sender.sendCapture({request, 12, ClipboardCapture::Phase::Begin, 90000});
    sender.sendCapture({request, 12, ClipboardCapture::Phase::Begin, 120001});
    auto accept = [](const ClipboardOffer &) { return false; };
    auto deliver = [](ClipboardItem, ClipboardStamp) { QFAIL("Control frame published clipboard data"); };
    std::optional<ClipboardFocus> focus;
    QVERIFY(receiver.receive(frames[0], {}, accept, deliver, [&](auto state) {
      focus = state;
      return state.generation == generation;
    }));
    QVERIFY(focus);
    QCOMPARE(focus->epoch, 12u);
    int starts = 0;
    auto capture = [&](auto action) {
      QCOMPARE(action.id, request);
      QCOMPARE(action.focusEpoch, focus->epoch);
      ++starts;
    };
    QVERIFY(receiver.receive(frames[1], {}, accept, deliver, {}, capture));
    QVERIFY(!receiver.receive(frames[2], {}, accept, deliver, {}, capture));
    QVERIFY(!receiver.receive(frames[1], {}, accept, deliver));
    QCOMPARE(starts, 1);
  }

  void repeatedInterruptedAndSupersededCopiesNeverPublishLate()
  {
    QString error;
    const auto sourceImage = card();
    const auto png = encodePng(sourceImage, error);
    for (int round = 0; round < 1000; ++round) {
      std::deque<QByteArray> outbound, inbound;
      ClipboardSession sender(maxEncodedBytes, [&](const QByteArray &packet) { outbound.push_back(packet); });
      ClipboardSession receiver(maxEncodedBytes, [&](const QByteArray &packet) { inbound.push_back(packet); });
      ClipboardStamp stamp{3, 1};
      auto accept = [](const ClipboardOffer &) { return true; };
      auto forbidden = [](ClipboardItem, ClipboardStamp) { QFAIL("Old clipboard published"); };
      auto output = [&](const ClipboardSession::Deliver &deliver) {
        const auto frame = std::move(outbound.front());
        outbound.pop_front();
        return receiver.receive(frame, stamp, accept, deliver);
      };
      auto input = [&] {
        const auto frame = std::move(inbound.front());
        inbound.pop_front();
        return sender.receive(frame, {}, accept, forbidden);
      };
      const auto a = ClipboardSession::prepare(ClipboardFormat::Png, png, sourceImage.size(), 1, 1);
      const auto b = ClipboardSession::prepare(ClipboardFormat::Text, QByteArray::number(round), QSize(0, 0), 2, 1);
      QVERIFY(a && b && sender.offer(*a));
      QVERIFY(output(forbidden));
      QVERIFY(input());
      QVERIFY(output(forbidden));
      const auto staleCommit = std::move(outbound.front());
      outbound.pop_front();
      ++stamp.localRevision;
      if (round % 2)
        receiver.invalidateIncoming();
      QVERIFY(sender.offer(*b));
      QVERIFY(output(forbidden));
      while (!inbound.empty())
        QVERIFY(input());
      QVERIFY(output(forbidden));
      QByteArray newest;
      QVERIFY(output([&](auto item, auto) { newest = std::move(item.bytes); }));
      QCOMPARE(newest, b->bytes);
      QVERIFY(receiver.receive(staleCommit, stamp, accept, forbidden));
    }
  }
};

QTEST_GUILESS_MAIN(PngTransferTests)
#include "pngtransfer_test.moc"
