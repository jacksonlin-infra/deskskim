#pragma once

#include "clipboardsession.h"

namespace deskskim {

class DesktopCapture
{
public:
  DesktopCapture();
  ~DesktopCapture();
  void start(ClipboardCapture request, bool returnImage = false);
  void cancel();
  std::optional<ClipboardCapture> takeResult(QByteArray *image = nullptr);

private:
  struct State;
  std::shared_ptr<State> m_state;
};

}
