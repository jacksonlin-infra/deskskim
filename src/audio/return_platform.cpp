// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_device.h"
#include "return_synthetic.h"
#include "return_tap.h"

namespace deskskim {

std::unique_ptr<ReturnCapture> makeReturnCapture()
{
  if (qEnvironmentVariableIntValue(returnSyntheticVariable) == 1)
    return makeSyntheticReturnCapture();
  if (qEnvironmentVariableIntValue(returnSyntheticVariable) == 2)
    return makeStuckReturnCapture();
#ifdef Q_OS_MACOS
  return makeReturnRecorder(makeMacReturnTap());
#elif defined(Q_OS_LINUX)
  return makeReturnRecorder(makePipeWireReturnTap());
#else
  return {};
#endif
}

std::unique_ptr<ReturnOutput> makeReturnOutput()
{
  if (qEnvironmentVariableIntValue(returnSyntheticVariable) == 1)
    return makeSilentReturnOutput();
#ifdef Q_OS_WIN
  return makeReturnPlayer(openWindowsReturnDevice());
#else
  return {};
#endif
}

}
