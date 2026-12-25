// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "output.h"
#include "pipewire_tools.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <csignal>
#include <sys/prctl.h>
#include <utility>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
const auto nativeMicrophone = QStringLiteral("deskskim-native-microphone");
constexpr auto initialRetryDelay = 250ms;
constexpr auto maximumRetryDelay = 2s;
constexpr int optionCheckMilliseconds = 100;

class PipeWireOutput : public AudioOutput
{
public:
  PipeWireOutput(QString program, QString device) : m_program(std::move(program)), m_device(std::move(device))
  {
    m_process.setStandardOutputFile(QProcess::nullDevice());
    m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    // Without this the virtual microphone would stay when this process is killed.
    for (auto *process : {&m_process, &m_loopback})
      process->setChildProcessModifier([] { ::prctl(PR_SET_PDEATHSIG, SIGKILL); });
    m_rawOption.check(m_program);
    QObject::connect(&m_process, &QProcess::started, [&] { complete(m_start, true); });
    QObject::connect(&m_process, &QProcess::finished, [&](int, QProcess::ExitStatus) {
      if (m_active && !m_retrying)
        qWarning("DeskSkim PipeWire playback exited; retrying while the audio lease is active");
      complete(m_start, false);
      complete(m_stop, true);
    });
    QObject::connect(&m_process, &QProcess::errorOccurred, [&](auto error) {
      if (error == QProcess::FailedToStart)
        complete(m_start, false);
    });
    m_deadline.setSingleShot(true);
    QObject::connect(&m_deadline, &QTimer::timeout, [&] { stop(); });
  }

  ~PipeWireOutput() override
  {
    m_start = {};
    m_stop = {};
    if (m_process.state() != QProcess::NotRunning) {
      m_process.kill();
      m_process.waitForFinished(250);
    }
    if (m_loopback.state() != QProcess::NotRunning) {
      m_loopback.kill();
      m_loopback.waitForFinished(250);
    }
  }

  bool createVirtualMicrophone()
  {
    const auto suffix = QString::number(QCoreApplication::applicationPid());
    m_device = QStringLiteral("deskskim-native-playback-") + suffix;
    const auto properties = [](const QString &name, const QString &description, const QString &kind) {
      return QString::fromUtf8(QJsonDocument(QJsonObject{
          {"node.name", name}, {"node.description", description}, {"media.class", kind}, {"priority.session", 0},
      }).toJson(QJsonDocument::Compact));
    };
    m_loopback.setStandardInputFile(QProcess::nullDevice());
    m_loopback.setStandardOutputFile(QProcess::nullDevice());
    m_loopback.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    m_loopback.start(QStandardPaths::findExecutable(QStringLiteral("pw-loopback")),
        pipeWireLoopbackArguments(properties(m_device, "DeskSkim Virtual Microphone Input", "Audio/Sink"),
                                  properties(nativeMicrophone + '-' + suffix, "DeskSkim Virtual Microphone", "Audio/Source")));
    return m_loopback.waitForStarted(800);
  }

  void start(Complete done) override
  {
    if (m_process.state() != QProcess::NotRunning) {
      done(false);
      return;
    }
    m_active = true;
    m_retrying = false;
    m_retryDelay = initialRetryDelay;
    m_start = std::move(done);
    launch(std::chrono::steady_clock::now());
  }

  void stop(Complete done = {}) override
  {
    m_active = false;
    m_deadline.stop();
    m_start = {};
    if (m_process.state() == QProcess::NotRunning) {
      if (done)
        done(true);
      return;
    }
    if (done)
      m_stop = std::move(done);
    m_process.kill();
  }

  bool write(const AudioFrame &frame, AudioTime now) override
  {
    if (!m_active || now >= m_expiry)
      return false;
    if (m_process.state() == QProcess::NotRunning && now >= m_retryAt) {
      m_retrying = true;
      launch(now);
    }
    if (m_process.state() != QProcess::Running || m_process.bytesToWrite() > 4 * pcmMaxSamples)
      return false;
    if (m_retrying && now - m_lastLaunch >= maximumRetryDelay) {
      m_retrying = false;
      m_retryDelay = initialRetryDelay;
      qInfo("DeskSkim PipeWire playback recovered");
    }
    return m_process.write(frame.samples) == frame.samples.size();
  }

  void extend(AudioTime expiry) override
  {
    m_expiry = expiry;
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(expiry - std::chrono::steady_clock::now());
    m_deadline.start(std::max(remaining, std::chrono::milliseconds(0)));
  }

private:
  void launch(AudioTime now)
  {
    m_lastLaunch = now;
    m_retryAt = now + m_retryDelay;
    if (m_retrying)
      m_retryDelay = std::min(m_retryDelay * 2, std::chrono::milliseconds(maximumRetryDelay));
    // The answer is normally there long before. If it comes too late, the retry uses it.
    if (!m_retrying)
      m_rawOption.wait(optionCheckMilliseconds);
    m_process.start(m_program, pipeWirePlaybackArguments(m_device, m_rawOption.needed()));
  }

  static void complete(Complete &callback, bool result)
  {
    if (auto done = std::exchange(callback, {}))
      done(result);
  }

  QString m_program;
  QString m_device;
  QProcess m_process;
  QProcess m_loopback;
  PipeWireRawOption m_rawOption;
  QTimer m_deadline;
  Complete m_start;
  Complete m_stop;
  bool m_active = false;
  bool m_retrying = false;
  std::chrono::milliseconds m_retryDelay = initialRetryDelay;
  AudioTime m_lastLaunch;
  AudioTime m_retryAt;
  AudioTime m_expiry;
};
}

std::unique_ptr<AudioOutput> makeAudioOutput(const QString &device)
{
  const auto program = QStandardPaths::findExecutable(QStringLiteral("pw-cat"));
  const QRegularExpression nodeName(QStringLiteral("^deskskim[-a-zA-Z0-9_.]{1,80}$"));
  if (program.isEmpty() || !nodeName.match(device).hasMatch())
    return {};
  auto output = std::make_unique<PipeWireOutput>(program, device);
  if (device == nativeMicrophone && !output->createVirtualMicrophone())
    return {};
  return output;
}

bool pipeWireToolsAvailable()
{
  return !QStandardPaths::findExecutable(QStringLiteral("pw-cat")).isEmpty() &&
         !QStandardPaths::findExecutable(QStringLiteral("pw-loopback")).isEmpty();
}

}
