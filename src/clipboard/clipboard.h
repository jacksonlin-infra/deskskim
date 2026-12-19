#pragma once

#include "image.h"
#include <optional>

namespace deskskim {
QByteArray readClipboard(QString &error);
QByteArray readClipboardText();
std::optional<quint64> clipboardRevision();
bool publishClipboard(const QByteArray &png, const QImage &image, QString &error,
                      std::optional<quint64> expectedRevision = std::nullopt);
bool publishClipboardText(const QByteArray &utf8, quint64 expectedRevision);
#ifdef Q_OS_MACOS
void hideHelperFromDock();
#endif
}
