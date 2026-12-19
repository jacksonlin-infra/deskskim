#include "desktopclipboard.h"

#include <QTest>

using namespace deskskim;

class DesktopClipboardTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void cachedSelectionIsSharedWithoutEcho()
  {
    QByteArray selection = "local selection";
    QByteArray published;
    DesktopClipboard clipboard({
        [&] { return std::pair{ClipboardFormat::Text, selection}; },
        [&](auto format, const QByteArray &bytes) {
          if (format != ClipboardFormat::Text)
            return false;
          published = selection = bytes;
          return true;
        },
    });
    clipboard.route(4, true, true);
    clipboard.localSelectionChanged();
    std::optional<ClipboardItem> outgoing;
    QTRY_VERIFY(outgoing || (outgoing = clipboard.poll()));
    QCOMPARE(outgoing->bytes, QByteArray("local selection"));
    QCOMPARE(outgoing->offer.focusEpoch, quint64(4));

    auto incoming = ClipboardSession::prepare(ClipboardFormat::Text, "incoming selection", QSize(0, 0), 1, 4);
    QVERIFY(incoming);
    clipboard.publish(std::move(*incoming), clipboard.stamp());
    QTRY_VERIFY((clipboard.poll(), !published.isEmpty()));
    QCOMPARE(published, QByteArray("incoming selection"));
    QVERIFY(!clipboard.poll());
  }

  void cachedSelectionRejectsAnOlderRevisionAndFocus()
  {
    int writes = 0;
    DesktopClipboard clipboard({
        [] { return std::pair{ClipboardFormat::Text, QByteArray{}}; },
        [&](auto, const auto &) { ++writes; return true; },
    });
    clipboard.route(10, true, true);
    auto incoming = ClipboardSession::prepare(ClipboardFormat::Text, "incoming selection", QSize(0, 0), 1, 10);
    QVERIFY(incoming);
    clipboard.publish(*incoming, clipboard.stamp());
    clipboard.localSelectionChanged();
    QTest::qWait(50);
    clipboard.poll();
    QCOMPARE(writes, 0);

    incoming->offer.focusEpoch = 11;
    clipboard.route(11, false, false);
    clipboard.route(11, true, true);
    clipboard.publish(*incoming, clipboard.stamp());
    clipboard.route(12, true, false);
    QTest::qWait(50);
    clipboard.poll();
    QCOMPARE(writes, 0);
  }
};

QTEST_GUILESS_MAIN(DesktopClipboardTests)
#include "desktopclipboard_test.moc"
