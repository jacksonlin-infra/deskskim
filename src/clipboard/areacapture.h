#pragma once

#include "image.h"

#include <QDeadlineTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QVariantMap>
#include <functional>
#include <memory>

class QWidget;

namespace deskskim {

class AreaCapture : public QObject
{
#ifdef Q_OS_LINUX
  Q_OBJECT
#endif
public:
  enum class Result { Captured, Cancelled, Failed, Expired };
  using Complete = std::function<void(Result, QByteArray)>;

  explicit AreaCapture(QObject *parent = nullptr);
  ~AreaCapture() override;
  bool start(int timeoutMs, Complete complete);
  void cancel();
#ifdef Q_OS_LINUX
  bool readingSelectedRegion() const { return m_complete && m_grabbing; }
#endif

private:
  bool startPlatform();
  void processFinished(int code, QProcess::ExitStatus status);
  void finish(Result result, QByteArray bytes = {});
  bool startOverlay();

#ifdef Q_OS_LINUX
  bool startPortal();
  void closePortal(bool cancel);
  Q_SLOT void portalResponse(uint status, const QVariantMap &results);
  QString m_portalRequest;
#endif

  QProcess m_process;
  QDeadlineTimer m_deadline;
  std::unique_ptr<QTemporaryDir> m_directory;
  QWidget *m_overlay = nullptr;
  Complete m_complete;
  quint64 m_request = 0;
  bool m_grabbing = false;
  QByteArray m_output;
};

}
