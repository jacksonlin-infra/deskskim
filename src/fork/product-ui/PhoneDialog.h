// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "PhoneSession.h"
#include "ProductSheet.h"

#include <QHash>

class FileNameLabel;
class PeerPanel;
class QComboBox;
class QFrame;
class QScrollArea;
class TransferRow;

// Dark modules on white with a margin of four modules, in both appearances. Cameras need the contrast.
class PhoneCodeView final : public QWidget
{
public:
  explicit PhoneCodeView(QWidget *parent);
  void setRows(const QStringList &rows);

protected:
  void paintEvent(QPaintEvent *) override;

private:
  QStringList m_rows;
};

// Keeps one row for every file exchanged with the phone, in a layout that may hold other rows above them.
class PhoneRows final : public QObject
{
  Q_OBJECT

public:
  PhoneRows(PhoneSession &session, QVBoxLayout *layout, bool finished);
  void refresh(int above = 0); // the number of visible rows above
  bool isEmpty() const { return m_rows.isEmpty(); }

private:
  struct Row
  {
    TransferRow *widget = nullptr;
    QPushButton *again = nullptr;
    QPushButton *cancel = nullptr;
  };

  PhoneSession &m_session;
  QVBoxLayout *m_layout;
  int m_first; // rows of others in the layout
  bool m_finished;
  QHash<QString, Row> m_rows;
};

// Shows the QR code, then what the connected phone can do, then why it ended.
class PhoneDialog final : public deskskim::product::Sheet
{
  Q_OBJECT

public:
  PhoneDialog(PeerPanel &panel, PhoneSession &session);
  void showNote(const QString &text, bool brief = true);

private:
  void buildCode();
  void buildLinked(PeerPanel &panel);
  void refresh();
  void refreshCode();
  void refreshLinked();
  QFrame *list(const QStringList &lines);

  PeerPanel &m_panel;
  PhoneSession &m_session;
  FileNameLabel *m_wanted;
  QLabel *m_saved, *m_advice, *m_note, *m_safety;
  QWidget *m_code, *m_linked;
  PhoneCodeView *m_view;
  QLabel *m_warning, *m_waiting, *m_address;
  QFrame *m_steps, *m_help, *m_firewall;
  QLabel *m_firewallCommand;
  QWidget *m_networkRow;
  QComboBox *m_network;
  QFrame *m_filesPanel;
  QScrollArea *m_scroll;
  PhoneRows *m_rows;
  QPushButton *m_disconnect, *m_close, *m_again;
  QTimer *m_noteTimer;
};
