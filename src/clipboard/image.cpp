#include "image.h"

#include <QBuffer>
#include <QFile>
#include <QImageReader>
#include <QImageWriter>
#include <QSaveFile>

namespace deskskim {
bool allowedSize(QSize size)
{
  return size.width() > 0 && size.height() > 0 && qint64(size.width()) * size.height() <= maxPixels;
}

QImage decodeImage(const QByteArray &data, QString &error)
{
  if (data.isEmpty() || data.size() > maxEncodedBytes) {
    error = QStringLiteral("图片为空或编码数据超过 32 MiB。");
    return {};
  }
  QBuffer input;
  input.setData(data);
  input.open(QIODevice::ReadOnly);
  QImageReader reader(&input);
  reader.setDecideFormatFromContent(true);
  // Limit this isolated decoding process, including intermediate Qt allocations.
  QImageReader::setAllocationLimit(128);
  const QByteArray format = reader.format();
  if (format != "png" && format != "jpeg" && format != "bmp" && format != "tiff") {
    error = QStringLiteral("请选择 PNG、JPEG、BMP 或 TIFF 静态图片。");
    return {};
  }
  if (!allowedSize(reader.size())) {
    error = QStringLiteral("图片尺寸无效或解码后超过 128 MiB。");
    return {};
  }
  reader.setAutoTransform(true);
  QImage image = reader.read();
  if (image.isNull() || !allowedSize(image.size())) {
    error = QStringLiteral("无法解码这张图片。");
    return {};
  }
  return image;
}

QByteArray encodePng(const QImage &image, QString &error)
{
  if (!allowedSize(image.size())) {
    error = QStringLiteral("图片尺寸无效或超过像素上限。");
    return {};
  }
  class BoundedBuffer : public QBuffer {
  protected:
    qint64 writeData(const char *data, qint64 count) override {
      if (count > maxEncodedBytes - pos()) return -1;
      return QBuffer::writeData(data, count);
    }
  } buffer;
  buffer.open(QIODevice::WriteOnly);
  QImageWriter writer(&buffer, "png");
  if (!writer.write(image) || buffer.size() > maxEncodedBytes) {
    error = QStringLiteral("无法生成不超过 32 MiB 的 PNG。");
    return {};
  }
  return buffer.data();
}

QByteArray loadFile(const QString &path, QString &error)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) { error = QStringLiteral("无法读取图片文件。"); return {}; }
  if (file.size() > maxEncodedBytes) { error = QStringLiteral("图片文件超过 32 MiB。"); return {}; }
  auto data = file.read(maxEncodedBytes + 1);
  if (data.isEmpty() || data.size() > maxEncodedBytes || file.error() != QFileDevice::NoError) {
    error = QStringLiteral("读取失败或文件超出图片大小上限。");
    return {};
  }
  return data;
}

bool writeFile(const QString &path, const QByteArray &data, QString &error)
{
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
    error = QStringLiteral("无法保存 PNG，请检查目录权限和可用空间。");
    return false;
  }
  return true;
}
}
