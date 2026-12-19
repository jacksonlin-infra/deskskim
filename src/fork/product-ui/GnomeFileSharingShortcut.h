// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequence>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <optional>

namespace deskskim::product {

class GnomeFileSharingShortcut
{
public:
  enum class Result { Applied, Invalid, Unavailable };

  static bool supported()
  {
    return qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(u':').contains("GNOME", Qt::CaseInsensitive) &&
           !QStandardPaths::findExecutable("gsettings").isEmpty();
  }

  static Result setSequence(const QKeySequence &sequence)
  {
    const auto oldPaths = settings({"get", mediaSchema, "custom-keybindings"});
    if (!oldPaths)
      return Result::Unavailable;

    auto paths = values(*oldPaths);
    const bool registered = paths.removeAll(bindingPath);
    const auto previous = registered ? values(settings({"get", customSchema + u':' + bindingPath, "binding"})
                                                  .value_or(QString())).value(0) : QString();
    const bool restoringDefault = canonical(previous) == defaultChord;
    const auto accel = sequence.isEmpty() ? QString() : accelerator(sequence[0]);
    if (!sequence.isEmpty() && accel.isEmpty())
      return Result::Invalid;

    // Ubuntu's stock Show Desktop binding also includes this chord. Keep its other
    // bindings, and only suspend a stock value that the user has left intact.
    const bool usesDefault = canonical(accel) == defaultChord;
    QStringList stockDesktop;
    QStringList remainingDesktop;
    QStringList currentDesktop;
    if (usesDefault || restoringDefault) {
      stockDesktop = values(settings({"get", windowSchema, "show-desktop"}, true).value_or(QString()));
      currentDesktop = values(settings({"get", windowSchema, "show-desktop"}).value_or(QString()));
      remainingDesktop = stockDesktop;
      remainingDesktop.removeIf([](const QString &entry) { return canonical(entry) == defaultChord; });
    }
    const bool stockHasDefault = remainingDesktop != stockDesktop;
    const bool suspendDesktop = usesDefault && stockHasDefault && currentDesktop == stockDesktop;
    const bool desktopWasSuspended = restoringDefault && stockHasDefault && currentDesktop == remainingDesktop;

    if (sequence.isEmpty()) {
      if (registered && !setPaths(paths))
        return Result::Unavailable;
      if (desktopWasSuspended)
        settings({"reset", windowSchema, "show-desktop"});
      return Result::Applied;
    }

    for (const auto &path : paths) {
      const auto current = settings({"get", customSchema + u':' + path, "binding"});
      if (current && occupied(values(*current), accel))
        return Result::Unavailable;
    }
    for (const auto &schema : {mediaSchema, windowSchema}) {
      const auto current = settings({"list-recursively", schema});
      if (!current)
        continue;
      auto lines = current->split(u'\n');
      if (suspendDesktop && schema == windowSchema) {
        const auto prefix = windowSchema + QStringLiteral(" show-desktop ");
        lines.removeIf([&prefix](const QString &line) { return line.startsWith(prefix); });
      }
      if (occupied(values(lines.join(u'\n')), accel))
        return Result::Unavailable;
    }

    auto executable = QCoreApplication::applicationFilePath();
    executable.replace(u'\'', QStringLiteral("'\\''"));
    const auto command = u'\'' + executable + QStringLiteral("' --file-sharing");
    if (suspendDesktop && !setList(windowSchema, "show-desktop", remainingDesktop))
      return Result::Unavailable;
    paths.append(bindingPath);
    if (!setting("name", "DeskSkim — " + QCoreApplication::translate("MainWindow", "文件共享")) ||
        !setting("command", command) || !setting("binding", accel) || (!registered && !setPaths(paths))) {
      if (suspendDesktop)
        settings({"reset", windowSchema, "show-desktop"});
      return Result::Unavailable;
    }
    if (!usesDefault && desktopWasSuspended)
      settings({"reset", windowSchema, "show-desktop"});
    return Result::Applied;
  }

private:
  inline static const auto mediaSchema = QStringLiteral("org.gnome.settings-daemon.plugins.media-keys");
  inline static const auto customSchema = mediaSchema + QStringLiteral(".custom-keybinding");
  inline static const auto windowSchema = QStringLiteral("org.gnome.desktop.wm.keybindings");
  inline static const auto defaultChord = QStringLiteral("alt+control+d");
  inline static const auto bindingPath =
      QStringLiteral("/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/deskskim-file-sharing/");

  static std::optional<QString> settings(const QStringList &arguments, bool defaults = false)
  {
    QProcess process;
    if (defaults) {
      auto environment = QProcessEnvironment::systemEnvironment();
      environment.insert("GSETTINGS_BACKEND", "memory");
      process.setProcessEnvironment(environment);
    }
    process.start(QStringLiteral("gsettings"), arguments);
    if (!process.waitForFinished(600) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
      return {};
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  }

  static bool setting(const QString &key, const QString &value)
  {
    auto quoted = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return settings({"set", customSchema + u':' + bindingPath, key,
                     QString::fromUtf8(quoted.mid(1, quoted.size() - 2))}).has_value();
  }

  static bool setPaths(const QStringList &paths)
  {
    return setList(mediaSchema, "custom-keybindings", paths);
  }

  static bool setList(const QString &schema, const QString &key, const QStringList &entries)
  {
    QStringList quoted;
    for (const auto &entry : entries)
      quoted.append(u'\'' + entry + u'\'');
    return settings({"set", schema, key, u'[' + quoted.join(", ") + u']'}).has_value();
  }

  static QStringList values(const QString &text)
  {
    static const QRegularExpression quoted(QStringLiteral("'([^']*)'"));
    QStringList result;
    for (const auto &match : quoted.globalMatch(text))
      result.append(match.captured(1));
    return result;
  }

  static QString canonical(QString shortcut)
  {
    static const QRegularExpression modifier(QStringLiteral("^<([^>]+)>"));
    shortcut = shortcut.toLower();
    QStringList modifiers;
    for (auto match = modifier.match(shortcut); match.hasMatch(); match = modifier.match(shortcut)) {
      auto name = match.captured(1);
      if (name == "primary" || name == "ctrl") name = "control";
      if (name == "mod1") name = "alt";
      if (name == "mod4") name = "super";
      modifiers.append(name);
      shortcut.remove(0, match.capturedLength());
    }
    std::sort(modifiers.begin(), modifiers.end());
    return modifiers.join(u'+') + u'+' + shortcut;
  }

  static bool occupied(const QStringList &bindings, const QString &accel)
  {
    const auto key = canonical(accel);
    return std::any_of(bindings.cbegin(), bindings.cend(), [&key](const auto &entry) {
      return canonical(entry) == key;
    });
  }

  static QString accelerator(QKeyCombination chord)
  {
    const auto mods = chord.keyboardModifiers();
    QString prefix;
    if (mods.testFlag(Qt::ControlModifier)) prefix += "<Control>";
    if (mods.testFlag(Qt::AltModifier)) prefix += "<Alt>";
    if (mods.testFlag(Qt::MetaModifier)) prefix += "<Super>";
    if (mods.testFlag(Qt::ShiftModifier)) prefix += "<Shift>";
    const auto key = chord.key();
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
      return prefix + QChar(static_cast<ushort>(u'a' + key - Qt::Key_A));
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
      return prefix + QChar(static_cast<ushort>(key));
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
      return prefix + u'F' + QString::number(key - Qt::Key_F1 + 1);
    switch (key) {
    case Qt::Key_Space: return prefix + "space";
    case Qt::Key_Escape: return prefix + "Escape";
    case Qt::Key_Tab: return prefix + "Tab";
    case Qt::Key_Return: return prefix + "Return";
    case Qt::Key_Backspace: return prefix + "BackSpace";
    case Qt::Key_Insert: return prefix + "Insert";
    case Qt::Key_Delete: return prefix + "Delete";
    case Qt::Key_Home: return prefix + "Home";
    case Qt::Key_End: return prefix + "End";
    case Qt::Key_PageUp: return prefix + "Page_Up";
    case Qt::Key_PageDown: return prefix + "Page_Down";
    case Qt::Key_Left: return prefix + "Left";
    case Qt::Key_Up: return prefix + "Up";
    case Qt::Key_Right: return prefix + "Right";
    case Qt::Key_Down: return prefix + "Down";
    default: return {};
    }
  }
};

} // namespace deskskim::product
