// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QProcess>
#include <QString>
#include <QStringList>

// How the command line tools of different PipeWire versions are called.
namespace deskskim {

// Since PipeWire 1.4, pw-cat reads plain samples from standard input only with --raw, and takes them for a sound file
// otherwise. Older versions always read plain samples there, and refuse the option.
class PipeWireRawOption
{
public:
  ~PipeWireRawOption()
  {
    if (m_process.state() != QProcess::NotRunning) {
      m_process.kill();
      m_process.waitForFinished(250);
    }
  }

  // Asks the program itself. It answers in a few milliseconds and does not connect to PipeWire.
  void check(const QString &program)
  {
    m_process.setStandardInputFile(QProcess::nullDevice());
    m_process.setStandardOutputFile(QProcess::nullDevice());
    m_process.setStandardErrorFile(QProcess::nullDevice());
    m_process.start(program, {QStringLiteral("--raw"), QStringLiteral("--version")});
  }

  void wait(int milliseconds) { m_process.waitForFinished(milliseconds); }

  // True as long as there is no answer.
  bool needed() const
  {
    return m_process.state() != QProcess::NotRunning || m_process.error() == QProcess::FailedToStart ||
           m_process.exitStatus() != QProcess::NormalExit || m_process.exitCode() == 0;
  }

private:
  QProcess m_process;
};

inline QStringList pipeWirePlaybackArguments(const QString &device, bool raw)
{
  QStringList arguments{"--playback", "--target", device, "--latency", "20ms", "--rate", "48000",
                        "--properties", R"({"node.dont-fallback":true,"node.dont-move":true,"node.dont-reconnect":true})",
                        "--channels", "1", "--format", "s16", "-"};
  if (raw)
    arguments.insert(1, QStringLiteral("--raw"));
  return arguments;
}

inline QStringList pipeWireLoopbackArguments(const QString &captureProperties, const QString &playbackProperties)
{
  // Before PipeWire 1.4 the help lists --channel-map, but only -m works.
  return {"--name", "deskskim-native", "--channels", "1", "-m", "[ MONO ]", "--latency", "20",
          "--capture-props", captureProperties, "--playback-props", playbackProperties};
}

}
