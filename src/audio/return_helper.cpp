// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_helper.h"

#include "return_state.h"

#include <QCoreApplication>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QTimer>
#include <atomic>

namespace deskskim {
namespace {
// For what the program cannot say itself.
void report(const QString &path, ReturnState state)
{
  const auto name = returnStateName(state);
  QSaveFile file(path);
  if (!path.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(name.toLatin1()) > 0)
    file.commit();
  // Last, so that whoever reads this finds the same in the file.
  qInfo("DeskSkim event: return-%s", qPrintable(name));
}
}

struct ReturnHelper::State
{
  std::atomic_uint64_t serial{0};
  QPointer<QProcess> child;
  QString path;

  bool stop()
  {
    const auto old = child;
    child.clear();
    if (!old)
      return false;
    // It gives the sound back to the speakers first. If that takes too long, the system does it when the program ends.
    old->closeWriteChannel();
    QTimer::singleShot(1000, old, [old] {
      if (old && old->state() != QProcess::NotRunning)
        old->kill();
    });
    return true;
  }
};

ReturnHelper::ReturnHelper() : m_state(std::make_shared<State>()) {}
ReturnHelper::~ReturnHelper() { stop(); }

void ReturnHelper::start(QString host, quint16 port, QString certificate, const QByteArray &fingerprint, QByteArray token,
                         QString statePath)
{
  auto *app = QCoreApplication::instance();
  if (!app || fingerprint.size() != 32 || token.size() != 32)
    return;
  const auto state = m_state;
  const auto serial = ++state->serial;
  QStringList args{std::move(host), QString::number(port), std::move(certificate), QString::fromLatin1(fingerprint.toHex())};
  QMetaObject::invokeMethod(app, [app, state, serial, args = std::move(args), token = std::move(token),
                                  path = std::move(statePath)]() mutable {
    if (state->serial != serial)
      return;
    state->stop();
    auto *process = new QProcess(app);
    state->child = process;
    state->path = path;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QLatin1String(returnStateVariable), path);
    process->setProcessEnvironment(environment);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    QObject::connect(process, &QProcess::finished, process, [state, process](int code, QProcess::ExitStatus status) {
      // After any other end the program has written the state itself, or it was stopped from here.
      if (state->child == process && (status != QProcess::NormalExit || code == ReturnExitUsage || code > ReturnExitUnsupported)) {
        qWarning("DeskSkim audio sender ended unexpectedly (%d)", code);
        report(state->path, ReturnState::Failed);
      }
      process->deleteLater();
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [state, process](auto error) {
      if (error != QProcess::FailedToStart)
        return;
      if (state->child == process)
        report(state->path, ReturnState::Failed);
      process->deleteLater();
    });
    process->start(QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-audio-sender"), args);
    process->write(token);
    token.fill('\0');
  }, Qt::QueuedConnection);
}

void ReturnHelper::stop()
{
  const auto state = m_state;
  const auto serial = ++state->serial;
  if (auto *app = QCoreApplication::instance()) {
    QMetaObject::invokeMethod(app, [state, serial] {
      if (state->serial == serial && state->stop())
        report(state->path, ReturnState::Disconnected);
    }, Qt::QueuedConnection);
  }
}

}
