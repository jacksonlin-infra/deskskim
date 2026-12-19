#include "codecworker.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QIODevice>
#include <QProcess>
#include <QtEndian>

namespace deskskim {
namespace {
constexpr qsizetype headerBytes = 8;
constexpr qsizetype blockBytes = 64 * 1024;

QSize dimensions(QByteArrayView bytes)
{
  if (bytes.size() < headerBytes)
    return {};
  const auto w = qFromBigEndian<quint32>(bytes.data());
  const auto h = qFromBigEndian<quint32>(bytes.data() + 4);
  if (w > maxPixels || h > maxPixels || !allowedSize({static_cast<int>(w), static_cast<int>(h)}))
    return {};
  return {static_cast<int>(w), static_cast<int>(h)};
}

bool writeAll(QIODevice &out, QByteArrayView bytes)
{
  while (!bytes.empty()) {
    const auto count = out.write(bytes.data(), qMin(bytes.size(), blockBytes));
    if (count <= 0)
      return false;
    bytes = bytes.sliced(count);
  }
  return true;
}

void releasePixels(void *data)
{
  delete static_cast<QByteArray *>(data);
}
}

int imageCodecWorker(QIODevice &input, QIODevice &output, CodecOutput format)
{
  QByteArray encoded;
  while (encoded.size() <= maxEncodedBytes) {
    char buffer[blockBytes];
    const auto count = input.read(buffer, qMin<qint64>(sizeof(buffer), maxEncodedBytes + 1 - encoded.size()));
    if (count < 0)
      return 1;
    if (count == 0)
      break;
    encoded.append(buffer, count);
  }
  QString error;
  auto pixels = decodeImage(encoded, error);
  if (pixels.isNull())
    return 1;
  QByteArray header(headerBytes, Qt::Uninitialized);
  qToBigEndian(static_cast<quint32>(pixels.width()), header.data());
  qToBigEndian(static_cast<quint32>(pixels.height()), header.data() + 4);
  if (!writeAll(output, header))
    return 1;
  if (format == CodecOutput::Dimensions)
    return 0;
  if (format == CodecOutput::Png) {
    if (!encoded.startsWith("\x89PNG\r\n\x1a\n"))
      encoded = encodePng(pixels, error);
    return !encoded.isEmpty() && writeAll(output, encoded) ? 0 : 1;
  }
  pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
  if (pixels.isNull())
    return 1;
  return writeAll(output, QByteArrayView(reinterpret_cast<const char *>(pixels.constBits()), pixels.sizeInBytes())) ? 0 : 1;
}

CodecResult runImageCodec(const QByteArray &input, CodecOutput format)
{
  if (input.isEmpty() || input.size() > maxEncodedBytes)
    return {};
  auto executable = QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-clipboard");
#ifdef Q_OS_WIN
  executable += QStringLiteral(".exe");
#endif
  const auto limit = headerBytes + (format == CodecOutput::Png ? maxEncodedBytes :
                                    format == CodecOutput::Pixels ? maxPixels * 4 : 0);
  QProcess process;
  process.setStandardErrorFile(QProcess::nullDevice());
  QString command;
  switch (format) {
  case CodecOutput::Png: command = "--codec-png"; break;
  case CodecOutput::Pixels: command = "--codec-rgba"; break;
  case CodecOutput::Dimensions: command = "--codec-dimensions"; break;
  }
  process.start(executable, {command});
  if (!process.waitForStarted(1000))
    return {};
  process.write(input);
  process.closeWriteChannel();
  QByteArray result;
  QDeadlineTimer deadline(8000);
  do {
    process.waitForReadyRead(50);
    result.append(process.read(limit + 1 - result.size()));
  } while (result.size() <= limit && process.state() != QProcess::NotRunning && !deadline.hasExpired());
  if (result.size() > limit || process.state() != QProcess::NotRunning || process.exitCode() != 0 ||
      process.exitStatus() != QProcess::NormalExit) {
    if (process.state() != QProcess::NotRunning) {
      process.kill();
      process.waitForFinished(500);
    }
    return {};
  }
  const auto size = dimensions(result);
  if (!size.isValid())
    return {};
  if (format == CodecOutput::Dimensions)
    return {size, {}, {}};
  if (format == CodecOutput::Png) {
    auto png = result.sliced(headerBytes);
    if (!png.startsWith("\x89PNG\r\n\x1a\n"))
      return {};
    return {size, std::move(png), {}};
  }
  const auto stride = size.width() * 4;
  if (result.size() != headerBytes + qint64(stride) * size.height())
    return {};
  auto *storage = new QByteArray(std::move(result));
  const auto *bytes = reinterpret_cast<const uchar *>(storage->constData() + headerBytes);
  return {size, {}, QImage(bytes, size.width(), size.height(), stride, QImage::Format_RGBA8888, releasePixels, storage)};
}

}
