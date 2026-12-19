#pragma once

#include "image.h"

class QIODevice;

namespace deskskim {

enum class CodecOutput { Png, Pixels, Dimensions };
struct CodecResult
{
  QSize size;
  QByteArray png;
  QImage pixels;
};

int imageCodecWorker(QIODevice &input, QIODevice &output, CodecOutput format);
CodecResult runImageCodec(const QByteArray &input, CodecOutput format);

}
