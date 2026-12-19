// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "helper.h"

#include <QCoreApplication>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <atomic>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace deskskim {

struct AudioHelper::State
{
  std::atomic_uint64_t serial{0};
  QPointer<QProcess> child;

  void stop()
  {
    if (auto childToStop = child) {
      child.clear();
      childToStop->closeWriteChannel();
      QTimer::singleShot(250, childToStop, [childToStop] {
        if (childToStop && childToStop->state() != QProcess::NotRunning)
          childToStop->kill();
      });
    }
  }
};

AudioHelper::AudioHelper() : m_state(std::make_shared<State>()) {}
AudioHelper::~AudioHelper() { stop(); }

void AudioHelper::start(QString host, quint16 port, QString certificate, const QByteArray &fingerprint, QByteArray token)
{
  const auto device = qEnvironmentVariable("DESKSKIM_AUDIO_OUTPUT");
  auto *app = QCoreApplication::instance();
  if (!app || device.isEmpty() || fingerprint.size() != 32 || token.size() != 32)
    return;
  const auto state = m_state;
  const auto serial = ++state->serial;
  QStringList args{std::move(host), QString::number(port), std::move(certificate),
                   QString::fromLatin1(fingerprint.toHex()), device};
  QMetaObject::invokeMethod(app, [app, state, serial, args = std::move(args), token = std::move(token)]() mutable {
    if (state->serial != serial)
      return;
    state->stop();
    auto *process = new QProcess(app);
    state->child = process;
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    QObject::connect(process, &QProcess::finished, process, [process](int code, QProcess::ExitStatus status) {
      if (code || status != QProcess::NormalExit)
        qWarning("DeskSkim audio receiver exited (%d)", code);
      process->deleteLater();
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [process](auto error) {
      if (error == QProcess::FailedToStart) {
        qWarning("DeskSkim audio receiver unavailable");
        process->deleteLater();
      }
    });
    auto executable = QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-audio-receiver");
#ifdef Q_OS_WIN
    executable += QStringLiteral(".exe");
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *options) {
      options->flags |= CREATE_NO_WINDOW;
    });
#endif
    process->start(executable, args);
    process->write(token);
    token.fill('\0');
  }, Qt::QueuedConnection);
}

void AudioHelper::stop()
{
  const auto state = m_state;
  const auto serial = ++state->serial;
  if (auto *app = QCoreApplication::instance()) {
    QMetaObject::invokeMethod(app, [state, serial] {
      if (state->serial == serial)
        state->stop();
    }, Qt::QueuedConnection);
  }
}

}
