// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_state.h"
#include "return_tap.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#if __has_include(<CoreAudio/AudioHardwareTapping.h>)
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#define DESKSKIM_CAN_TAP
#endif

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QSaveFile>
#include <cmath>
#include <libproc.h>
#include <mach/mach_time.h>
#include <optional>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#ifdef DESKSKIM_CAN_TAP
// Not every macOS this runs on has these. Without the attribute that depends on the deployment target of the build, and
// a program that needs them, the core included, would not even start on an older one.
extern "C" OSStatus AudioHardwareCreateProcessTap(CATapDescription *, AudioObjectID *) __attribute__((weak_import));
extern "C" OSStatus AudioHardwareDestroyProcessTap(AudioObjectID) __attribute__((weak_import));
#pragma clang diagnostic ignored "-Wunguarded-availability-new" // supported() is asked first
#endif

namespace deskskim {
namespace {
using namespace std::chrono_literals;

constexpr double toneHz = 440;
constexpr float toneLevel = 0.003f, heardLevel = 0.001f; // about -50 dB: hardly audible if it does reach the speakers
constexpr int toneBufferSamples = returnRate / 100;

template <typename T> bool get(AudioObjectID object, AudioObjectPropertySelector selector, T &value)
{
  const AudioObjectPropertyAddress address{selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  UInt32 size = sizeof(value);
  return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr;
}

AudioStreamBasicDescription stereo(double rate)
{
  return {rate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0};
}

// The time of the device is that of the computer without its sleep, the one of the sink includes it.
qint64 steadyNs(const AudioTimeStamp *time) noexcept
{
  static const mach_timebase_info_data_t base = [] {
    mach_timebase_info_data_t value;
    mach_timebase_info(&value);
    return value;
  }();
  const auto now = std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count();
  if (!(time->mFlags & kAudioTimeStampHostTimeValid))
    return now;
  const auto ago = qint64(mach_absolute_time()) - qint64(time->mHostTime);
  return now - ago * qint64(base.numer) / qint64(base.denom);
}

#ifdef DESKSKIM_CAN_TAP
std::string folderOf(pid_t pid)
{
  char path[PROC_PIDPATHINFO_MAXSIZE];
  if (proc_pidpath(pid, path, sizeof(path)) <= 0)
    return {};
  const std::string text(path);
  return text.substr(0, text.rfind('/') + 1);
}

// The programs of this copy of DeskSkim, all in one folder. Its receiver plays the shared microphone for the programs
// here; captured, it would bring the user's voice back to them. It asks the system for its output when it starts, long
// before it plays anything, and from then on it is in the list of the system, which tells everyone about it.
NSArray<NSNumber *> *ownPrograms()
{
  NSMutableArray<NSNumber *> *result = [NSMutableArray array];
  const AudioObjectPropertyAddress address{kAudioHardwarePropertyProcessObjectList, kAudioObjectPropertyScopeGlobal,
                                           kAudioObjectPropertyElementMain};
  UInt32 size = 0;
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr)
    return nil;
  std::vector<AudioObjectID> objects(size / sizeof(AudioObjectID) + 16); // some may join in between
  size = UInt32(objects.size() * sizeof(AudioObjectID));
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, objects.data()) != noErr)
    return nil;
  objects.resize(size / sizeof(AudioObjectID));
  const auto folder = folderOf(getpid());
  if (folder.empty())
    return nil;
  for (const auto object : objects) {
    if (pid_t pid = 0; get(object, kAudioProcessPropertyPID, pid) && folderOf(pid) == folder)
      [result addObject:@(object)];
  }
  return result;
}

// One tap with the device that reads it. Everything in it is private to this process, so the system removes it, and
// with it the mute, however the process ends.
class Tap
{
public:
  ~Tap() { close(); }

  bool open(CATapDescription *description)
  {
    if (!description)
      return false;
    m_description = description;
    description.name = @"DeskSkim";
    description.privateTap = YES;
    description.muteBehavior = CATapMutedWhenTapped;
    if (failed("tap", AudioHardwareCreateProcessTap(description, &m_tap)))
      return false;
    AudioStreamBasicDescription format{};
    if (!get(m_tap, kAudioTapPropertyFormat, format) || format.mFormatID != kAudioFormatLinearPCM ||
        !(format.mFormatFlags & kAudioFormatFlagIsFloat) || format.mBitsPerChannel != 32) {
      qWarning("DeskSkim cannot use the format of the sound of this computer");
      return false;
    }
    m_planar = format.mFormatFlags & kAudioFormatFlagIsNonInterleaved;

    // Only the tap: nothing here depends on the output device.
    NSDictionary *composition = @{
      @kAudioAggregateDeviceNameKey : @"DeskSkim",
      @kAudioAggregateDeviceUIDKey : NSUUID.UUID.UUIDString,
      @kAudioAggregateDeviceIsPrivateKey : @YES,
      @kAudioAggregateDeviceTapAutoStartKey : @NO,
      @kAudioAggregateDeviceTapListKey : @[ @{
        @kAudioSubTapUIDKey : description.UUID.UUIDString,
        @kAudioSubTapDriftCompensationKey : @NO,
      } ],
    };
    if (failed("device", AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)composition, &m_device)))
      return false;
    if (!get(m_device, kAudioDevicePropertyNominalSampleRate, m_rate) || m_rate <= 0)
      m_rate = format.mSampleRate;
    if (m_rate <= 0)
      return false;
    if (m_rate != returnRate) {
      const auto from = stereo(m_rate), to = stereo(returnRate);
      if (failed("converter", AudioConverterNew(&from, &to, &m_converter)))
        return false;
      m_converted.resize(std::size_t(std::ceil(maximumSamples * returnRate / m_rate) + 64) * 2);
    }
    m_mix.resize(std::size_t(maximumSamples) * 2);
    const AudioObjectPropertyAddress buffer{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal,
                                            kAudioObjectPropertyElementMain};
    const auto samples = UInt32(m_rate / 100);
    AudioObjectSetPropertyData(m_device, &buffer, 0, nullptr, sizeof(samples), &samples); // otherwise the default
    return true;
  }

  bool start(ReturnCaptureSink &sink)
  {
    m_framer.reset(sink);
    m_convertedNs = 0;
    return !failed("reader", AudioDeviceCreateIOProcID(m_device, read, this, &m_proc)) &&
           !failed("start", AudioDeviceStart(m_device, m_proc));
  }

  void close()
  {
    if (m_proc) { // ends the mute
      AudioDeviceStop(m_device, m_proc);
      AudioDeviceDestroyIOProcID(m_device, m_proc);
    }
    if (m_device != kAudioObjectUnknown)
      AudioHardwareDestroyAggregateDevice(m_device);
    if (m_tap != kAudioObjectUnknown)
      AudioHardwareDestroyProcessTap(m_tap);
    if (m_converter)
      AudioConverterDispose(m_converter);
    m_proc = nullptr;
    m_device = m_tap = kAudioObjectUnknown;
    m_converter = nullptr;
    m_description = nil;
  }

  // Not while the system may call back: see close().
  AudioObjectID device() const { return m_device; }
  double rate() const { return m_rate; }

  bool exclude(NSArray<NSNumber *> *programs)
  {
    if (!programs)
      return false;
    if ([m_description.processes isEqualToArray:programs])
      return true;
    m_description.processes = programs;
    const AudioObjectPropertyAddress address{kAudioTapPropertyDescription, kAudioObjectPropertyScopeGlobal,
                                             kAudioObjectPropertyElementMain};
    CATapDescription *description = m_description;
    return !failed("exclusion", AudioObjectSetPropertyData(m_tap, &address, 0, nullptr, sizeof(description), &description));
  }

private:
  static constexpr int maximumSamples = 8192;

  static bool failed(const char *what, OSStatus status)
  {
    if (status != noErr)
      qWarning("DeskSkim cannot capture the sound of this computer (%s: %d)", what, int(status));
    return status != noErr;
  }

  // On the real-time thread of the device.
  static OSStatus read(AudioObjectID, const AudioTimeStamp *, const AudioBufferList *input, const AudioTimeStamp *time,
                       AudioBufferList *, const AudioTimeStamp *, void *self) noexcept
  {
    static_cast<Tap *>(self)->receive(*input, time);
    return noErr;
  }

  void receive(const AudioBufferList &input, const AudioTimeStamp *time) noexcept
  {
    if (!input.mNumberBuffers)
      return;
    // One interleaved buffer, or one for each channel.
    const auto &last = input.mBuffers[input.mNumberBuffers - 1];
    const auto channels = std::max<UInt32>(1, last.mNumberChannels);
    const auto total = int(last.mDataByteSize / sizeof(float) / channels);
    const auto *right = static_cast<const float *>(last.mData);
    const auto *left = right;
    if (!right)
      return;
    if (m_planar && input.mNumberBuffers >= 2) {
      const auto &first = input.mBuffers[input.mNumberBuffers - 2];
      if (first.mData && first.mDataByteSize >= last.mDataByteSize)
        left = static_cast<const float *>(first.mData);
    }
    const int second = channels > 1 && left == right ? 1 : 0;
    const auto begin = steadyNs(time);
    for (int done = 0; done < total;) {
      const int count = std::min(total - done, maximumSamples);
      for (int i = 0; i < count; ++i) {
        const auto at = std::size_t(done + i) * channels;
        m_mix[2 * std::size_t(i)] = left[at];
        m_mix[2 * std::size_t(i) + 1] = right[at + second];
      }
      deliver(count, begin + qint64(done * 1e9 / m_rate));
      done += count;
    }
  }

  void deliver(int count, qint64 ns) noexcept
  {
    if (!m_converter) {
      m_framer.add(m_mix.data(), count, ns);
      return;
    }
    m_feed = UInt32(count);
    auto produced = UInt32(m_converted.size() / 2);
    AudioBufferList out{1, {{2, produced * 8, m_converted.data()}}};
    AudioConverterFillComplexBuffer(m_converter, feed, this, &produced, &out, nullptr);
    if (!produced)
      return;
    // The converter gives back a little more or less than it was given, but its result is continuous, and so is the time,
    // unless the device itself has skipped.
    if (std::llabs(m_convertedNs - ns) > 20'000'000)
      m_convertedNs = ns;
    m_framer.add(m_converted.data(), int(produced), m_convertedNs);
    m_convertedNs += qint64(produced) * 1'000'000'000 / returnRate;
    m_convertedNs += (ns + qint64(count * 1e9 / m_rate) - m_convertedNs) / 64;
  }

  static OSStatus feed(AudioConverterRef, UInt32 *packets, AudioBufferList *data, AudioStreamPacketDescription **,
                       void *user) noexcept
  {
    auto &self = *static_cast<Tap *>(user);
    *packets = std::exchange(self.m_feed, 0);
    if (!*packets)
      return 1; // no more for now; the converter keeps its state
    data->mBuffers[0] = {2, *packets * 8, self.m_mix.data()};
    return noErr;
  }

  CATapDescription *m_description = nil;
  AudioObjectID m_tap = kAudioObjectUnknown, m_device = kAudioObjectUnknown;
  AudioDeviceIOProcID m_proc = nullptr;
  AudioConverterRef m_converter = nullptr;
  double m_rate = 0;
  bool m_planar = false;
  std::vector<float> m_mix, m_converted;
  UInt32 m_feed = 0;
  qint64 m_convertedNs = 0;
  ReturnFramer m_framer;
};

// Remembers whether something was heard.
struct Ear final : ReturnCaptureSink
{
  void captured(const qint16 *pcm, qint64) noexcept override
  {
    for (int i = 0; i < returnFrameValues; ++i) {
      if (std::abs(int(pcm[i])) >= int(heardLevel * 32767))
        heard = true;
    }
  }
  std::atomic_bool heard{false};
};
#endif

// The system keeps the permission for DeskSkim.app and tells one version from another by this. Signed ad hoc, every
// build is another program to it.
QByteArray identity()
{
  QByteArray result;
  @autoreleasepool {
    // Of this program too: it is inside the app.
    NSURL *url = NSBundle.mainBundle.bundleIdentifier ? NSBundle.mainBundle.bundleURL : NSBundle.mainBundle.executableURL;
    SecStaticCodeRef code = nullptr;
    SecRequirementRef requirement = nullptr;
    CFStringRef text = nullptr;
    if (url && SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &code) == errSecSuccess &&
        SecCodeCopyDesignatedRequirement(code, kSecCSDefaultFlags, &requirement) == errSecSuccess &&
        SecRequirementCopyString(requirement, kSecCSDefaultFlags, &text) == errSecSuccess)
      result = QString::fromCFString(text).toUtf8();
    for (const CFTypeRef object : {CFTypeRef(code), CFTypeRef(requirement), CFTypeRef(text)}) {
      if (object)
        CFRelease(object);
    }
  }
  return result;
}

class MacTap final : public ReturnTap
{
public:
  bool supported() const override
  {
#ifdef DESKSKIM_CAN_TAP
    // Not @available, which a build for a newer macOS leaves out.
    return [NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:{14, 2, 0}] &&
           AudioHardwareCreateProcessTap != nullptr && AudioHardwareDestroyProcessTap != nullptr &&
           NSClassFromString(@"CATapDescription");
#else
    return false;
#endif
  }

  bool allowed() override
  {
    QFile file(m_memory);
    const auto own = identity();
    return !own.isEmpty() && file.open(QIODevice::ReadOnly) && file.read(4096) == own;
  }

  bool remember(bool allowed) override
  {
    if (!allowed)
      return !QFile::exists(m_memory) || QFile::remove(m_memory);
    const auto own = identity();
    QSaveFile file(m_memory);
    return !own.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(own) == own.size() && file.commit();
  }

#ifdef DESKSKIM_CAN_TAP
  ~MacTap() override { close(); }

  bool open() override
  {
    @autoreleasepool {
      // First, so that nothing is missed between looking and listening.
      listen(kAudioObjectSystemObject, kAudioHardwarePropertyProcessObjectList, m_programs);
      listen(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, m_moved);
      listen(kAudioObjectSystemObject, kAudioHardwarePropertyServiceRestarted, m_restarted);
      m_programs = m_moved = m_restarted = false;
      m_output = kAudioObjectUnknown;
      if (!get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, m_output) ||
          m_output == kAudioObjectUnknown)
        return false;
      NSArray<NSNumber *> *programs = ownPrograms();
      if (!programs)
        return false;
      if (!m_tap.open([[NSClassFromString(@"CATapDescription") alloc] initStereoGlobalTapButExcludeProcesses:programs]))
        return false;
      listen(m_tap.device(), kAudioDevicePropertyNominalSampleRate, m_moved);
      return true;
    }
  }

  bool start(ReturnCaptureSink &sink) override { return m_tap.start(sink); }

  bool keep() override
  {
    @autoreleasepool {
      if (m_restarted)
        return false;
      if (m_moved.exchange(false)) {
        AudioObjectID output = kAudioObjectUnknown;
        double rate = 0;
        if (!get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, output) || output != m_output ||
            !get(m_tap.device(), kAudioDevicePropertyNominalSampleRate, rate) || rate != m_tap.rate())
          return false;
      }
      return !m_programs.exchange(false) || m_tap.exclude(ownPrograms());
    }
  }

  void close() override
  {
    @autoreleasepool {
      m_tap.close();
      for (const auto &listener : m_listeners)
        AudioObjectRemovePropertyListenerBlock(listener.object, &listener.address, m_events, listener.block);
      m_listeners.clear();
      dispatch_sync(m_events, ^{
      });
    }
  }

  Heard trial() override
  {
    if (m_memory.isEmpty()) {
      qWarning("DeskSkim needs %s to remember the answer", returnStateVariable);
      return Heard::Nothing;
    }
    @autoreleasepool {
      // Captured by its own process a sound may well arrive without the permission.
      QProcess tone;
      const auto end = qScopeGuard([&tone] {
        tone.closeWriteChannel();
        if (!tone.waitForFinished(1000)) {
          tone.kill();
          tone.waitForFinished(1000);
        }
      });
      tone.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(returnToneArgument)});
      // It says when its device is running, for Bluetooth after some seconds.
      if (!tone.waitForStarted(3000) || !tone.waitForReadyRead(8000))
        return Heard::Nothing;
      const auto pid = pid_t(tone.processId());
      const AudioObjectPropertyAddress address{kAudioHardwarePropertyTranslatePIDToProcessObject,
                                               kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
      AudioObjectID program = kAudioObjectUnknown;
      UInt32 size = sizeof(program);
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(pid), &pid, &size, &program) != noErr ||
          program == kAudioObjectUnknown)
        return Heard::Nothing;
      Ear ear;
      Tap tap;
      if (!tap.open([[NSClassFromString(@"CATapDescription") alloc] initStereoMixdownOfProcesses:@[ @(program) ]]) ||
          !tap.start(ear))
        return Heard::Nothing;
      // Only now: the user may have been looking at the question of the system for a while.
      tone.write("1");
      tone.waitForBytesWritten(1000);
      for (int i = 0; i < 75 && !ear.heard; ++i)
        std::this_thread::sleep_for(20ms);
      tap.close();
      return ear.heard ? Heard::Sound : tone.state() == QProcess::Running ? Heard::Silence : Heard::Nothing;
    }
  }

private:
  using Block = void (^)(UInt32, const AudioObjectPropertyAddress *);
  struct Listener
  {
    AudioObjectID object;
    AudioObjectPropertyAddress address;
    Block block;
  };

  void listen(AudioObjectID object, AudioObjectPropertySelector selector, std::atomic_bool &flag)
  {
    auto *happened = &flag;
    const Listener listener{object,
                            {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
                            ^(UInt32, const AudioObjectPropertyAddress *) {
                              *happened = true;
                              changed();
                            }};
    if (AudioObjectAddPropertyListenerBlock(object, &listener.address, m_events, listener.block) == noErr)
      m_listeners.push_back(listener);
  }

  Tap m_tap;
  dispatch_queue_t m_events = dispatch_queue_create("DeskSkim audio events", DISPATCH_QUEUE_SERIAL);
  std::vector<Listener> m_listeners;
  AudioObjectID m_output = kAudioObjectUnknown;
  std::atomic_bool m_programs{false}, m_moved{false}, m_restarted{false};
#else
  bool open() override { return false; }
  bool start(ReturnCaptureSink &) override { return false; }
  bool keep() override { return false; }
  void close() override {}
  Heard trial() override { return Heard::Nothing; }

private:
#endif
  const QString m_memory = returnAllowedPath(qEnvironmentVariable(returnStateVariable));
};

struct Tone
{
  static void fill(void *user, AudioQueueRef queue, AudioQueueBufferRef buffer)
  {
    auto &self = *static_cast<Tone *>(user);
    auto *out = static_cast<float *>(buffer->mAudioData);
    for (int i = 0; i < toneBufferSamples; ++i, ++self.sample) {
      const auto value = self.on ? toneLevel * std::sin(2 * M_PI * toneHz * double(self.sample) / returnRate) : 0;
      out[2 * i] = out[2 * i + 1] = float(value);
    }
    buffer->mAudioDataByteSize = toneBufferSamples * 8;
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
  }
  std::atomic_bool on{false};
  qint64 sample = 0;
};
}

std::unique_ptr<ReturnTap> makeMacReturnTap()
{
  return std::make_unique<MacTap>();
}

int playReturnTone()
{
  Tone tone;
  AudioQueueRef queue = nullptr;
  const auto format = stereo(returnRate);
  if (AudioQueueNewOutput(&format, Tone::fill, &tone, nullptr, nullptr, 0, &queue) != noErr)
    return ReturnExitUsage;
  for (int i = 0; i < 3; ++i) {
    AudioQueueBufferRef buffer = nullptr;
    if (AudioQueueAllocateBuffer(queue, toneBufferSamples * 8, &buffer) != noErr)
      return ReturnExitUsage;
    Tone::fill(&tone, queue, buffer);
  }
  if (AudioQueueStart(queue, nullptr) != noErr)
    return ReturnExitUsage;
  if (::write(STDOUT_FILENO, "1", 1) != 1)
    return ReturnExitUsage;
  // Never for long, whatever happens to the program that started it.
  char order = 0;
  if (::read(STDIN_FILENO, &order, 1) == 1) {
    tone.on = true;
    pollfd parent{STDIN_FILENO, POLLIN, 0};
    ::poll(&parent, 1, 3000);
  }
  AudioQueueDispose(queue, true);
  return ReturnExitNormal;
}

}
