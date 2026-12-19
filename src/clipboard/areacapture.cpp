#include "areacapture.h"

#include <QCursor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <utility>

#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QUrl>
#include <QUuid>
#endif

namespace deskskim {
namespace {
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
class RegionOverlay : public QWidget
{
public:
  RegionOverlay(QPixmap screenshot, const QRect &geometry, std::function<void(QImage)> selected)
    : m_screenshot(std::move(screenshot)), m_selected(std::move(selected))
  {
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setGeometry(geometry);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::CrossCursor);
  }

protected:
  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_Escape)
      m_selected({});
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() != Qt::LeftButton)
      return;
    m_origin = event->position().toPoint();
    m_region = {m_origin, m_origin};
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    m_region = QRect(m_origin, event->position().toPoint()).normalized().intersected(rect());
    update();
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (event->button() != Qt::LeftButton)
      return;
    mouseMoveEvent(event);
    if (m_region.width() < 2 || m_region.height() < 2)
      return;
    const auto scale = m_screenshot.devicePixelRatio();
    const QRect extent(qRound(m_region.x() * scale), qRound(m_region.y() * scale),
                       qRound(m_region.width() * scale), qRound(m_region.height() * scale));
    m_selected(m_screenshot.copy(extent).toImage());
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.drawPixmap(0, 0, m_screenshot);
    QRegion shade(rect());
    shade -= m_region;
    painter.setClipRegion(shade);
    painter.fillRect(rect(), QColor(0, 0, 0, 110));
    painter.setClipping(false);
    painter.setPen(Qt::white);
    painter.drawRect(m_region);
  }

private:
  QPixmap m_screenshot;
  std::function<void(QImage)> m_selected;
  QPoint m_origin;
  QRect m_region;
};
#endif

#ifdef Q_OS_LINUX
const auto portal = QStringLiteral("org.freedesktop.portal.Desktop");
const auto requestInterface = QStringLiteral("org.freedesktop.portal.Request");
#endif
}

AreaCapture::AreaCapture(QObject *parent) : QObject(parent)
{
  // slurp reads rectangle declarations from a non-terminal stdin until EOF.
  m_process.setStandardInputFile(QProcess::nullDevice());
  connect(&m_process, &QProcess::finished, this, &AreaCapture::processFinished);
  connect(&m_process, &QProcess::errorOccurred, this, [this](auto error) {
    if (error == QProcess::FailedToStart)
      finish(Result::Failed);
  });
  connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
    const auto limit = m_grabbing ? maxEncodedBytes : 1024;
    m_output.append(m_process.read(limit + 1 - m_output.size()));
    if (m_output.size() > limit)
      finish(Result::Failed);
  });
}

AreaCapture::~AreaCapture()
{
  m_complete = {};
#ifdef Q_OS_LINUX
  closePortal(true);
#endif
  delete m_overlay;
  if (m_process.state() != QProcess::NotRunning) {
    m_process.kill();
    m_process.waitForFinished(500);
  }
}

bool AreaCapture::start(int timeoutMs, Complete complete)
{
  if (m_complete || m_process.state() != QProcess::NotRunning || timeoutMs <= 0 || timeoutMs > 120000)
    return false;
  m_complete = std::move(complete);
  m_deadline = QDeadlineTimer(timeoutMs);
  m_output.clear();
  m_grabbing = false;
  const auto request = ++m_request;
  if (!startPlatform()) {
    m_complete = {};
    return false;
  }
  QTimer::singleShot(timeoutMs, this, [this, request] {
    if (m_request == request)
      finish(Result::Expired);
  });
  return true;
}

bool AreaCapture::startOverlay()
{
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
  auto *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen || !allowedSize((screen->geometry().size() * screen->devicePixelRatio())))
    return false;
  auto snapshot = screen->grabWindow(0);
  if (snapshot.isNull())
    return false;
  m_overlay = new RegionOverlay(std::move(snapshot), screen->geometry(), [this](const QImage &image) {
    if (image.isNull()) {
      finish(Result::Cancelled);
      return;
    }
    QString error;
    const auto png = encodePng(image, error);
    finish(png.isEmpty() ? Result::Failed : Result::Captured, png);
  });
  m_overlay->show();
  m_overlay->activateWindow();
  m_overlay->setFocus();
  return true;
#else
  return false;
#endif
}

bool AreaCapture::startPlatform()
{
#ifdef Q_OS_WIN
  return startOverlay();
#elif defined(Q_OS_MACOS)
  m_directory = std::make_unique<QTemporaryDir>();
  if (!m_directory->isValid())
    return false;
  m_process.start("/usr/sbin/screencapture", {"-i", "-s", "-x", "-t", "png", m_directory->filePath("region.png")});
#elif defined(Q_OS_LINUX)
  // The Waynergy helper runs a QCoreApplication. It connects to Wayland
  // directly, so there is no Qt GUI platform initialized in that process.
  const auto platform = qobject_cast<QGuiApplication *>(QCoreApplication::instance())
      ? QGuiApplication::platformName()
      : (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") ? QStringLiteral("wayland") : QString());
  if (platform == QStringLiteral("xcb"))
    return startOverlay();
  if (!platform.startsWith(QStringLiteral("wayland")))
    return false;
  if (qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':').contains(QStringLiteral("GNOME"), Qt::CaseInsensitive))
    return startPortal();
  // The dimmed exterior still shows the selection without painting over its edges.
  m_process.start("slurp", {"-c", "#00000000", "-w", "0"});
#else
  return false;
#endif
  return true;
}

#ifdef Q_OS_LINUX
bool AreaCapture::startPortal()
{
  auto bus = QDBusConnection::sessionBus();
  if (!bus.isConnected())
    return false;
  const auto token = QUuid::createUuid().toString(QUuid::Id128);
  auto sender = bus.baseService().mid(1).replace('.', '_');
  m_portalRequest = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
  if (!bus.connect(portal, m_portalRequest, requestInterface, QStringLiteral("Response"), this,
                   SLOT(portalResponse(uint,QVariantMap)))) {
    m_portalRequest.clear();
    return false;
  }
  auto request = QDBusMessage::createMethodCall(portal, QStringLiteral("/org/freedesktop/portal/desktop"),
                                              QStringLiteral("org.freedesktop.portal.Screenshot"),
                                              QStringLiteral("Screenshot"));
  request << QString() << QVariantMap{{QStringLiteral("handle_token"), token}, {QStringLiteral("interactive"), true}};
  auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(request), this);
  const auto requestId = m_request;
  connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, requestId] {
    const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
    watcher->deleteLater();
    if (requestId == m_request && !m_portalRequest.isEmpty() &&
        (reply.isError() || reply.value().path() != m_portalRequest))
      finish(Result::Failed);
  });
  return true;
}

void AreaCapture::closePortal(bool cancel)
{
  const auto path = std::exchange(m_portalRequest, {});
  if (path.isEmpty())
    return;
  auto bus = QDBusConnection::sessionBus();
  bus.disconnect(portal, path, requestInterface, QStringLiteral("Response"), this,
                 SLOT(portalResponse(uint,QVariantMap)));
  if (cancel)
    bus.send(QDBusMessage::createMethodCall(portal, path, requestInterface, QStringLiteral("Close")));
}

void AreaCapture::portalResponse(uint status, const QVariantMap &results)
{
  closePortal(false);
  if (status != 0) {
    finish(status == 1 ? Result::Cancelled : Result::Failed);
    return;
  }
  const QUrl uri(results.value(QStringLiteral("uri")).toString());
  QString error;
  auto png = uri.isLocalFile() && uri.host().isEmpty() ? loadFile(uri.toLocalFile(), error) : QByteArray{};
  if (!png.startsWith("\x89PNG\r\n\x1a\n") || decodeImage(png, error).isNull()) {
    finish(Result::Failed);
    return;
  }
  finish(Result::Captured, std::move(png));
}
#endif

void AreaCapture::processFinished(int code, QProcess::ExitStatus status)
{
  if (!m_complete)
    return;
  if (m_deadline.hasExpired()) {
    finish(Result::Expired);
    return;
  }
  if (code != 0 || status != QProcess::NormalExit) {
    finish(!m_grabbing && status == QProcess::NormalExit ? Result::Cancelled : Result::Failed);
    return;
  }
#ifdef Q_OS_MACOS
  QString error;
  auto png = loadFile(m_directory->filePath("region.png"), error);
  if (png.isEmpty()) {
    finish(Result::Cancelled);
    return;
  }
#else
  if (!m_grabbing) {
    const auto geometry = QString::fromUtf8(m_output).trimmed();
    static const QRegularExpression region(QStringLiteral("^-?\\d{1,6},-?\\d{1,6} \\d{1,6}x\\d{1,6}$"));
    if (!region.match(geometry).hasMatch()) {
      finish(Result::Cancelled);
      return;
    }
    m_grabbing = true;
    m_output.clear();
    m_process.start("grim", {"-g", geometry, "-t", "png", "-"});
    return;
  }
  auto png = std::exchange(m_output, {});
#endif
  QString validation;
  if (!png.startsWith("\x89PNG\r\n\x1a\n") || decodeImage(png, validation).isNull())
    finish(Result::Failed);
  else
    finish(Result::Captured, std::move(png));
}

void AreaCapture::cancel()
{
  finish(Result::Cancelled);
}

void AreaCapture::finish(Result result, QByteArray bytes)
{
  if (!m_complete)
    return;
  auto complete = std::exchange(m_complete, {});
#ifdef Q_OS_LINUX
  closePortal(true);
#endif
  if (auto *overlay = std::exchange(m_overlay, nullptr)) {
    overlay->hide();
    overlay->deleteLater();
  }
  if (m_process.state() != QProcess::NotRunning)
    m_process.kill();
  m_directory.reset();
  m_output.clear();
  complete(result, std::move(bytes));
}

}
