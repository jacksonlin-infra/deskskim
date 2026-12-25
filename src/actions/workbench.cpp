// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "workbench.h"

#include <QJsonArray>
#include <QSet>
#include <QStringList>
#include <algorithm>

namespace deskskim {
namespace {

QString knownValue(const QJsonValue &value, const QStringList &allowed, const QString &fallback)
{
  const auto text = value.toString();
  return allowed.contains(text) ? text : fallback;
}

WorkbenchDevice readDevice(const QJsonObject &row)
{
  return {row.value("name").toString(), row.value("primary").toBool(), row.value("input").toBool(),
          row.value("clipboard").toBool(), row.value("capture").toBool(), row.value("microphone").toBool(),
          row.value("receivingAudio").toBool(), row.value("audioSuspended").toBool(),
          row.value("sharesSound").toBool(), row.value("playingSound").toBool(), row.value("lock").toBool(),
          row.value("ime").toBool(), row.value("voice").toBool(),
          knownValue(row.value("lockState"), {"locked", "requested", "offline", "failed", "unconfirmed", "unavailable"},
                     "unknown"), row.value("address").toString()};
}

}

QJsonObject WorkbenchDevice::toJson() const
{
  return {{"name", name}, {"primary", primary}, {"input", input}, {"clipboard", clipboard}, {"capture", capture},
          {"microphone", microphone}, {"receivingAudio", receivingAudio}, {"audioSuspended", audioSuspended},
          {"sharesSound", sharesSound}, {"playingSound", playingSound},
          {"lock", lock}, {"ime", ime}, {"voice", voice}, {"lockState", lockState}, {"address", address}};
}

bool WorkbenchState::update(const QJsonObject &snapshot)
{
  if (snapshot.value("version").toInt() != 1 || !snapshot.value("devices").isArray())
    return false;
  QList<WorkbenchDevice> devices;
  QSet<QString> names;
  for (const auto &entry : snapshot.value("devices").toArray()) {
    auto device = readDevice(entry.toObject());
    if (device.name.isEmpty() || names.contains(device.name))
      return false;
    names.insert(device.name);
    devices.append(std::move(device));
  }
  const auto focus = snapshot.value("focus").toString();
  if (!focus.isEmpty() && !names.contains(focus))
    return false;
  m_focus = focus;
  m_microphoneMode = knownValue(snapshot.value("microphoneMode"), {"follow", "fixed", "paused", "off"}, "unavailable");
  const auto target = snapshot.value("microphoneTarget").toString();
  m_microphoneTarget = names.contains(target) ? target : QString{};
  if (!names.contains(m_selection))
    m_selection = devices.isEmpty() ? QString{} : devices.front().name;
  m_devices = std::move(devices);
  return true;
}

bool WorkbenchState::select(const QString &device)
{
  if (std::none_of(m_devices.begin(), m_devices.end(), [&](const auto &item) { return item.name == device; }))
    return false;
  m_selection = device;
  return true;
}

QJsonObject WorkbenchState::diagnosticSummary() const
{
  QJsonArray devices;
  int number = 0;
  for (const auto &device : m_devices) {
    auto row = device.toJson();
    row.remove("name");
    row.remove("address");
    row.insert("device", ++number);
    row.insert("focused", device.name == m_focus);
    row.insert("selected", device.name == m_selection);
    devices.append(row);
  }
  return {{"version", 1}, {"microphoneMode", m_microphoneMode}, {"devices", devices}};
}

}
