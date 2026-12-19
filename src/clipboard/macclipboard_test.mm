#include "desktopclipboard.h"
#import <AppKit/AppKit.h>
#include <QTest>

using namespace deskskim;

class MacClipboardTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void readsDataThatArrivesAfterOwnershipChanges()
  {
    const auto name = "io.deskskim.test." + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    qputenv("DESKSKIM_TEST_PASTEBOARD", name);
    NSPasteboard *board = [NSPasteboard pasteboardWithName:QString::fromUtf8(name).toNSString()];
    DesktopClipboard desktop;
    desktop.route(1, true, true);

    const auto revision = [board prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
    QVERIFY(!desktop.poll());
    QTest::qWait(100);
    QVERIFY([board writeObjects:@[@"delayed local copy"]]);
    QCOMPARE(board.changeCount, revision);

    std::optional<ClipboardItem> captured;
    QTRY_VERIFY_WITH_TIMEOUT(captured || (captured = desktop.poll()), 2000);
    QCOMPARE(captured->bytes, QByteArray("delayed local copy"));
    QCOMPARE(captured->offer.focusEpoch, quint64(1));

    [board releaseGlobally];
  }
};

QTEST_GUILESS_MAIN(MacClipboardTests)
#include "macclipboard_test.moc"
