#include "waylandselection.h"
#include "ext-data-control-v1-client-protocol.h"

#include <QHash>
#include <QSocketNotifier>
#include <QTimer>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <utility>

namespace deskskim {
namespace {
constexpr auto pngMime = "image/png";
constexpr auto textMime = "text/plain;charset=utf-8";
constexpr auto plainMime = "text/plain";
constexpr int ioTimeoutMs = 5000;
constexpr qsizetype textLimit = 1024 * 1024;

// A paste target may close the pipe before reading. Keep SIGPIPE local to this write.
ssize_t writePipe(int fd, const char *bytes, size_t size)
{
  sigset_t sigpipe, previous, pending;
  sigemptyset(&sigpipe);
  sigaddset(&sigpipe, SIGPIPE);
  if (pthread_sigmask(SIG_BLOCK, &sigpipe, &previous) != 0)
    return -1;
  sigpending(&pending);
  const auto written = ::write(fd, bytes, size);
  const auto error = errno;
  if (written < 0 && error == EPIPE && !sigismember(&pending, SIGPIPE)) {
    const timespec timeout{};
    sigtimedwait(&sigpipe, nullptr, &timeout);
  }
  pthread_sigmask(SIG_SETMASK, &previous, nullptr);
  errno = error;
  return written;
}

struct Pipe : QObject
{
  Pipe(int descriptor, QSocketNotifier::Type type, QObject *parent = nullptr)
      : QObject(parent), fd(descriptor), notifier(descriptor, type, this), timeout(this)
  {
    timeout.setSingleShot(true);
    timeout.start(ioTimeoutMs);
  }
  ~Pipe() override { ::close(fd); }
  int fd;
  QSocketNotifier notifier;
  QTimer timeout;
  QByteArray bytes;
  qsizetype offset = 0;
};
}

struct WaylandSelection::Backend : QObject
{
  explicit Backend(Changed changed) : onChange(std::move(changed))
  {
    display = wl_display_connect(nullptr);
    if (!display)
      return;
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registryListener, this);
    auto *readable = new QSocketNotifier(wl_display_get_fd(display), QSocketNotifier::Read, this);
    writable = new QSocketNotifier(wl_display_get_fd(display), QSocketNotifier::Write, this);
    connect(readable, &QSocketNotifier::activated, this, [this] {
      if (wl_display_dispatch(display) < 0)
        stop();
      flush();
    });
    connect(writable, &QSocketNotifier::activated, this, [this] { flush(); });
    flush();
  }

  ~Backend() override
  {
    readResult = [](QByteArray) {};
    publishResult = [](bool) {};
    stop();
    if (display)
      wl_display_disconnect(display);
  }

  void stop()
  {
    for (auto *notifier : findChildren<QSocketNotifier *>(Qt::FindDirectChildrenOnly))
      notifier->setEnabled(false);
    if (device) {
      ext_data_control_device_v1_destroy(device);
      device = nullptr;
    }
    finishRead({});
    if (barrier)
      finishPublish(false);
    for (auto *offer : offers.keys())
      ext_data_control_offer_v1_destroy(offer);
    offers.clear();
    selection = nullptr;
    if (source) {
      ext_data_control_source_v1_destroy(source);
      source = nullptr;
    }
    if (seat)
      wl_seat_destroy(std::exchange(seat, nullptr));
    if (manager)
      ext_data_control_manager_v1_destroy(std::exchange(manager, nullptr));
    if (registry)
      wl_registry_destroy(std::exchange(registry, nullptr));
  }

  void flush()
  {
    if (!registry)
      return;
    const auto result = wl_display_flush(display);
    if (result < 0 && errno != EAGAIN)
      stop();
    else
      writable->setEnabled(result < 0);
  }

  void bind(wl_registry *globals, uint32_t name, const QByteArray &interface)
  {
    if (!manager && interface == ext_data_control_manager_v1_interface.name)
      manager = static_cast<ext_data_control_manager_v1 *>(
          wl_registry_bind(globals, name, &ext_data_control_manager_v1_interface, 1));
    if (!seat && interface == wl_seat_interface.name)
      seat = static_cast<wl_seat *>(wl_registry_bind(globals, name, &wl_seat_interface, 1));
    if (manager && seat && !device) {
      device = ext_data_control_manager_v1_get_data_device(manager, seat);
      ext_data_control_device_v1_add_listener(device, &deviceListener, this);
    }
  }

  void drop(ext_data_control_offer_v1 *offer)
  {
    if (offer && offers.remove(offer))
      ext_data_control_offer_v1_destroy(offer);
  }

  void ownerChanged(ext_data_control_offer_v1 *offer)
  {
    drop(selection);
    selection = offer;
    ++revision;
    finishRead({});
    mime.clear();
    std::optional<ClipboardFormat> format;
    const auto types = offers.value(offer);
    if (types.contains(pngMime)) {
      mime = pngMime;
      format = ClipboardFormat::Png;
    } else if (types.contains(textMime) || types.contains(plainMime)) {
      mime = types.contains(textMime) ? textMime : plainMime;
      format = ClipboardFormat::Text;
    }
    onChange({revision, format, !sourceTag.isEmpty() && types.contains(sourceTag)});
  }

  bool read(quint64 expected, Read callback)
  {
    if (revision != expected || !selection || mime.isEmpty() || input)
      return false;
    int descriptors[2];
    if (pipe2(descriptors, O_CLOEXEC) != 0)
      return false;
    if (fcntl(descriptors[0], F_SETFL, O_NONBLOCK) != 0) {
      ::close(descriptors[0]);
      ::close(descriptors[1]);
      return false;
    }
    readResult = std::move(callback);
    input = std::make_unique<Pipe>(descriptors[0], QSocketNotifier::Read, this);
    connect(&input->timeout, &QTimer::timeout, this, [this] { finishRead({}); });
    connect(&input->notifier, &QSocketNotifier::activated, this, [this] {
      char chunk[pngChunkBytes];
      const auto count = ::read(input->fd, chunk, sizeof(chunk));
      if (count < 0 && (errno == EAGAIN || errno == EINTR))
        return;
      const auto limit = mime == pngMime ? maxEncodedBytes : textLimit;
      if (count < 0 || count > limit - input->bytes.size()) {
        finishRead({});
      } else if (count == 0) {
        finishRead(std::move(input->bytes));
      } else {
        input->bytes.append(chunk, count);
      }
    });
    ext_data_control_offer_v1_receive(selection, mime.constData(), descriptors[1]);
    ::close(descriptors[1]);
    flush();
    return true;
  }

  void finishRead(QByteArray bytes)
  {
    if (!input)
      return;
    input->notifier.setEnabled(false);
    input->timeout.stop();
    input.release()->deleteLater();
    std::exchange(readResult, {})(std::move(bytes));
  }

  bool publish(ClipboardFormat format, QByteArray bytes, quint64 expected, Published callback)
  {
    const auto limit = format == ClipboardFormat::Png ? maxEncodedBytes : textLimit;
    if (!device || barrier || expected == 0 || expected != revision || bytes.isEmpty() || bytes.size() > limit)
      return false;
    publishRevision = expected;
    pendingFormat = format;
    pendingBytes = std::move(bytes);
    publishResult = std::move(callback);
    barrier = wl_display_sync(display);
    wl_callback_add_listener(barrier, &barrierListener, this);
    flush();
    return true;
  }

  void finishPublish(bool tryReplace)
  {
    wl_callback_destroy(std::exchange(barrier, nullptr));
    const bool replace = tryReplace && device && revision == publishRevision;
    if (replace) {
      if (source)
        ext_data_control_source_v1_destroy(source);
      source = ext_data_control_manager_v1_create_data_source(manager);
      sourceType = pendingFormat;
      sourceBytes = std::move(pendingBytes);
      sourceTag = "application/x-deskskim-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
      ext_data_control_source_v1_add_listener(source, &sourceListener, this);
      ext_data_control_source_v1_offer(source, sourceTag.constData());
      if (sourceType == ClipboardFormat::Png) {
        ext_data_control_source_v1_offer(source, pngMime);
      } else {
        ext_data_control_source_v1_offer(source, textMime);
        ext_data_control_source_v1_offer(source, plainMime);
      }
      ext_data_control_device_v1_set_selection(device, source);
    }
    pendingBytes.clear();
    std::exchange(publishResult, {})(replace);
  }

  void serve(const QByteArray &type, int fd)
  {
    const bool requested = sourceType == ClipboardFormat::Png ? type == pngMime : type == textMime || type == plainMime;
    if (!requested || writers >= 4 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
      ::close(fd);
      return;
    }
    auto *pipe = new Pipe(fd, QSocketNotifier::Write, this);
    ++writers;
    pipe->bytes = sourceBytes;
    auto finish = [this, pipe] {
      pipe->notifier.setEnabled(false);
      pipe->timeout.stop();
      pipe->deleteLater();
      --writers;
    };
    connect(&pipe->timeout, &QTimer::timeout, pipe, finish);
    connect(&pipe->notifier, &QSocketNotifier::activated, pipe, [pipe, finish] {
      const auto length = qMin(pngChunkBytes, pipe->bytes.size() - pipe->offset);
      const auto count = writePipe(pipe->fd, pipe->bytes.constData() + pipe->offset, length);
      if (count < 0 && (errno == EAGAIN || errno == EINTR))
        return;
      if (count <= 0 || (pipe->offset += count) == pipe->bytes.size())
        finish();
    });
  }

  wl_display *display = nullptr;
  wl_registry *registry = nullptr;
  wl_seat *seat = nullptr;
  ext_data_control_manager_v1 *manager = nullptr;
  ext_data_control_device_v1 *device = nullptr;
  ext_data_control_offer_v1 *selection = nullptr;
  ext_data_control_source_v1 *source = nullptr;
  QSocketNotifier *writable = nullptr;
  QHash<ext_data_control_offer_v1 *, QList<QByteArray>> offers;
  quint64 revision = 0;
  QByteArray mime;
  const Changed onChange;
  std::unique_ptr<Pipe> input;
  Read readResult;
  int writers = 0;
  QByteArray sourceTag, sourceBytes;
  ClipboardFormat sourceType = ClipboardFormat::Png;
  wl_callback *barrier = nullptr;
  quint64 publishRevision = 0;
  QByteArray pendingBytes;
  ClipboardFormat pendingFormat = ClipboardFormat::Png;
  Published publishResult;

  static constexpr wl_registry_listener registryListener{
      [](void *self, wl_registry *globals, uint32_t name, const char *iface, uint32_t) {
        static_cast<Backend *>(self)->bind(globals, name, iface);
      }, [](void *, wl_registry *, uint32_t) {}};
  static constexpr ext_data_control_offer_v1_listener offerListener{
      [](void *self, ext_data_control_offer_v1 *offer, const char *mime) {
        auto &types = static_cast<Backend *>(self)->offers[offer];
        if (types.size() < 64 && qstrlen(mime) < 128)
          types.append(mime);
      }};
  static constexpr ext_data_control_device_v1_listener deviceListener{
      [](void *self, ext_data_control_device_v1 *, ext_data_control_offer_v1 *offer) {
        auto *backend = static_cast<Backend *>(self);
        backend->offers.insert(offer, {});
        ext_data_control_offer_v1_add_listener(offer, &offerListener, self);
      },
      [](void *self, ext_data_control_device_v1 *, ext_data_control_offer_v1 *offer) {
        static_cast<Backend *>(self)->ownerChanged(offer);
      },
      [](void *self, ext_data_control_device_v1 *) { static_cast<Backend *>(self)->stop(); },
      [](void *self, ext_data_control_device_v1 *, ext_data_control_offer_v1 *offer) {
        static_cast<Backend *>(self)->drop(offer);
      }};
  static constexpr ext_data_control_source_v1_listener sourceListener{
      [](void *self, ext_data_control_source_v1 *, const char *mime, int fd) {
        static_cast<Backend *>(self)->serve(mime, fd);
      },
      [](void *self, ext_data_control_source_v1 *source) {
        auto *backend = static_cast<Backend *>(self);
        if (backend->source == source) {
          backend->source = nullptr;
          backend->sourceBytes.clear();
          ext_data_control_source_v1_destroy(source);
        }
      }};
  static constexpr wl_callback_listener barrierListener{
      [](void *self, wl_callback *, uint32_t) { static_cast<Backend *>(self)->finishPublish(true); }};
};

WaylandSelection::WaylandSelection(Changed changed) : m_backend(std::make_unique<Backend>(std::move(changed))) {}
WaylandSelection::~WaylandSelection() = default;

bool WaylandSelection::read(quint64 revision, Read ready)
{
  return m_backend->read(revision, std::move(ready));
}

bool WaylandSelection::publish(ClipboardFormat format, QByteArray bytes, quint64 revision, Published result)
{
  return m_backend->publish(format, std::move(bytes), revision, std::move(result));
}

void WaylandSelection::cancelPublication()
{
  if (m_backend->barrier)
    m_backend->finishPublish(false);
}

}
