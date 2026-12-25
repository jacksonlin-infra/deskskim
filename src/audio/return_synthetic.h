// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Stand-ins for the two ends: a tone instead of the sound of this computer, and an output nobody hears.
#pragma once

#include "return_output.h"

#include <functional>

namespace deskskim {

// Set by tests, on either side to 1. With 2 the capture waits for a user who never answers.
inline constexpr char returnSyntheticVariable[] = "DESKSKIM_RETURN_SYNTHETIC";

inline constexpr double returnToneHz = 997;

std::unique_ptr<ReturnCapture> makeSyntheticReturnCapture();
std::unique_ptr<ReturnCapture> makeStuckReturnCapture();
// The observer sees what would have been played, on the thread of the output.
std::unique_ptr<ReturnOutput> makeSilentReturnOutput(std::function<void(const float *, int samples)> observer = {});

}
