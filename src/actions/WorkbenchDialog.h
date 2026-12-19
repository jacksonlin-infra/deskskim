// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Hotkey.h"
#include "workbench.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;
class KeySequenceWidget;

class WorkbenchDialog : public QDialog
{
  Q_OBJECT

public:
  explicit WorkbenchDialog(QWidget *parent);
  void updateSnapshot(const QJsonObject &snapshot);
  void setControlsEnabled(bool available);
  void setShortcuts(const HotkeyList &hotkeys, bool editable, bool restorable);

Q_SIGNALS:
  void editShortcuts();
  void restoreShortcuts();
  void controlRequested(const QString &action);

private:
  void refreshDevice();
  void refreshShortcutTest();
  void previewDiagnostic();

  deskskim::WorkbenchState m_state;
  HotkeyList m_hotkeys;
  QLabel *m_focus;
  QComboBox *m_devices;
  QLabel *m_microphoneMode;
  QList<QLabel *> m_deviceStatus;
  QComboBox *m_shortcuts;
  QLabel *m_action;
  QLabel *m_testResult;
  KeySequenceWidget *m_trialKey;
  QPushButton *m_edit;
  QPushButton *m_restore;
  QComboBox *m_audioControl;
  QPushButton *m_returnPrimary;
};
