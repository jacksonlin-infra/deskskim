// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "scroll/smooth_scroll.h"

#include <ApplicationServices/ApplicationServices.h>
#include <dispatch/dispatch.h>

#include <functional>
#include <memory>

//! Posts smooth scroll events on macOS from a 120 Hz timer.
/*!
The scroll state belongs to a private serial queue. Every call waits for that
queue, so no timer tick is running or can follow once stop() returns.
*/
class OSXSmoothScroll : private deskskim::scroll::ISmoothScrollHost
{
public:
  using Post = std::function<void(CGEventRef)>;
  using Locked = std::function<bool()>;

  //! Tests replace \a post and \a locked. By default they use the running session.
  explicit OSXSmoothScroll(Post post = {}, Locked locked = {});
  ~OSXSmoothScroll() override;

  OSXSmoothScroll(const OSXSmoothScroll &) = delete;
  OSXSmoothScroll &operator=(const OSXSmoothScroll &) = delete;

  //! For a controlled computer. Empty when the user turned smooth scrolling off.
  static std::unique_ptr<OSXSmoothScroll> createIfEnabled();

  //! Returns false when the caller should send a plain wheel event instead.
  bool wheel(int32_t x, int32_t y, double scaleX, double scaleY, CGEventFlags flags);
  void modifiersChanged(CGEventFlags flags);
  void stop();

private:
  void postScroll(const deskskim::scroll::SmoothStep &step) override;
  bool sessionLocked() override;

  void startTimer();
  void stopTimer();

  Post m_post;
  Locked m_locked;
  deskskim::scroll::SmoothScroll m_scroll;
  dispatch_queue_t m_queue;
  dispatch_source_t m_timer = nullptr;
};
