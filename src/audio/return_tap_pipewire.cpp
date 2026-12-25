// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// The sound of a Linux computer: a virtual speaker that belongs to this process and is the default output while it is
// there. Everything that plays to the default output arrives here instead of at the real speakers.
//
// Nothing that outlives the process is changed. The choice of the user (default.configured.audio.sink) is kept by the
// session manager on disk, so it is never touched, only which output is the default at the moment. When this process
// ends, however it ends, PipeWire removes the speaker, and the session manager picks the output again as it did before.
#include "return_tap.h"

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QRandomGenerator>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <utility>
#include <vector>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr char defaultSink[] = "default.audio.sink";
constexpr auto answerWithin = 400ms; // less than the time a stopped capture has to end
constexpr auto claimEvery = 50ms;
constexpr auto lostAfter = 1s;

// Loaded when it is needed, so that DeskSkim also starts on a system without PipeWire.
struct Library
{
#define DESKSKIM_PIPEWIRE(name) decltype(&::pw_##name) name = resolve<decltype(&::pw_##name)>("pw_" #name)
  template <typename Function> Function resolve(const char *name)
  {
    const auto function = file.resolve(name);
    complete = complete && function;
    return reinterpret_cast<Function>(function);
  }

  QLibrary file{QStringLiteral("pipewire-0.3"), 0};
  bool complete = true;
  DESKSKIM_PIPEWIRE(init);
  DESKSKIM_PIPEWIRE(thread_loop_new);
  DESKSKIM_PIPEWIRE(thread_loop_destroy);
  DESKSKIM_PIPEWIRE(thread_loop_get_loop);
  DESKSKIM_PIPEWIRE(thread_loop_start);
  DESKSKIM_PIPEWIRE(thread_loop_stop);
  DESKSKIM_PIPEWIRE(thread_loop_lock);
  DESKSKIM_PIPEWIRE(thread_loop_unlock);
  DESKSKIM_PIPEWIRE(thread_loop_signal);
  DESKSKIM_PIPEWIRE(thread_loop_get_time);
  DESKSKIM_PIPEWIRE(thread_loop_timed_wait_full);
  DESKSKIM_PIPEWIRE(context_new);
  DESKSKIM_PIPEWIRE(context_connect);
  DESKSKIM_PIPEWIRE(context_destroy);
  DESKSKIM_PIPEWIRE(core_disconnect);
  DESKSKIM_PIPEWIRE(proxy_destroy);
  DESKSKIM_PIPEWIRE(properties_new);
  DESKSKIM_PIPEWIRE(stream_new);
  DESKSKIM_PIPEWIRE(stream_add_listener);
  DESKSKIM_PIPEWIRE(stream_connect);
  DESKSKIM_PIPEWIRE(stream_destroy);
  DESKSKIM_PIPEWIRE(stream_get_node_id);
  DESKSKIM_PIPEWIRE(stream_get_time_n);
  DESKSKIM_PIPEWIRE(stream_dequeue_buffer);
  DESKSKIM_PIPEWIRE(stream_queue_buffer);
  DESKSKIM_PIPEWIRE(stream_update_properties);
#undef DESKSKIM_PIPEWIRE
};

const Library &pw()
{
  static const Library library;
  return library;
}

bool socketThere()
{
  if (qEnvironmentVariableIsSet("PIPEWIRE_REMOTE"))
    return true;
  for (const auto *folder : {"PIPEWIRE_RUNTIME_DIR", "XDG_RUNTIME_DIR"}) {
    if (const auto path = qEnvironmentVariable(folder); !path.isEmpty())
      return QFile::exists(path + QStringLiteral("/pipewire-0"));
  }
  return false;
}

class PipeWireTap final : public ReturnTap
{
public:
  // Not a name that DeskSkim offers as the output for the shared microphone.
  PipeWireTap() : m_name("speaker.deskskim-return-" + QByteArray::number(QRandomGenerator::global()->generate(), 16)) {}
  ~PipeWireTap() override { PipeWireTap::close(); }

  bool supported() const override
  {
    static const bool there = [] {
      if (!pw().complete || !socketThere())
        return false;
      pw().init(nullptr, nullptr);
      return true;
    }();
    return there;
  }

  // Linux does not ask the user.
  bool allowed() override { return true; }
  bool remember(bool) override { return true; }

  bool open() override
  {
    m_loop = pw().thread_loop_new("deskskim-return", nullptr);
    if (!m_loop)
      return false;
    m_context = pw().context_new(pw().thread_loop_get_loop(m_loop), nullptr, 0);
    if (!m_context || pw().thread_loop_start(m_loop) < 0)
      return false;
    const Lock lock(m_loop);
    m_core = pw().context_connect(m_context, nullptr, 0);
    if (!m_core)
      return false;
    static const pw_core_events coreEvents = [] {
      pw_core_events events{};
      events.version = PW_VERSION_CORE_EVENTS;
      events.done = [](void *self, uint32_t, int seq) { static_cast<PipeWireTap *>(self)->done(seq); };
      events.error = [](void *self, uint32_t id, int, int, const char *) { static_cast<PipeWireTap *>(self)->failed(id); };
      return events;
    }();
    pw_core_add_listener(m_core, &m_coreHook, &coreEvents, this);
    m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
    if (!m_registry)
      return false;
    static const pw_registry_events registryEvents = [] {
      pw_registry_events events{};
      events.version = PW_VERSION_REGISTRY_EVENTS;
      events.global = [](void *self, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props) {
        static_cast<PipeWireTap *>(self)->appeared(id, type, props);
      };
      events.global_remove = [](void *self, uint32_t id) { static_cast<PipeWireTap *>(self)->vanished(id); };
      return events;
    }();
    pw_registry_add_listener(m_registry, &m_registryHook, &registryEvents, this);
    // Once for what is there, and once more for what the default output is.
    return answered() && m_metadata && answered();
  }

  bool start(ReturnCaptureSink &sink) override
  {
    const Lock lock(m_loop);
    m_framer.reset(sink);
    const auto name = m_name.constData();
    auto *properties = pw().properties_new(
        PW_KEY_MEDIA_CLASS, "Audio/Sink", PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, "DeskSkim",
        PW_KEY_NODE_VIRTUAL, "true", "audio.position", "FL,FR",
        // The usual one, so that nothing else that runs is disturbed by another when the sound comes here.
        PW_KEY_NODE_LATENCY, "1024/48000",
        // Silence is sent as well, so it has to run when nobody plays anything.
        PW_KEY_NODE_ALWAYS_PROCESS, "true", "session.suspend-timeout-seconds", "0",
        // The monitor of a speaker can become the default microphone, see hideMonitor().
        PW_KEY_PRIORITY_SESSION, "0", nullptr);
    m_stream = pw().stream_new(m_core, "DeskSkim", properties);
    if (!m_stream)
      return false;
    static const pw_stream_events streamEvents = [] {
      pw_stream_events events{};
      events.version = PW_VERSION_STREAM_EVENTS;
      events.state_changed = [](void *self, pw_stream_state, pw_stream_state state, const char *) {
        if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED)
          static_cast<PipeWireTap *>(self)->failed(PW_ID_CORE);
      };
      events.process = [](void *self) { static_cast<PipeWireTap *>(self)->process(); };
      return events;
    }();
    pw().stream_add_listener(m_stream, &m_streamHook, &streamEvents, this);
    uint8_t memory[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, memory, sizeof(memory));
    auto format = stereo(SPA_AUDIO_FORMAT_F32);
    const spa_pod *params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format)};
    m_since = Clock::now();
    return pw().stream_connect(m_stream, PW_DIRECTION_INPUT, PW_ID_ANY,
               pw_stream_flags(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1) >= 0;
  }

  bool keep() override
  {
    const Lock lock(m_loop);
    if (m_broken)
      return false;
    if (m_default == m_name) {
      m_since = Clock::now();
    } else {
      if (Clock::now() - m_since >= lostAfter)
        m_hears = false; // the sound goes elsewhere, so silence from here would only hide that
      claim();
    }
    return true;
  }

  void close() override
  {
    if (!m_loop)
      return;
    {
      const Lock lock(m_loop);
      m_hears = false;
      // The lock does not hold up process(), which needs the stream until this returns.
      if (m_stream)
        pw().stream_destroy(m_stream);
      m_stream = nullptr;
      for (auto *manager : std::exchange(m_managers, {}))
        pw().proxy_destroy(reinterpret_cast<pw_proxy *>(manager));
      if (m_metadata)
        pw().proxy_destroy(reinterpret_cast<pw_proxy *>(std::exchange(m_metadata, nullptr)));
      if (m_registry)
        pw().proxy_destroy(reinterpret_cast<pw_proxy *>(std::exchange(m_registry, nullptr)));
      if (m_core)
        pw().core_disconnect(std::exchange(m_core, nullptr));
    }
    pw().thread_loop_stop(m_loop);
    if (m_context)
      pw().context_destroy(std::exchange(m_context, nullptr));
    pw().thread_loop_destroy(std::exchange(m_loop, nullptr));
    m_coreHook = m_registryHook = m_metadataHook = m_streamHook = {};
    m_default.clear();
    m_metadataId = SPA_ID_INVALID;
    m_seq = m_doneSeq = 0;
    m_monitors = 0;
    m_broken = m_claims = m_ready = false;
    m_claimed = {};
  }

  // Whether PipeWire and its session manager answer. Taking the sound away for a moment would tell nothing more.
  Heard trial() override
  {
    const bool works = open();
    close();
    return works ? Heard::Sound : Heard::Nothing;
  }

private:
  class Lock
  {
  public:
    explicit Lock(pw_thread_loop *loop) : m_loop(loop) { pw().thread_loop_lock(m_loop); }
    ~Lock() { pw().thread_loop_unlock(m_loop); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;

  private:
    pw_thread_loop *const m_loop;
  };

  static spa_audio_info_raw stereo(spa_audio_format sampleFormat)
  {
    spa_audio_info_raw info{};
    info.format = sampleFormat;
    info.rate = returnRate;
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    return info;
  }

  // Waits until PipeWire has answered everything asked so far.
  bool answered()
  {
    m_seq = pw_core_sync(m_core, PW_ID_CORE, 0);
    timespec end;
    pw().thread_loop_get_time(m_loop, &end, std::chrono::nanoseconds(answerWithin).count() / 2);
    while (!m_broken && m_doneSeq != m_seq) {
      if (pw().thread_loop_timed_wait_full(m_loop, &end) < 0)
        return false;
    }
    return !m_broken;
  }

  // The rest runs on the thread of the loop, except for claim(), which needs its lock.
  void done(int seq)
  {
    m_doneSeq = seq;
    pw().thread_loop_signal(m_loop, false);
  }

  void failed(uint32_t id)
  {
    // About another object, for example one that was gone already.
    if (id != PW_ID_CORE)
      return;
    m_broken = true;
    pw().thread_loop_signal(m_loop, false);
    changed();
  }

  void appeared(uint32_t id, const char *type, const spa_dict *props)
  {
    const auto value = [props](const char *key) {
      const auto *text = props ? spa_dict_lookup(props, key) : nullptr;
      return QByteArray(text ? text : "");
    };
    if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
      const auto name = value(PW_KEY_METADATA_NAME);
      if (name == "sm-settings")
        m_claims = true; // WirePlumber 0.5 or newer
      if (name != "default" || m_metadata)
        return;
      m_metadata = static_cast<pw_metadata *>(pw_registry_bind(m_registry, id, type, PW_VERSION_METADATA, 0));
      if (!m_metadata)
        return;
      m_metadataId = id;
      static const pw_metadata_events events = [] {
        pw_metadata_events result{};
        result.version = PW_VERSION_METADATA_EVENTS;
        result.property = [](void *self, uint32_t subject, const char *key, const char *, const char *text) {
          if (subject == PW_ID_CORE && (!key || std::strcmp(key, defaultSink) == 0))
            static_cast<PipeWireTap *>(self)->defaultIs(key ? text : nullptr);
          return 0;
        };
        return result;
      }();
      pw_metadata_add_listener(m_metadata, &m_metadataHook, &events, this);
    } else if (std::strcmp(type, PW_TYPE_INTERFACE_Port) == 0 && m_stream) {
      // The session manager adds the ports when it starts to use the speaker.
      if (m_ready || value(PW_KEY_NODE_ID) != QByteArray::number(pw().stream_get_node_id(m_stream)))
        return;
      if (m_claims) {
        m_ready = true;
        claim();
      } else if (value(PW_KEY_PORT_DIRECTION) == "out") {
        m_monitor[m_monitors++] = id;
        if (m_monitors == m_monitor.size()) {
          m_ready = true;
          hideMonitor();
        }
      }
    } else if (std::strcmp(type, PW_TYPE_INTERFACE_Client) == 0 && value(PW_KEY_APP_NAME).startsWith("WirePlumber")) {
      if (auto *client = pw_registry_bind(m_registry, id, type, PW_VERSION_CLIENT, 0))
        m_managers.push_back(static_cast<pw_client *>(client));
    }
  }

  void vanished(uint32_t id)
  {
    if (id != m_metadataId)
      return;
    // The session manager has ended. The next one brings its own.
    m_metadataId = SPA_ID_INVALID;
    m_broken = true;
    changed();
  }

  void defaultIs(const char *text)
  {
    m_default = text ? QJsonDocument::fromJson(text).object().value(QStringLiteral("name")).toString().toUtf8() : QByteArray();
    if (m_default == m_name)
      m_hears = true;
    else
      claim();
    changed();
  }

  // WirePlumber since 0.5 prefers what the user has chosen to any priority. It sets the default output again whenever a
  // device comes or goes, this speaker included.
  void claim()
  {
    const auto now = Clock::now();
    if (!m_claims || !m_ready || !m_metadata || m_default == m_name || now - m_claimed < claimEvery)
      return;
    m_claimed = now;
    pw_metadata_set_property(m_metadata, PW_ID_CORE, defaultSink, "Spa:String:JSON", ("{\"name\":\"" + m_name + "\"}").constData());
  }

  // WirePlumber 0.4 only sets the default output when its own choice changes. Had it been set from here, it would still
  // name this speaker after the end of the process. So it has to choose the speaker itself, for its priority. With the
  // same priority the monitor of the speaker would become the default microphone, so the session manager must not see it.
  void hideMonitor()
  {
    const spa_dict_item item{PW_KEY_PRIORITY_SESSION, "1000000"};
    const spa_dict properties{0, 1, &item};
    pw().stream_update_properties(m_stream, &properties);
    const pw_permission hidden[] = {PW_PERMISSION_INIT(m_monitor[0], 0), PW_PERMISSION_INIT(m_monitor[1], 0)};
    for (auto *manager : m_managers)
      pw_client_update_permissions(manager, 2, hidden);
  }

  // In the real-time thread.
  void process() noexcept
  {
    auto *buffer = pw().stream_dequeue_buffer(m_stream);
    if (!buffer)
      return;
    const auto &data = buffer->buffer->datas[0];
    if (data.data && m_hears.load(std::memory_order_relaxed)) {
      const auto offset = std::min(data.chunk->offset, data.maxsize);
      const auto size = std::min(data.chunk->size, data.maxsize - offset);
      pw_time time{};
      pw().stream_get_time_n(m_stream, &time, sizeof(time));
      const auto now = time.now > 0 ? qint64(time.now) : std::chrono::nanoseconds(Clock::now().time_since_epoch()).count();
      m_framer.add(reinterpret_cast<const float *>(static_cast<const uint8_t *>(data.data) + offset),
                   int(size / (2 * sizeof(float))), now);
    }
    pw().stream_queue_buffer(m_stream, buffer);
  }

  const QByteArray m_name;
  pw_thread_loop *m_loop = nullptr;
  pw_context *m_context = nullptr;
  pw_core *m_core = nullptr;
  pw_registry *m_registry = nullptr;
  pw_metadata *m_metadata = nullptr;
  pw_stream *m_stream = nullptr;
  spa_hook m_coreHook{}, m_registryHook{}, m_metadataHook{}, m_streamHook{};
  uint32_t m_metadataId = SPA_ID_INVALID;
  std::vector<pw_client *> m_managers;
  std::array<uint32_t, 2> m_monitor{}; // ports
  std::size_t m_monitors = 0;
  int m_seq = 0, m_doneSeq = 0;
  QByteArray m_default;
  bool m_broken = false;
  bool m_claims = false; // the default output has to be set from here
  bool m_ready = false;
  Clock::time_point m_claimed, m_since;
  std::atomic_bool m_hears{false}; // this has been the default output
  ReturnFramer m_framer;
};
}

std::unique_ptr<ReturnTap> makePipeWireReturnTap()
{
  return std::make_unique<PipeWireTap>();
}

}
