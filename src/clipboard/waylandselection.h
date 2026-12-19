#pragma once

#include "clipboardsession.h"

#include <memory>

namespace deskskim {

// Owns a connection to the active Wayland seat. Use on one Qt event-loop thread.
class WaylandSelection
{
public:
  struct Change
  {
    quint64 revision;
    std::optional<ClipboardFormat> format;
    bool own;
  };
  using Changed = std::function<void(Change)>;
  using Read = std::function<void(QByteArray)>;
  using Published = std::function<void(bool)>;

  explicit WaylandSelection(Changed changed);
  ~WaylandSelection();
  // Reading is asynchronous and returns empty when the owner changes or times out.
  bool read(quint64 revision, Read ready);
  // The compositor is synchronized before checking the observed selection owner.
  bool publish(ClipboardFormat format, QByteArray data, quint64 revision, Published result);
  void cancelPublication();

private:
  struct Backend;
  std::unique_ptr<Backend> m_backend;
};

}
