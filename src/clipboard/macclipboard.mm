#include "clipboard.h"
#import <AppKit/AppKit.h>

namespace deskskim {
static NSPasteboard *pasteboard()
{
  // Test only in a fresh named pasteboard, leaving the desktop and Universal Clipboard alone.
  const QString name = qEnvironmentVariable("DESKSKIM_TEST_PASTEBOARD");
  if (name.startsWith("io.deskskim.test.") && name.size() < 128)
    return [NSPasteboard pasteboardWithName:name.toNSString()];
  return NSPasteboard.generalPasteboard;
}

QByteArray readClipboard(QString &error)
{
  @autoreleasepool {
    NSPasteboard *board = pasteboard();
    // AppKit also advertises a synthesized TIFF for BMP pasteboard items.
    // PNG and BMP have built-in Qt decoders, including in the compact preview bundle.
    for (NSPasteboardType type in @[NSPasteboardTypePNG, @"com.microsoft.bmp", @"public.jpeg", NSPasteboardTypeTIFF]) {
      if (![board.types containsObject:type]) continue;
      NSData *data = [board dataForType:type];
      if (data.length > 0 && data.length <= maxEncodedBytes)
        return QByteArray(static_cast<const char *>(data.bytes), static_cast<qsizetype>(data.length));
      error = QStringLiteral("无法读取图片，或编码数据超过 32 MiB。");
      return {};
    }
    error = QStringLiteral("剪贴板中没有支持的图片像素。");
    return {};
  }
}

std::optional<quint64> clipboardRevision()
{
  @autoreleasepool {
    return static_cast<quint64>(pasteboard().changeCount);
  }
}

QByteArray readClipboardText()
{
  @autoreleasepool {
    NSString *text = [pasteboard() stringForType:NSPasteboardTypeString];
    if (!text || text.length > 1024 * 1024)
      return {};
    return QString::fromNSString(text).toUtf8();
  }
}

bool publishClipboardText(const QByteArray &utf8, quint64 expectedRevision)
{
  @autoreleasepool {
    NSPasteboard *board = pasteboard();
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    if (![item setString:QString::fromUtf8(utf8).toNSString() forType:NSPasteboardTypeString] ||
        static_cast<quint64>(board.changeCount) != expectedRevision)
      return false;
    [board prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
    return [board writeObjects:@[item]];
  }
}

bool publishClipboard(const QByteArray &png, const QImage &, QString &error, std::optional<quint64> expectedRevision)
{
  @autoreleasepool {
    NSPasteboard *board = pasteboard();
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    NSData *data = [NSData dataWithBytes:png.constData() length:png.size()];
    if ([item setData:data forType:NSPasteboardTypePNG]) {
      if (expectedRevision && static_cast<quint64>(board.changeCount) != *expectedRevision) {
        error = QStringLiteral("剪贴板已被本机更新。");
        return false;
      }
      [board prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
      if ([board writeObjects:@[item]]) return true;
    }
    error = QStringLiteral("无法写入 macOS 剪贴板。");
    return false;
  }
}

// Helpers run from inside DeskSkim.app. As a regular app, this windowless process
// would get its own Dock icon and receive the clicks meant for the main window.
void hideHelperFromDock()
{
  [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyProhibited];
}
}
