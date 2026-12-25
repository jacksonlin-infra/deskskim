// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "platform/OSXSmoothScroll.h"

#include "gui/product/ProductSettings.h"

#include <time.h>

namespace {

using namespace deskskim::scroll;

double steadyNow()
{
  return static_cast<double>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) / NSEC_PER_SEC;
}

ScrollModifiers scrollModifiers(CGEventFlags flags)
{
  return {
      flags, (flags & kCGEventFlagMaskShift) != 0,
      (flags & (kCGEventFlagMaskCommand | kCGEventFlagMaskControl | kCGEventFlagMaskAlternate)) != 0
  };
}

void postToSystem(CGEventRef event)
{
  CGEventPost(kCGHIDEventTap, event);
}

// Only a session that is known to be unlocked and in front gets smooth events.
bool systemSessionLocked()
{
  const auto session = CGSessionCopyCurrentDictionary();
  if (session == nullptr)
    return true;
  const bool front = CFDictionaryGetValue(session, kCGSessionOnConsoleKey) == kCFBooleanTrue;
  const bool locked = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked")) == kCFBooleanTrue;
  CFRelease(session);
  return !front || locked;
}

} // namespace

OSXSmoothScroll::OSXSmoothScroll(Post post, Locked locked)
    : m_post(post ? std::move(post) : postToSystem),
      m_locked(locked ? std::move(locked) : systemSessionLocked),
      m_scroll(*this),
      m_queue(dispatch_queue_create(
          "DeskSkim smooth scrolling",
          dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0)
      ))
{
}

OSXSmoothScroll::~OSXSmoothScroll()
{
  stop();
  dispatch_release(m_queue);
}

std::unique_ptr<OSXSmoothScroll> OSXSmoothScroll::createIfEnabled()
{
  return deskskim::product::smoothScrollingEnabled() ? std::make_unique<OSXSmoothScroll>() : nullptr;
}

bool OSXSmoothScroll::wheel(int32_t x, int32_t y, double scaleX, double scaleY, CGEventFlags flags)
{
  __block bool accepted = false;
  dispatch_sync(m_queue, ^{
    accepted = m_scroll.wheel(x, y, scaleX, scaleY, scrollModifiers(flags), steadyNow());
    if (m_scroll.running())
      startTimer();
    else
      stopTimer();
  });
  return accepted;
}

void OSXSmoothScroll::modifiersChanged(CGEventFlags flags)
{
  dispatch_sync(m_queue, ^{
    m_scroll.modifiersChanged(scrollModifiers(flags));
    if (!m_scroll.running())
      stopTimer();
  });
}

void OSXSmoothScroll::stop()
{
  dispatch_sync(m_queue, ^{
    stopTimer();
    m_scroll.stop();
  });
}

void OSXSmoothScroll::postScroll(const SmoothStep &step)
{
  const auto event = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 2, step.y, step.x);
  if (event == nullptr)
    return;

  CGScrollPhase touch{};
  CGMomentumScrollPhase momentum = kCGMomentumScrollPhaseNone;
  switch (step.phase) {
  case SmoothEngine::Phase::TouchBegan:
    touch = kCGScrollPhaseBegan;
    break;
  case SmoothEngine::Phase::TouchChanged:
    touch = kCGScrollPhaseChanged;
    break;
  case SmoothEngine::Phase::TouchEnded:
    touch = kCGScrollPhaseEnded;
    break;
  case SmoothEngine::Phase::MomentumBegan:
    momentum = kCGMomentumScrollPhaseBegin;
    break;
  case SmoothEngine::Phase::MomentumChanged:
    momentum = kCGMomentumScrollPhaseContinue;
    break;
  case SmoothEngine::Phase::MomentumEnded:
    momentum = kCGMomentumScrollPhaseEnd;
    break;
  }
  CGEventSetIntegerValueField(event, kCGScrollWheelEventScrollPhase, touch);
  CGEventSetIntegerValueField(event, kCGScrollWheelEventMomentumPhase, momentum);
  CGEventSetFlags(event, step.flags);
  m_post(event);
  CFRelease(event);
}

bool OSXSmoothScroll::sessionLocked()
{
  return m_locked();
}

void OSXSmoothScroll::startTimer()
{
  if (m_timer != nullptr)
    return;

  // A strict timer keeps its rate while the application is in the background.
  const auto interval = static_cast<uint64_t>(NSEC_PER_SEC / kTicksPerSecond);
  m_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, m_queue);
  dispatch_source_set_timer(
      m_timer, dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(interval)), interval, NSEC_PER_MSEC / 2
  );
  dispatch_source_set_event_handler(m_timer, ^{
    if (!m_scroll.tick(steadyNow()))
      stopTimer();
  });
  dispatch_resume(m_timer);
}

void OSXSmoothScroll::stopTimer()
{
  if (m_timer == nullptr)
    return;
  dispatch_source_cancel(m_timer);
  dispatch_release(m_timer);
  m_timer = nullptr;
}
