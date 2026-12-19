#include "clipboard.h"
#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QMimeData>
#include <QProcess>
#include <QTemporaryFile>
#ifdef Q_OS_WIN
#include <windows.h>
#include <cstring>
#include <cwchar>
#endif

namespace deskskim {
#ifdef Q_OS_LINUX
static bool wayland() { return !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"); }

// Redirect to a capped reader after negotiation. Limit bytes actively while streaming.
static QByteArray pasteWayland(const QStringList &args, qint64 limit, QString &error)
{
  QProcess p;
  p.start(QStringLiteral("wl-paste"), args, QIODevice::ReadOnly);
  if (!p.waitForStarted(1500)) { error = QStringLiteral("无法启动 wl-paste，请检查 wl-clipboard。"); return {}; }
  QByteArray bytes;
  QElapsedTimer clock;
  clock.start();
  while (p.state() != QProcess::NotRunning && clock.elapsed() < 5000) {
    p.waitForReadyRead(50);
    bytes += p.read(limit + 1 - bytes.size());
    if (bytes.size() > limit) break;
  }
  if (p.state() != QProcess::NotRunning) { p.kill(); p.waitForFinished(1000); error = QStringLiteral("读取 Wayland 剪贴板超时或超过大小上限。"); return {}; }
  bytes += p.read(limit + 1 - bytes.size());
  if (bytes.size() > limit || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    error = QStringLiteral("无法读取所选 Wayland 剪贴板格式。"); return {};
  }
  return bytes;
}
#endif
QByteArray readClipboard(QString &error)
{
  const QStringList formats{"image/png", "image/tiff", "image/jpeg", "image/bmp"};
#ifdef Q_OS_LINUX
  if (wayland()) {
    auto types = pasteWayland({"--list-types"}, 65536, error).split('\n');
    if (!error.isEmpty()) return {};
    for (const auto &format : formats)
      if (types.contains(format.toLatin1())) return pasteWayland({"--no-newline", "--type", format}, maxEncodedBytes, error);
    error = QStringLiteral("剪贴板中没有支持的图片像素。"); return {};
  }
#endif
  const auto *mime = QApplication::clipboard()->mimeData();
  if (mime) {
#ifdef Q_OS_WIN
    const QString winPng = QStringLiteral("application/x-qt-windows-mime;value=\"PNG\"");
    if (mime->hasFormat(winPng)) return mime->data(winPng);
#endif
    for (const auto &format : formats)
      if (mime->hasFormat(format)) return mime->data(format);
    if (mime->hasFormat("application/x-qt-image"))
      return encodePng(qvariant_cast<QImage>(mime->imageData()), error);
  }
  error = QStringLiteral("剪贴板中没有支持的图片像素。"); return {};
}

#ifdef Q_OS_WIN
static HGLOBAL globalData(const void *first, size_t firstSize, const void *second = nullptr, size_t secondSize = 0)
{
  auto handle = GlobalAlloc(GMEM_MOVEABLE, firstSize + secondSize);
  if (!handle) return nullptr;
  auto data = static_cast<char *>(GlobalLock(handle));
  if (!data) { GlobalFree(handle); return nullptr; }
  std::memcpy(data, first, firstSize);
  if (secondSize) std::memcpy(data + firstSize, second, secondSize);
  GlobalUnlock(handle);
  return handle;
}

static bool openClipboardForWrite(HWND owner)
{
  // Native apps can briefly hold the clipboard while reading. Publication
  // checks the expected revision after acquiring the lock on every path.
  BOOL opened = OpenClipboard(owner);
  for (int retry = 0; !opened && retry < 5; ++retry) {
    Sleep(8);
    opened = OpenClipboard(owner);
  }
  return opened != FALSE;
}
#endif
std::optional<quint64> clipboardRevision()
{
#ifdef Q_OS_WIN
  const auto revision = GetClipboardSequenceNumber();
  if (revision != 0)
    return revision;
  // A new window station can have a readable clipboard at sequence zero.
  if (OpenClipboard(nullptr)) {
    const auto initial = GetClipboardSequenceNumber();
    CloseClipboard();
    return initial;
  }
#endif
  return std::nullopt;
}

QByteArray readClipboardText()
{
#ifdef Q_OS_WIN
  // Do not reinterpret files or link-only clipboard formats as text.
  if (!OpenClipboard(nullptr))
    return {};
  const auto handle = GetClipboardData(CF_UNICODETEXT);
  const auto count = handle ? GlobalSize(handle) / sizeof(wchar_t) : 0;
  QByteArray text;
  if (count > 0 && count <= 1024 * 1024) {
    if (const auto *data = static_cast<const wchar_t *>(GlobalLock(handle))) {
      if (const auto *end = std::wmemchr(data, L'\0', count))
        text = QString::fromWCharArray(data, end - data).toUtf8();
      GlobalUnlock(handle);
    }
  }
  CloseClipboard();
  return text;
#else
  return {};
#endif
}

bool publishClipboardText(const QByteArray &utf8, quint64 expectedRevision)
{
#ifdef Q_OS_WIN
  const auto text = QString::fromUtf8(utf8).toStdWString();
  auto blob = globalData(text.c_str(), (text.size() + 1) * sizeof(wchar_t));
  if (!blob)
    return false;
  HWND owner = CreateWindowExW(0, L"STATIC", L"DeskSkim Clipboard", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  if (owner && openClipboardForWrite(owner)) {
    if (GetClipboardSequenceNumber() == expectedRevision && EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, blob))
      blob = nullptr;
    CloseClipboard();
  }
  if (owner)
    DestroyWindow(owner);
  if (blob)
    GlobalFree(blob);
  return !blob;
#else
  Q_UNUSED(utf8)
  Q_UNUSED(expectedRevision)
  return false;
#endif
}

bool publishClipboard(const QByteArray &png, const QImage &image, QString &error, std::optional<quint64> expectedRevision)
{
#ifndef Q_OS_WIN
  if (expectedRevision) {
    error = QStringLiteral("当前剪贴板后端未提供可核对的修订号。");
    return false;
  }
#endif
#ifdef Q_OS_LINUX
  if (wayland()) {
    // wl-copy forks the selection owner. Private input file avoids inheriting a pipe from the GUI.
    QTemporaryFile input;
    if (!input.open() || input.write(png) != png.size() || !input.flush()) {
      error = QStringLiteral("无法暂存 PNG。"); return false;
    }
    QProcess copy;
    copy.setStandardInputFile(input.fileName());
    copy.setStandardOutputFile(QProcess::nullDevice());
    copy.setStandardErrorFile(QProcess::nullDevice());
    copy.start("wl-copy", {"--type", "image/png"});
    if (!copy.waitForFinished(5000) || copy.exitStatus() != QProcess::NormalExit || copy.exitCode() != 0) {
      error = QStringLiteral("无法写入 Wayland 剪贴板，请检查 wl-clipboard。"); return false;
    }
    return true;
  }
#endif
#ifdef Q_OS_WIN
  const QImage bgra = image.convertToFormat(QImage::Format_ARGB32);
  if (bgra.isNull()) { error = QStringLiteral("无法分配位图。"); return false; }
  BITMAPV5HEADER h{};
  h.bV5Size = sizeof(h); h.bV5Width = bgra.width(); h.bV5Height = -bgra.height();
  h.bV5Planes = 1; h.bV5BitCount = 32; h.bV5Compression = BI_BITFIELDS;
  h.bV5RedMask = 0x00ff0000; h.bV5GreenMask = 0x0000ff00; h.bV5BlueMask = 0xff;
  h.bV5AlphaMask = 0xff000000; h.bV5CSType = LCS_sRGB;
  h.bV5SizeImage = static_cast<DWORD>(bgra.sizeInBytes());
  auto packed = globalData(png.constData(), png.size());
  auto dib = globalData(&h, sizeof(h), bgra.constBits(), bgra.sizeInBytes());
  const UINT format = RegisterClipboardFormatW(L"PNG");
  // WPF rich editors select a synthesized bitmap before PNG and flatten its alpha.
  // Supply a lossless embedded PNG when the RTF representation also fits the byte limit.
  HGLOBAL rich = nullptr;
  UINT richFormat = 0;
  if (png.size() <= (maxEncodedBytes - 64) / 2) {
    QByteArray rtf("{\\rtf1\\ansi{\\pict\\pngblip ");
    rtf.append(png.toHex());
    rtf.append("}}");
    rich = globalData(rtf.constData(), static_cast<size_t>(rtf.size()) + 1);
    richFormat = RegisterClipboardFormatW(L"Rich Text Format");
  }
  HWND owner = CreateWindowExW(0, L"STATIC", L"DeskSkim Clipboard", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  bool ok = false;
  if (owner && format && packed && dib && openClipboardForWrite(owner)) {
    if (expectedRevision && GetClipboardSequenceNumber() != *expectedRevision) {
      error = QStringLiteral("剪贴板已被本机更新。");
    } else if (EmptyClipboard()) {
      if (rich && richFormat && SetClipboardData(richFormat, rich)) rich = nullptr;
      if (SetClipboardData(format, packed)) packed = nullptr;
      if (SetClipboardData(CF_DIBV5, dib)) dib = nullptr;
      ok = !packed && !dib;
    }
    CloseClipboard();
  }
  if (owner) DestroyWindow(owner);
  if (packed) GlobalFree(packed);
  if (dib) GlobalFree(dib);
  if (rich) GlobalFree(rich);
  if (!ok && error.isEmpty()) error = QStringLiteral("Windows 剪贴板写入失败，请稍后重试。");
  return ok;
#else
  auto *mime = new QMimeData;
  mime->setImageData(image);
  mime->setData("image/png", png);
  QApplication::clipboard()->setMimeData(mime);
  return true;
#endif
}
}
