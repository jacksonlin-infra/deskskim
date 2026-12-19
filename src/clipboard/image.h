#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

namespace deskskim {
inline constexpr qint64 maxEncodedBytes = 32LL * 1024 * 1024;
inline constexpr qint64 maxPixels = 128LL * 1024 * 1024 / 4;

bool allowedSize(QSize size);
QImage decodeImage(const QByteArray &data, QString &error);
QByteArray encodePng(const QImage &image, QString &error);
QByteArray loadFile(const QString &path, QString &error);
bool writeFile(const QString &path, const QByteArray &data, QString &error);
}
