// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "ProductView.h"

#include "ProductSettings.h"
#include "ProductSheet.h"
#include "ProductStartup.h"
#include "ProductTheme.h"
#include "PeerPanel.h"
#include "common/KeySequence.h"
#include "common/LogLevel.h"
#include "common/NetworkProtocol.h"
#include "discovery/controller_address.h"
#include "gui/ComputerSetupModel.h"
#include "gui/MainWindow.h"
#include "gui/TlsUtility.h"
#include "gui/widgets/ComputerSetupView.h"
#include "output.h"
#include "peer_store.h"

#ifdef Q_OS_WIN
#include "capture_win.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <QWinEventNotifier>
#elif defined(Q_OS_MAC)
#include "gui/OSXHelpers.h"
#endif
#if defined(Q_OS_MAC) || defined(Q_OS_WIN)
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QUrl>
#include <memory>
#endif

#include "common/I18N.h"
#include "common/VersionInfo.h"
#include <QDateTime>
#include <QDir>
#include "net/FingerprintDatabase.h"
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QAction>
#include <QButtonGroup>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QOperatingSystemVersion>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProxyStyle>
#include <QPushButton>
#include <QResizeEvent>
#include <QResource>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <functional>
#include <utility>

using Mode = Settings::CoreMode;
using deskskim::WorkbenchDevice;
namespace pref = deskskim::product;

namespace {
constexpr int kPageTopMargin = 17;
constexpr int StartedSharing = 2; // result of the dialog for adding a device
constexpr int kSettingsHeadingGap = 15;
constexpr int kSettingsCardGap = 12;
constexpr int kEventHeight = 37;
constexpr int kVisibleEvents = 9;
constexpr int kMinSwitchDuration = 10;
inline const auto kDeviceSystems = QStringLiteral("deskskimProduct/deviceSystems");
inline const auto kKnownHost = QStringLiteral("deskskimProduct/knownHost");
inline const auto kPairedHosts = QStringLiteral("deskskimProduct/pairedHosts"); // certificate to address
// The certificate of the controller that was last reached with an address: {host, fingerprint}.
inline const auto kControllerIdentity = QStringLiteral("deskskimProduct/controllerIdentity");
constexpr int kLongestRestart = 10'000;
constexpr int kAnswerValid = 30'000; // longer than the core waits before it tries again
constexpr int kMaxSwitchDuration = 10000;
constexpr int kMaxClipboardMegabytes = 10000;
constexpr std::array kScrollSpeeds{0.5, 1.0, 1.5, 2.0, 3.0};
constexpr std::array kPointerSpeeds{0.5, 0.75, 1.0, 1.25, 1.5, 2.0};

#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
#ifdef Q_OS_MAC
const auto virtualMicrophoneId = QStringLiteral("BlackHole2ch_UID");
const auto virtualMicrophoneLabel = QStringLiteral("BlackHole 2ch");
#elif defined(Q_OS_WIN)
const auto virtualMicrophoneId = QStringLiteral("vb-cable");
const auto virtualMicrophoneLabel = QStringLiteral("VB-CABLE");
#else
const auto virtualMicrophoneId = QStringLiteral("deskskim-native-microphone");
const auto virtualMicrophoneLabel = QStringLiteral("DeskSkim Virtual Microphone");
#endif
#endif
}

static void loadProductGlyphs()
{
  static const bool loaded = [] {
    Q_INIT_RESOURCE(deskskim_product);
    return true;
  }();
  Q_UNUSED(loaded)
}

namespace {
constexpr std::array kBindingTypes{Action::Type::lockGroup, Action::Type::lightScreens, Action::Type::captureRegion,
                                   Action::Type::imeToggle};
// macOS already shows thin ones that hide themselves.
[[maybe_unused]] constexpr auto kScrollBars = R"(
QScrollBar { background: transparent; border: 0; margin: 0; }
QScrollBar:vertical { width: 10px; }
QScrollBar:horizontal { height: 10px; }
QScrollBar::handle { background: @line-strong; border: 2px solid transparent; border-radius: 5px; background-clip: padding; }
QScrollBar::handle:hover { background: @off; }
QScrollBar::handle:vertical { min-height: 32px; }
QScrollBar::handle:horizontal { min-width: 32px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)";

constexpr auto kStyle = R"(
#product, QDialog { background: @ground; color: @ink; }
#product QLabel, QDialog QLabel { color: @ink; background: transparent; font-size: 13px; }
QDialog QLabel:disabled { color: @disabled; }
#product QLabel#description, QDialog QLabel#description { color: @soft; }
#product QLabel#pageTitle, QDialog QLabel#pageTitle { font-size: 19px; font-weight: 600; }
#product QLabel#sectionTitle, #product QLabel[settingsHeading="true"], QDialog QLabel#sectionTitle {
  font-size: 14px; font-weight: 600;
}
#product QLabel#itemTitle, #product QLabel[settingsLabel="true"], #product QLabel#brand { font-weight: 600; }
#product QLabel#description[tone="warn"] { color: @warn; }
#product QLabel#brand, #product QLabel#roleTitle { font-size: 15px; font-weight: 600; }
#product QFrame#sidebar { background: @rail; border-right: 1px solid @line; }
#product QFrame#chrome { background: @panel; border-bottom: 1px solid @line; }
#product QFrame#panel, #product QFrame[settingsSection="true"], QDialog QFrame#panel {
  background: @panel; border: 1px solid @line; border-radius: 9px;
}
#product QScrollArea, #product QWidget#page { border: none; background: @ground; }
#product QPushButton, QDialog QPushButton { color: @ink; background: @panel; border: 1px solid @line-strong; font-size: 13px;
                       padding: 5px 13px; min-height: 20px; border-radius: 7px; }
#product QPushButton::menu-indicator, QDialog QPushButton::menu-indicator { image: none; width: 0; }
#product QPushButton:hover, QDialog QPushButton:hover { background: @accent-wash; border-color: @accent; }
#product QPushButton:focus, #product QComboBox:focus, #product QLineEdit:focus,
#product QAbstractSpinBox:focus,
QDialog QPushButton:focus, QDialog QComboBox:focus, QDialog QLineEdit:focus,
QDialog QAbstractSpinBox:focus, QDialog QListView:focus, QDialog QTabBar::tab:focus { border-color: @accent; }
#product QPushButton:disabled, QDialog QPushButton:disabled {
  color: @disabled; background: @panel; border-color: @line;
}
#product QFrame#fileDeviceCard { background: @panel; border: 1px solid transparent; border-radius: 9px; }
#product QFrame#fileDeviceCard[dropReady="true"] { background: @accent-wash; border: 1px solid @accent; }
QDialog#phoneDialog { background: @panel; border: 0; }
QDialog#phoneDialog QScrollArea, QDialog#phoneDialog QWidget#phoneFiles { background: transparent; border: 0; }
QDialog QFrame#phoneDrop { background: @fill; border: 1px solid transparent; border-radius: 9px; }
QDialog QFrame#phoneDrop[dropReady="true"] { background: @accent-wash; border: 1px solid @accent; }
#product QProgressBar#fileTransferProgress { background: @line; border: 0; border-radius: 3px; max-height: 6px; }
#product QProgressBar#fileTransferProgress::chunk { background: @accent; border-radius: 3px; }
#product QLabel#keycap {
  background: @fill; border: 1px solid @line-strong; border-bottom-width: 2px;
  border-radius: 5px; font-size: 12px; min-width: 10px; padding: 2px 7px;
}
#product QPushButton#primary:enabled, QDialog QPushButton#primary:enabled {
  background: @accent; color: @accent-ink; border-color: @accent; font-weight: 600;
}
#product QPushButton#primary:hover:enabled, QDialog QPushButton#primary:hover:enabled { background: @accent-strong; }
QDialog QPushButton#primary:focus:enabled { border: 2px solid @accent-strong; padding: 4px 12px; }
#product QPushButton#navigation { text-align: left; border: 1px solid transparent; background: transparent;
  padding: 0 9px; min-height: 34px; max-height: 34px; }
#product QPushButton#navigation[section="true"] { color: @soft; min-height: 31px; max-height: 31px; border-radius: 6px; }
#product QPushButton#navigation:hover { background: @fill; }
#product QPushButton#navigation:checked { background: @accent-wash; color: @accent; font-weight: 600; }
#product QLabel#badge { background: @accent; color: @accent-ink; border-radius: 9px; font-size: 11px; }
#product QPushButton#changeRole { padding: 3px 9px; min-height: 0; font-size: 12px; }
#product QPushButton#link { border: 1px solid transparent; background: transparent; color: @accent; padding: 5px 7px; }
#product QPushButton#link[flat="true"] { padding: 0; min-height: 0; text-align: left; }
#product QPushButton#link:hover:enabled { background: @accent-wash; }
#product QPushButton#link:focus { border-color: @accent; }
#product QPushButton#link:disabled { color: @disabled; }
#product QFrame#separator { background: @line; border: 0; }
#product QWidget#settingsNavigation { background: @ground; }
#product QFrame#plain { border: 0; background: transparent; }
#product QFrame#notice { background: @warn-wash; border: 0; border-radius: 9px; }
#product QFrame#notice QLabel { color: @ink; }
#product QFrame#applyBar { background: @panel; border: 0; border-top: 1px solid @line; }
#product QFrame#choice { background: @panel; border: 1px solid @line-strong; border-radius: 7px; }
#product QFrame#choice QPushButton { border: 0; border-left: 1px solid @line; border-radius: 0; padding: 0 11px;
  min-height: 30px; max-height: 30px; }
#product QFrame#choice QPushButton[edge="first"] { border-left: 0; border-top-left-radius: 6px; border-bottom-left-radius: 6px; }
#product QFrame#choice QPushButton[edge="last"] { border-top-right-radius: 6px; border-bottom-right-radius: 6px; }
#product QFrame#choice QPushButton:checked { background: @accent-wash; color: @accent; font-weight: 600; }
#product QFrame#choice QPushButton:focus { color: @accent-strong; text-decoration: underline; }
#product QLineEdit#shortcutRecorder { background: transparent; border: 0; color: @accent; padding: 5px 0; }
QDialog QFrame#addressBox, QDialog QLabel#pairingBlock { background: @fill; border: 0; border-radius: 8px; }
QDialog QLabel#pairingBlock { font-family: Menlo, Consolas, monospace; font-size: 22px; font-weight: 600; letter-spacing: 2px; }
QDialog QLabel#address { font-size: 21px; font-weight: 600; }
#product QTableView#eventTable { background: transparent; border: 0; color: @ink; font-size: 13px; }
#product QTableView#eventTable::item { border-bottom: 1px solid @line; padding: 0 15px; }
#product QTableView#eventTable::item:selected { background: @accent-wash; color: @ink; }
#product QPushButton#role { background: @panel; border: 1px solid @line-strong; border-radius: 9px; padding: 0; min-height: 132px; }
#product QPushButton#role:hover { background: @accent-wash; border-color: @accent; }
#product QPushButton#role:focus { border: 2px solid @accent; }
#product QPushButton#danger:enabled, QDialog QPushButton#danger:enabled { color: @bad; }
#product QLabel#productVersion { color: @soft; }
#product QFrame#settingsLine { background: transparent; border: 0; }
#product QFrame#settingsLine[divided="true"] { border-top: 1px solid @line; }
#product QLabel#deviceState { color: @soft; }
#product QPushButton#navigation:focus { border-color: @accent; }
#product QComboBox, #product QLineEdit, #product QAbstractSpinBox,
QDialog QComboBox, QDialog QLineEdit, QDialog QAbstractSpinBox {
  background: @panel; color: @ink; border: 1px solid @line-strong;
                                      border-radius: 7px; padding: 5px 9px; min-height: 20px; font-size: 13px; }
#product QAbstractSpinBox QLineEdit { border: 0; padding: 0; min-height: 0; background: transparent; }
#product QLabel#dot { background: @off; border-radius: 4px; }
#product QLabel#dot[tone="live"] { background: @live-fill; }
#product QLabel#dot[tone="warn"] { background: @warn; }
#product QTableView#topology { border: 0; background: transparent; selection-background-color: transparent; }
/* A fully transparent color would bring back the system highlight. */
#product QTableView#topology::item:selected { background: rgba(0, 0, 0, 0.004); border: 0; }
QDialog QTableView#computerSetupView { border: 1px solid @line; border-radius: 9px; background: @desk; }
QMenu { background: @panel; color: @ink; border: 1px solid @line-strong;
  selection-background-color: @accent-wash; selection-color: @accent-strong; }
QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: center right; width: 22px; border: 0; }
QComboBox::down-arrow { image: url(:/deskskim/product/menu-arrow.svg); width: 12px; height: 12px; }
#product QComboBox, QDialog QComboBox { padding-right: 23px; combobox-popup: 0; combobox-list-mousetracking: 1; }
#product QComboBox:hover:enabled, QDialog QComboBox:hover:enabled { border-color: @accent; }
#product QComboBox:on, QDialog QComboBox:on { border-color: @accent; }
QComboBox QFrame { background: @panel; border: 0; }
QComboBox QAbstractItemView { background: @panel; color: @ink; border: 1px solid @line-strong;
  border-radius: 7px; padding: 4px; outline: 0; show-decoration-selected: 1;
  selection-background-color: @accent-wash; selection-color: @accent-strong; }
QComboBox QAbstractItemView::item { min-height: 22px; padding: 4px 8px; border: 0; border-radius: 4px; }
QComboBox QAbstractItemView::item:selected, QComboBox QAbstractItemView::item:hover {
  background: @accent-wash; color: @accent-strong;
}
QMenu::item { padding: 6px 24px; }
QMenu::item:selected { background: @accent-wash; color: @accent-strong; }
QMenu::item:disabled { color: @disabled; }
QDialog QTableView#computerSetupView:focus { border-color: @accent; }
#product QCheckBox, QDialog QCheckBox, QDialog QRadioButton { color: @ink; }
QCheckBox[settingsSwitch="true"] { border: 0; outline: 0; padding: 2px 0; spacing: 0; }
QCheckBox[settingsSwitch="true"]::indicator { width: 38px; height: 22px; }
QCheckBox[settingsSwitch="true"]::indicator:unchecked {
  image: url(:/deskskim/product/switch-off.svg);
}
QCheckBox[settingsSwitch="true"]::indicator:checked {
  image: url(:/deskskim/product/switch-on.svg);
}
QCheckBox[settingsSwitch="true"]::indicator:unchecked:disabled {
  image: url(:/deskskim/product/switch-off-disabled.svg);
}
QCheckBox[settingsSwitch="true"]::indicator:checked:disabled {
  image: url(:/deskskim/product/switch-on-disabled.svg);
}
QCheckBox#alwaysOn[settingsSwitch="true"]::indicator:checked:disabled { image: url(:/deskskim/product/switch-on.svg); }
#product QCheckBox:disabled, #product QAbstractSpinBox:disabled,
#product QComboBox:disabled, #product QLineEdit:disabled,
QDialog QCheckBox:disabled, QDialog QRadioButton:disabled,
QDialog QComboBox:disabled, QDialog QLineEdit:disabled, QDialog QAbstractSpinBox:disabled { color: @disabled; }
QDialog QTabWidget::pane {
  background: @panel; border: 1px solid @line; border-radius: 9px;
}
QDialog QTabBar::tab { background: @rail; color: @soft; border: 1px solid transparent;
  padding: 7px 13px; margin: 0 4px 4px 0; border-radius: 7px; }
QDialog QTabBar::tab:selected { background: @accent-wash; color: @accent-strong; }
QDialog QTabBar::tab:disabled { color: @disabled; }
QDialog QGroupBox { background: @panel; color: @ink; border: 1px solid @line;
  border-radius: 8px; margin-top: 10px; }
QDialog QGroupBox::title {
  subcontrol-origin: margin; left: 8px; padding: 0 4px; font-weight: 700;
}
QDialog QListView, QDialog QTreeView, QDialog QPlainTextEdit, QDialog QTextEdit {
  background: @panel; color: @ink; border: 1px solid @line-strong; border-radius: 6px;
  selection-color: @accent-strong; selection-background-color: @accent-wash;
}
QDialog QLabel#lblRemoveComputer, QDialog QLabel#lblNewComputer {
  background: @rail; border: 1px solid @line; border-radius: 7px;
}
)";

using pref::Sheet;
using pref::text;

// Rows need the vertical layout; other content brings its own.
QFrame *card(QVBoxLayout *page, bool rows = true)
{
  auto *frame = new QFrame;
  frame->setObjectName(QStringLiteral("panel"));
  if (rows) {
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(14);
  }
  page->addWidget(frame);
  return frame;
}

QHBoxLayout *row(QFrame *frame, const QString &title, const QString &description)
{
  auto *layout = new QHBoxLayout;
  layout->setSpacing(16);
  auto *labels = new QVBoxLayout;
  labels->setSpacing(1);
  labels->addWidget(text(title, frame, "itemTitle"));
  if (!description.isEmpty())
    labels->addWidget(text(description, frame, "description"));
  layout->addLayout(labels, 1);
  static_cast<QVBoxLayout *>(frame->layout())->addLayout(layout);
  return layout;
}

QCheckBox *settingSwitch(QFrame *frame, const QString &title, const QString &description)
{
  auto *control = new QCheckBox(frame);
  control->setProperty("settingsSwitch", true);
  control->setAccessibleName(title);
  row(frame, title, description)->addWidget(control, 0, Qt::AlignVCenter);
  return control;
}

// Settings pages are cards of edge-to-edge lines. A line can be hidden together with its rule.
QFrame *settingsCard(QVBoxLayout *page)
{
  auto *frame = card(page);
  frame->layout()->setContentsMargins(0, 0, 0, 0);
  frame->layout()->setSpacing(0);
  return frame;
}

QFrame *settingsLine(QFrame *card)
{
  auto *line = new QFrame(card);
  line->setObjectName(QStringLiteral("settingsLine"));
  line->setProperty("divided", card->layout()->count() > 0);
  auto *layout = new QVBoxLayout(line);
  layout->setContentsMargins(16, 12, 16, 12);
  layout->setSpacing(4);
  line->setMinimumHeight(57);
  card->layout()->addWidget(line);
  return line;
}

QComboBox *settingChoice(QFrame *card, const QString &title, const QString &description = {})
{
  auto *line = settingsLine(card);
  auto *choice = new QComboBox(line);
  choice->setAccessibleName(title);
  row(line, title, description)->addWidget(choice, 0, Qt::AlignVCenter);
  return choice;
}

// Two or three choices stay visible side by side.
ChoiceButtons *settingButtons(QFrame *card, const QString &title, const QString &description = {})
{
  auto *line = settingsLine(card);
  auto *choice = new ChoiceButtons(line);
  choice->setAccessibleName(title);
  row(line, title, description)->addWidget(choice, 0, Qt::AlignVCenter);
  return choice;
}

QSpinBox *settingNumber(QFrame *line, const QString &title, const QString &description, const QString &unit)
{
  auto *field = new QSpinBox(line);
  field->setAccessibleName(unit.isEmpty() ? title : QStringLiteral("%1 (%2)").arg(title, unit));
  field->setButtonSymbols(QAbstractSpinBox::NoButtons);
  field->setFixedSize(92, 32);
  auto *content = row(line, title, description);
  auto *value = new QHBoxLayout;
  value->setSpacing(6);
  value->addWidget(field);
  if (!unit.isEmpty())
    value->addWidget(text(unit, line));
  content->addLayout(value);
  return field;
}

QFrame *noticeCard(QBoxLayout *parent)
{
  auto *frame = new QFrame;
  frame->setObjectName(QStringLiteral("notice"));
  auto *body = new QHBoxLayout(frame);
  body->setContentsMargins(14, 11, 14, 11);
  body->setSpacing(12);
  parent->addWidget(frame);
  frame->hide();
  return frame;
}

QPushButton *button(QBoxLayout *layout, QWidget *parent, const QString &title, bool primary = false)
{
  auto *result = new QPushButton(title, parent);
  if (primary)
    result->setObjectName(QStringLiteral("primary"));
  layout->addWidget(result);
  return result;
}

QDialogButtonBox *saveButtons(QDialog &dialog, QVBoxLayout &layout)
{
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
  auto *save = buttons->button(QDialogButtonBox::Save);
  save->setObjectName(QStringLiteral("primary"));
  save->style()->unpolish(save);
  save->style()->polish(save);
  save->setText(ProductView::tr("保存"));
  buttons->button(QDialogButtonBox::Cancel)->setText(ProductView::tr("取消"));
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout.addWidget(buttons);
  return buttons;
}

// In the order each system writes them.
#ifdef Q_OS_MACOS
constexpr std::array kShortcutModifiers{
    std::pair{Qt::MetaModifier, Qt::Key_Meta}, std::pair{Qt::AltModifier, Qt::Key_Alt},
    std::pair{Qt::ShiftModifier, Qt::Key_Shift}, std::pair{Qt::ControlModifier, Qt::Key_Control}};
#else
constexpr std::array kShortcutModifiers{
    std::pair{Qt::ControlModifier, Qt::Key_Control}, std::pair{Qt::AltModifier, Qt::Key_Alt},
    std::pair{Qt::ShiftModifier, Qt::Key_Shift}, std::pair{Qt::MetaModifier, Qt::Key_Meta}};
#endif

// The core has its own names for the modifiers. On macOS its Control is the Control key and its Alt is the
// Command key, while Qt calls those Meta and Control. It cannot register the Option key under any saved name.
int qtModifiers(int core)
{
#ifdef Q_OS_MACOS
  int result = core & Qt::ShiftModifier;
  if (core & Qt::ControlModifier) result |= Qt::MetaModifier;
  if (core & Qt::AltModifier) result |= Qt::ControlModifier;
  if (core & Qt::MetaModifier) result |= Qt::AltModifier;
  return result;
#else
  return core;
#endif
}

QStringList keycaps(int modifiers, int key)
{
  QStringList labels;
  for (const auto &[flag, modifier] : kShortcutModifiers) {
    if (!(modifiers & flag))
      continue;
    auto name = QKeySequence(int(flag)).toString(QKeySequence::NativeText);
    if (name.endsWith(u'+'))
      name.chop(1);
    labels.append(name);
  }
  labels.append(QKeySequence(key).toString(QKeySequence::NativeText));
  return labels;
}

QStringList shortcutKeycaps(const KeySequence &sequence)
{
  const auto &keys = sequence.sequence();
  if (keys.isEmpty() || sequence.isMouseButton())
    return {sequence.toString()};
  int modifiers = 0;
  for (qsizetype i = 0; i + 1 < keys.size(); ++i)
    modifiers |= keys.at(i);
  return keycaps(qtModifiers(modifiers), keys.constLast());
}

QString shortcutText(const KeySequence &sequence)
{
#ifdef Q_OS_MACOS
  return shortcutKeycaps(sequence).join(QString{});
#else
  return shortcutKeycaps(sequence).join(u'+');
#endif
}

KeySequence recordedSequence(QKeyCombination keys)
{
  KeySequence sequence;
#ifdef Q_OS_MACOS
  if (keys.keyboardModifiers().testFlag(Qt::AltModifier))
    return sequence;
#endif
  for (const auto &[flag, key] : {std::pair{Qt::ControlModifier, Qt::Key_Control}, std::pair{Qt::AltModifier, Qt::Key_Alt},
                                  std::pair{Qt::ShiftModifier, Qt::Key_Shift}, std::pair{Qt::MetaModifier, Qt::Key_Meta}})
    if (qtModifiers(flag) & int(keys.keyboardModifiers()))
      sequence.appendKey(key, flag);
  sequence.appendKey(keys.key(), keys.keyboardModifiers());
  return sequence;
}

// The core cannot read every symbol back from its configuration, and the number pad is a different key for each part that registers one.
bool ordinaryKey(QKeyCombination keys)
{
  const auto key = keys.key();
#ifdef Q_OS_MACOS
  const bool arrow = key >= Qt::Key_Left && key <= Qt::Key_Down; // they count as number pad there
#else
  constexpr bool arrow = false;
#endif
  if (key == Qt::Key_Enter || (keys.keyboardModifiers().testFlag(Qt::KeypadModifier) && !arrow))
    return false;
  return key == Qt::Key_Space || key > 0xffff || (key >= Qt::Key_0 && key <= Qt::Key_9) || QChar(ushort(key)).isLetter();
}

QString symbolKeys()
{
  return ProductView::tr("这里不支持符号键和小键盘，请换一个键。");
}

#ifdef Q_OS_WIN
constexpr bool kOneEnter = true; // the system does not tell the two Enter keys apart
#else
constexpr bool kOneEnter = false;
#endif

// Whether the system takes both for the same shortcut.
bool sameKeys(const KeySequence &one, const KeySequence &other)
{
  const auto trigger = [](const KeySequence &keys) {
    auto held = keys.sequence();
    const int key = held.takeLast();
    int modifiers = 0;
    for (const int each : std::as_const(held))
      modifiers |= each;
    return std::pair{modifiers, kOneEnter && key == Qt::Key_Enter ? int(Qt::Key_Return) : key};
  };
  const auto usable = [](const KeySequence &keys) { return keys.valid() && !keys.sequence().isEmpty(); };
  return usable(one) && usable(other) && trigger(one) == trigger(other);
}

bool opensFiles(const KeySequence &keys)
{
  const auto files = pref::fileSharingShortcut();
  return !files.isEmpty() && sameKeys(recordedSequence(files[0]), keys);
}

QString unusableKeys()
{
#ifdef Q_OS_MACOS
  return ProductView::tr("请使用 ⌃、⌘ 或 ⇧ 加一个按键，这里不支持 ⌥。");
#else
  return ProductView::tr("请使用键盘组合键。");
#endif
}

// Actions with a line of their own on the shortcuts page are not listed as rules.
bool listedAsRule(const Action &action)
{
  return std::ranges::none_of(kBindingTypes, [&](auto type) { return action.type() == static_cast<int>(type); });
}

QString ruleText(const Action &action)
{
  const auto target = [&action](const QString &text) {
    const auto names = action.typeComputerNames();
    return action.haveComputers() && !names.isEmpty()
               ? ProductView::tr("%1（%2）").arg(text, names.join(ProductView::tr("、"))) : text;
  };
  const auto keys = shortcutText(action.keySequence());
  switch (static_cast<Action::Type>(action.type())) {
    using enum Action::Type;
  case keyDown:
  case mouseDown: return target(ProductView::tr("按住 %1").arg(keys));
  case keyUp:
  case mouseUp: return target(ProductView::tr("松开 %1").arg(keys));
  case keystroke:
  case mousebutton: return target(ProductView::tr("发送 %1").arg(keys));
  case switchToComputer: return ProductView::tr("切到 %1").arg(action.switchComputerName());
  case switchInDirection:
    return QStringList{ProductView::tr("切到左边的屏幕"), ProductView::tr("切到右边的屏幕"),
                       ProductView::tr("切到上面的屏幕"), ProductView::tr("切到下面的屏幕")}.value(action.switchDirection());
  case switchToNextComputer: return ProductView::tr("切到下一块屏幕");
  case lockCursorToComputer:
    return QStringList{ProductView::tr("锁定或解锁当前屏幕"), ProductView::tr("锁定在当前屏幕"),
                       ProductView::tr("解除屏幕锁定")}.value(action.lockCursorMode());
  case restartAllConnections: return ProductView::tr("重新连接全部设备");
  case microphoneFollow: return ProductView::tr("麦克风跟随键鼠");
  case microphoneFix: return ProductView::tr("麦克风固定在当前设备");
  case microphonePause: return ProductView::tr("暂停麦克风");
  case microphoneOff: return ProductView::tr("关闭麦克风");
  default: return action.text();
  }
}

QList<Action> ruleChoices(const ServerConfig &config)
{
  QList<Action> choices;
  const auto add = [&choices](Action::Type type, const std::function<void(Action &)> &setup = {}) {
    Action action;
    action.setType(static_cast<int>(type));
    if (setup) setup(action);
    choices.append(action);
  };
  using enum Action::Type;
  for (const auto &screen : config.computers())
    if (!screen.isNull())
      add(switchToComputer, [&](Action &action) { action.setSwitchComputerName(screen.name()); });
  for (int direction = 0; direction < 4; ++direction)
    add(switchInDirection, [&](Action &action) { action.setSwitchDirection(direction); });
  add(switchToNextComputer);
  for (int mode = 0; mode < 3; ++mode)
    add(lockCursorToComputer, [&](Action &action) { action.setLockCursorMode(mode); });
#ifdef Q_OS_WIN
  for (const auto type : {microphoneFollow, microphoneFix, microphonePause, microphoneOff})
    add(type);
#endif
  add(restartAllConnections, [](Action &action) { action.setRestartServer(true); });
  return choices;
}

bool systemShortcutAvailable(quint32 virtualKey, Qt::KeyboardModifiers modifiers)
{
#ifdef Q_OS_WIN
  if (virtualKey) {
    const UINT mask = (modifiers.testFlag(Qt::ControlModifier) ? MOD_CONTROL : 0) |
                      (modifiers.testFlag(Qt::AltModifier) ? MOD_ALT : 0) |
                      (modifiers.testFlag(Qt::ShiftModifier) ? MOD_SHIFT : 0) |
                      (modifiers.testFlag(Qt::MetaModifier) ? MOD_WIN : 0);
    // Probe only the new chord, while the sharing process still owns the previous binding.
    static constexpr int probeId = 1;
    if (!RegisterHotKey(nullptr, probeId, mask, virtualKey))
      return false;
    UnregisterHotKey(nullptr, probeId);
  }
#else
  Q_UNUSED(virtualKey);
  Q_UNUSED(modifiers);
#endif
  return true;
}

class ShortcutRecorder final : public QLineEdit
{
public:
  // A recorder on a page also has to know when the user gives up.
  ShortcutRecorder(QWidget *parent, std::function<void(const QKeyEvent &, QLineEdit &)> record,
                   std::function<void()> cancel = {})
      : QLineEdit(parent), m_record(std::move(record)), m_cancel(std::move(cancel))
  {
    setReadOnly(true);
  }

protected:
  bool event(QEvent *event) override
  {
    if (event->type() == QEvent::ShortcutOverride &&
        (captures(*static_cast<QKeyEvent *>(event)) || cancels(*static_cast<QKeyEvent *>(event)))) {
      event->accept();
      return true;
    }
    return QLineEdit::event(event);
  }

  void focusOutEvent(QFocusEvent *event) override
  {
    QLineEdit::focusOutEvent(event);
    if (m_cancel && event->reason() != Qt::PopupFocusReason)
      m_cancel();
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (cancels(*event)) {
      event->accept();
      m_cancel();
      return;
    }
    if (!captures(*event)) {
      event->ignore();
      return;
    }
    if (!event->isAutoRepeat() && event->key() != Qt::Key_AltGr &&
        std::none_of(kShortcutModifiers.begin(), kShortcutModifiers.end(),
                     [event](const auto &modifier) { return event->key() == modifier.second; }))
      m_record(*event, *this);
    event->accept();
  }

private:
  bool cancels(const QKeyEvent &event) const
  {
    return m_cancel && event.key() == Qt::Key_Escape && event.modifiers() == Qt::NoModifier;
  }

  static bool captures(const QKeyEvent &event)
  {
    const auto key = event.key();
    const auto modifiers = event.modifiers();
    if ((key == Qt::Key_Tab || key == Qt::Key_Backtab) &&
        (modifiers == Qt::NoModifier || modifiers == Qt::ShiftModifier))
      return false;
    return (key != Qt::Key_Escape && key != Qt::Key_Return && key != Qt::Key_Enter) ||
           (modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier));
  }

  std::function<void(const QKeyEvent &, QLineEdit &)> m_record;
  std::function<void()> m_cancel;
};

QString stateText(const QString &state)
{
  if (state == "locked") return ProductView::tr("已锁定");
  if (state == "requested") return ProductView::tr("已请求");
  if (state == "offline") return ProductView::tr("离线");
  if (state == "unavailable") return ProductView::tr("未授权或不可用");
  if (state == "failed") return ProductView::tr("失败");
  if (state == "unconfirmed") return ProductView::tr("未确认");
  return {};
}

QString actionCommand(const QString &command, const QString &argument)
{
  return command + QLatin1Char(':') +
    QString::fromLatin1(argument.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool microphoneEnabled(const QString &mode)
{
  return mode == "follow" || mode == "fixed" || mode == "paused";
}

const WorkbenchDevice *layoutDevice(const deskskim::WorkbenchState &state, const QString &name)
{
  const auto &devices = state.devices();
  const auto match = std::find_if(devices.cbegin(), devices.cend(), [&name](const auto &device) {
    return device.name == name;
  });
  return match != devices.cend() ? &*match : nullptr;
}

// The pointer only reaches screens joined edge to edge with the controller.
bool screenReachable(const QAbstractItemModel *model, const QString &primary, const QString &name)
{
  if (!model) return false;
  QSet<QModelIndex> seen;
  QList<QModelIndex> queue;
  for (int row = 0; row < model->rowCount(); ++row)
    for (int column = 0; column < model->columnCount(); ++column)
      if (const auto index = model->index(row, column); !primary.isEmpty() && index.data().toString() == primary)
        queue.append(index);
  while (!queue.isEmpty()) {
    const auto index = queue.takeFirst();
    if (!index.isValid() || index.data().toString().isEmpty() || seen.contains(index)) continue;
    if (index.data().toString() == name) return true;
    seen.insert(index);
    queue << index.siblingAtColumn(index.column() - 1) << index.siblingAtColumn(index.column() + 1)
          << index.siblingAtRow(index.row() - 1) << index.siblingAtRow(index.row() + 1);
  }
  return false;
}

struct ScreenCard
{
  QString name;
  QString system;
  QString status;
  bool online = true;
  bool focused = false;
  bool microphone = false;
  bool sharesSound = false;
  bool playingSound = false;
  bool soundStick = false;   // heard on the controller wherever the mouse is
  bool stickWaiting = false; // chosen for that, but not available now
  bool selected = false;
  bool keyboard = false; // the arrow keys move this one
};

void paintDots(QPainter *painter, const QRect &area)
{
  constexpr int step = 16;
  painter->setPen(Qt::NoPen);
  painter->setBrush(pref::themeColor(u"dot"));
  for (int y = area.top() + step / 2; y <= area.bottom(); y += step)
    for (int x = area.left() + step / 2; x <= area.right(); x += step)
      painter->drawEllipse(QPointF(x, y), 1.1, 1.1);
}

constexpr int kStickBand = 23; // with the outline

void paintScreen(QPainter *painter, const QRectF &area, QFont font, const ScreenCard &card)
{
  const auto ink = pref::themeColor(card.online ? u"ink" : u"soft");
  const auto edge = pref::themeColor(card.selected ? u"accent" : u"line-strong");
  const auto glass = area.adjusted(0, 0, 0, -9);
  painter->setPen(Qt::NoPen);
  painter->setBrush(pref::themeColor(u"line-strong"));
  painter->drawRoundedRect(QRectF(area.left() + area.width() * .32, area.bottom() - 6, area.width() * .36, 4), 2, 2);
  if (card.keyboard) {
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(pref::themeColor(u"accent-soft"), 2));
    painter->drawRoundedRect(glass.adjusted(-2, -2, 2, 2), 9, 9);
  }
  painter->setBrush(!card.online ? QBrush(Qt::NoBrush) :
                    pref::themeColor(card.focused ? u"live-wash" : u"panel"));
  if (card.soundStick) {
    // The band belongs to the screen, so the outline goes over both.
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(glass.adjusted(1, 1, -1, -1), 6, 6);
    QPainterPath screen;
    screen.addRoundedRect(glass.adjusted(1, 1, -1, -1), 6, 6);
    QPainterPath bottom;
    bottom.addRect(QRectF(glass.left(), glass.bottom() - kStickBand, glass.width(), kStickBand));
    painter->fillPath(screen.intersected(bottom), pref::themeColor(card.stickWaiting ? u"line" : u"accent"));
    painter->setBrush(Qt::NoBrush);
  }
  QPen outline(edge, 2);
  if (!card.online)
    outline.setDashPattern({3, 2.2});
  outline.setCapStyle(Qt::FlatCap);
  painter->setPen(outline);
  painter->drawRoundedRect(glass.adjusted(1, 1, -1, -1), 6, 6);

  const auto inner = glass.adjusted(13, 10, -13, card.soundStick ? -kStickBand - 4 : -12);
  const auto line = [&](const QRectF &place, const QString &value, int flags) {
    painter->drawText(place, flags | Qt::AlignLeft,
                      painter->fontMetrics().elidedText(value, Qt::ElideRight, qMax(0, int(place.width()))));
  };
  font.setPixelSize(14);
  font.setWeight(QFont::DemiBold);
  painter->setFont(font);
  painter->setPen(ink);
  line(inner, card.name, Qt::AlignTop);
  font.setPixelSize(12);
  font.setWeight(QFont::Normal);
  painter->setFont(font);
  const auto textHeight = painter->fontMetrics().height();
  // In a low window the name and the state matter more.
  if (!card.system.isEmpty() && inner.height() >= 21 + 2 * textHeight) {
    painter->setPen(pref::themeColor(u"soft"));
    line(inner.adjusted(0, 21, 0, 0), card.system, Qt::AlignTop);
  }
  if (card.soundStick) {
    const auto color = card.stickWaiting ? u"soft" : u"accent-ink";
    const QRectF band(inner.left(), glass.bottom() - kStickBand, inner.width(), kStickBand - 1);
    painter->drawPixmap(QPointF(band.left(), band.center().y() - 7),
                        pref::glyphPixmap(card.stickWaiting ? pref::glyph::speaker : pref::glyph::playing,
                                          pref::themeColor(color), 14, painter->device()->devicePixelRatioF()));
    font.setWeight(QFont::DemiBold);
    painter->setFont(font);
    painter->setPen(pref::themeColor(color));
    line(band.adjusted(19, 0, 0, 0), card.stickWaiting ? ProductView::tr("Sound Stick · 等待") : QStringLiteral("Sound Stick"),
         Qt::AlignVCenter);
    font.setWeight(QFont::Normal);
    painter->setFont(font);
  }
  auto foot = inner;
  const auto icon = [&](const char *shape, qreal x, QStringView color = u"live") {
    painter->drawPixmap(QPointF(x, inner.bottom() - 15), pref::glyphPixmap(shape, pref::themeColor(color), 14,
                                                                           painter->device()->devicePixelRatioF()));
  };
  if (card.microphone) {
    icon(pref::glyph::microphone, foot.right() - 14);
    foot.setRight(foot.right() - 18);
  }
  if (!card.soundStick && (card.playingSound || card.sharesSound)) {
    icon(card.playingSound ? pref::glyph::playing : pref::glyph::speaker, foot.right() - 14,
         card.playingSound ? u"live" : u"soft");
    foot.setRight(foot.right() - 18);
  }
  if (card.focused) {
    font.setWeight(QFont::DemiBold);
    painter->setFont(font);
    if (painter->fontMetrics().horizontalAdvance(card.status) <= foot.width() - 20) {
      icon(pref::glyph::pointer, inner.left());
      foot.setLeft(inner.left() + 20);
    }
  }
  painter->setPen(pref::themeColor(card.focused ? u"live" : u"ink"));
  line(foot, card.status, Qt::AlignBottom);
}

QString soundStick()
{
  return Settings::value(pref::kSoundStick).toString();
}

// The surface below the screens.
class DeskFrame final : public QFrame
{
public:
  using QFrame::QFrame;

  void hold(ComputerSetupView *grid)
  {
    m_grid = grid;
    grid->setParent(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(pref::themeColor(u"line"));
    painter.setBrush(pref::themeColor(u"desk"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 9, 9);
    paintDots(&painter, rect().adjusted(1, 1, -1, -1));
  }

  void resizeEvent(QResizeEvent *) override
  {
    // Five columns and three rows of screens, each with half the gap around it.
    constexpr int maxWidth = 5 * (168 + 8);
    constexpr int maxHeight = 3 * (108 + 8);
    const QSize size(qMin(width() - 34, maxWidth) / 5 * 5, qMin(height() - 18, maxHeight) / 3 * 3);
    if (m_grid)
      m_grid->setGeometry(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size));
  }

private:
  ComputerSetupView *m_grid = nullptr;
};

// The controlled computer's view of the link to its controller.
class ConnectionView final : public QWidget
{
public:
  using QWidget::QWidget;

  void show(const QString &host, const QString &hostSystem, const QString &self, bool pointerHere)
  {
    const auto role = [](const QString &system, const QString &value) {
      return system.isEmpty() ? value : ProductView::tr("%1，%2").arg(system, value);
    };
    // The pointer is on exactly one of the two.
    const auto status = [](bool pointer) { return pointer ? ProductView::tr("键鼠在这里") : ProductView::tr("已连接"); };
    m_host = {host, role(hostSystem, ProductView::tr("主控")), status(!pointerHere), true, !pointerHere};
    m_self = {self, role(deskskim::peer::systemName(), ProductView::tr("本机")), status(pointerHere), true, pointerHere};
    setAccessibleName(ProductView::tr("已连接到 %1").arg(host));
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(pref::themeColor(u"line"));
    painter.setBrush(pref::themeColor(u"desk"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 9, 9);
    constexpr int gap = 56;
    const auto area = rect().adjusted(41, 35, -41, -35);
    const QRectF host(area.left(), area.top(), (area.width() - gap) / 2., area.height());
    const auto self = host.translated(host.width() + gap, 0);
    const auto y = host.center().y();
    QPen link(pref::themeColor(u"live-fill"), 4);
    link.setCapStyle(Qt::FlatCap);
    painter.setPen(link);
    painter.drawLine(QPointF(host.right(), y), QPointF(self.left(), y));
    paintScreen(&painter, host, font(), m_host);
    paintScreen(&painter, self, font(), m_self);
  }

private:
  ScreenCard m_host;
  ScreenCard m_self;
};

void setPrimary(QPushButton *button, bool primary)
{
  const auto style = primary ? QStringLiteral("primary") : QString{};
  if (button->objectName() == style)
    return;
  button->setObjectName(style);
  repolish(button);
}

void setTone(QLabel *dot, const char *tone)
{
  if (dot->property("tone").toString() == QLatin1StringView(tone))
    return;
  dot->setProperty("tone", QString::fromLatin1(tone));
  dot->style()->unpolish(dot);
  dot->style()->polish(dot);
}

void showState(QLabel *label, const std::pair<QString, bool> &state)
{
  label->setText(state.first);
  setTone(label, state.second ? "warn" : "");
}

// What the program that sends the sound of this computer has reported last, a name from return_state.h.
QString storedReturnState()
{
  QFile file(deskskim::returnStatePath(Settings::settingsFile()));
  return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.read(64)).trimmed() : QString{};
}

QLabel *dot(QWidget *parent)
{
  auto *result = new QLabel(parent);
  result->setObjectName(QStringLiteral("dot"));
  result->setFixedSize(8, 8);
  return result;
}

QLabel *shortText(QWidget *parent, const char *style = nullptr)
{
  auto *result = text({}, parent, style);
  result->setWordWrap(false);
  return result;
}
}

namespace {
// A thin track with a round handle. The platform style still places the handle and handles input.
class VolumeSlider final : public QSlider
{
public:
  explicit VolumeSlider(QWidget *parent) : QSlider(Qt::Horizontal, parent)
  {
    setFixedHeight(20);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QStyleOptionSlider option;
    initStyleOption(&option);
    const auto handle = style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
    constexpr qreal radius = 7;
    const qreal y = height() / 2.0;
    const qreal x = std::clamp<qreal>(handle.center().x(), radius, width() - radius);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(pref::themeColor(u"line-strong"));
    painter.drawRoundedRect(QRectF(radius, y - 2, width() - 2 * radius, 4), 2, 2);
    painter.setBrush(pref::themeColor(isEnabled() ? u"accent" : u"off"));
    painter.drawRoundedRect(QRectF(radius, y - 2, x - radius, 4), 2, 2);
    painter.setPen(QPen(pref::themeColor(hasFocus() || underMouse() ? u"accent" : u"line-strong"), 1));
    painter.setBrush(pref::themeColor(u"panel"));
    painter.drawEllipse(QPointF(x, y), radius - 0.5, radius - 0.5);
  }
};
}

LevelMeter::LevelMeter(QWidget *parent, int diameter) : QWidget(parent)
{
  setObjectName(QStringLiteral("levelMeter"));
  setAccessibleName(ProductView::tr("声音大小"));
  setFixedSize(diameter, diameter);
  m_animation.setInterval(33);
  connect(&m_animation, &QTimer::timeout, this, [this] {
    // Rise at once, fall gently, and keep the bars moving while there is sound.
    m_shown = std::max<double>(std::max(0, m_level), m_shown - 6);
    m_phase += 0.45;
    if (m_shown <= 0 && m_level <= 0)
      m_animation.stop();
    update();
  });
}

void LevelMeter::setLevel(int level)
{
  level = std::clamp(level, -1, 100);
  if (level == m_level)
    return;
  m_level = level;
  if (level > 0 || m_shown > 0)
    m_animation.start();
  update();
}

void LevelMeter::paintEvent(QPaintEvent *)
{
  // At rest the bars keep a wave shape, so the badge reads as sound even in silence.
  static constexpr std::array<double, bars> rest{0.3, 0.55, 0.85, 0.55, 0.3};
  static constexpr std::array<double, bars> weight{0.6, 0.85, 1.0, 0.85, 0.6};
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  const bool receiving = m_level >= 0;
  const QRectF badge = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
  painter.setBrush(pref::themeColor(receiving ? u"accent" : u"line"));
  painter.drawEllipse(badge);

  const double side = badge.width();
  const double barWidth = std::max(1.5, side * 0.085);
  const double gap = barWidth * 0.85;
  const double span = bars * barWidth + (bars - 1) * gap;
  const double tallest = side * 0.5;
  const double shortest = barWidth;
  const double left = badge.center().x() - span / 2;
  painter.setBrush(pref::themeColor(receiving ? u"accent-ink" : u"off"));
  for (int i = 0; i < bars; ++i) {
    const double wobble = 0.75 + 0.25 * std::sin(m_phase + i * 1.3);
    const double sound = std::clamp(m_shown / 100 * weight[i] * wobble, 0.0, 1.0);
    // Sound lifts each bar from its resting height towards the full height.
    const double fraction = rest[i] * 0.6 + (1 - rest[i] * 0.6) * sound;
    const double barHeight = shortest + (tallest - shortest) * fraction;
    const QRectF bar(left + i * (barWidth + gap), badge.center().y() - barHeight / 2, barWidth, barHeight);
    painter.drawRoundedRect(bar, barWidth / 2, barWidth / 2);
  }
}

namespace {

class LayoutCards : public QStyledItemDelegate
{
public:
  LayoutCards(const deskskim::WorkbenchState *state, QObject *parent) : QStyledItemDelegate(parent), m_state(state) {}

  bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option,
                 const QModelIndex &index) override
  {
    const auto name = index.data().toString();
    if (!m_state || !event || event->type() != QEvent::ToolTip || name.isEmpty())
      return QStyledItemDelegate::helpEvent(event, view, option, index);

    auto tooltip = index.data(Qt::ToolTipRole).toString();
    // The original model tooltip contains markup, so escape the live address too.
    const auto *device = layoutDevice(*m_state, name);
    const auto address = name == view->property("primary").toString() ? view->property("localAddress").toString() :
                         device ? device->address : QString{};
    tooltip += QStringLiteral("<br>") +
               (address.isEmpty() ? ProductView::tr("IP 地址 · 未获取") : ProductView::tr("IP 地址 · %1").arg(address)).toHtmlEscaped();
    if (device && device->input && !device->primary)
      tooltip += QStringLiteral("<br>") + (device->sharesSound && soundStick() == name ? ProductView::tr("声音 · Sound Stick 已开启，一直在主控播放") :
                                           device->playingSound ? ProductView::tr("声音 · 正在主控播放") :
                                           device->sharesSound ? ProductView::tr("声音 · 已开启，鼠标移过去时播放") :
                                                                 ProductView::tr("声音 · 未开启")).toHtmlEscaped();
    QToolTip::showText(event->globalPos(), tooltip, view->viewport(), option.rect);
    return true;
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
  {
    const auto name = index.data().toString();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    const auto *view = qobject_cast<const ComputerSetupView *>(parent());
    if (name.isEmpty()) {
      painter->restore();
      return;
    }
    bool online = !m_state;
    bool receiving = false;
    bool sharesSound = false;
    bool playingSound = false;
    auto status = m_state ? ProductView::tr("等待状态") : QString{};
    if (view && m_state) {
      online = isOnline(*view, name);
      const bool sharing = view->property("running").toBool();
      if (view->property("primary").toString() == name)
        status = ProductView::tr("本机");
      else if (!sharing)
        status = ProductView::tr("未共享");
      for (const auto &peer : m_state->devices()) {
        if (peer.name != name || !sharing) continue;
        receiving = online && peer.receivingAudio && microphoneEnabled(m_state->microphoneMode());
        sharesSound = online && peer.sharesSound;
        playingSound = online && peer.playingSound;
        if (peer.primary) status = ProductView::tr("本机");
        else if (peer.input)
          status = screenReachable(index.model(), view->property("primary").toString(), name) ? ProductView::tr("已连接")
                                                                                              : ProductView::tr("鼠标到不了");
        else if (view->property("known").toStringList().contains(name)) status = ProductView::tr("已断开");
        else status = ProductView::tr("待配对");
        break;
      }
      paintGates(painter, option.rect, index, *view, online);
    }
    const bool focused = online && m_state && m_state->focus() == name;
    if (focused)
      status = ProductView::tr("键鼠在这里");
    const bool chosen = m_state && soundStick() == name;
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    paintScreen(painter, QRectF(option.rect).adjusted(4, 4, -4, -4), option.font,
                {name, view ? view->property("systems").toMap().value(name).toString() : QString{}, status, online, focused,
                 receiving, sharesSound, playingSound, chosen, chosen && !sharesSound, selected, selected && view && view->hasFocus() && view->property("keyboard").toBool()});
    painter->restore();
  }

private:
  bool isOnline(const ComputerSetupView &view, const QString &name) const
  {
    if (!view.property("running").toBool())
      return false;
    if (view.property("primary").toString() == name)
      return true;
    const auto *device = layoutDevice(*m_state, name);
    return device && (device->primary || device->input);
  }

  // A bar on each shared edge marks where the pointer crosses.
  void paintGates(QPainter *painter, const QRect &cell, const QModelIndex &index, const ComputerSetupView &view,
                  bool online) const
  {
    const auto gate = [&](int rows, int columns, const QRectF &bar) {
      const auto neighbour = index.sibling(index.row() + rows, index.column() + columns).data().toString();
      if (neighbour.isEmpty())
        return;
      painter->setPen(Qt::NoPen);
      painter->setBrush(pref::themeColor(online && isOnline(view, neighbour) ? u"live-fill" : u"line-strong"));
      painter->drawRect(bar);
    };
    const QRectF r(cell);
    gate(0, -1, {r.left(), r.top() + 16, 2, r.height() - 41});
    gate(0, 1, {r.right() - 2, r.top() + 16, 2, r.height() - 41});
    gate(-1, 0, {r.left() + 18, r.top(), r.width() - 36, 1});
    gate(1, 0, {r.left() + 18, r.bottom() - 3, r.width() - 36, 3});
  }

  const deskskim::WorkbenchState *m_state;
};
}

#ifdef Q_OS_MACOS
namespace {
// The native style lets layouts overlap the edges of its own controls. Ours are drawn by the style sheet and need
// their full size.
class WholeWidgetStyle final : public QProxyStyle
{
public:
  QRect subElementRect(SubElement element, const QStyleOption *option, const QWidget *widget) const override
  {
    switch (element) {
    case SE_CheckBoxLayoutItem:
    case SE_ComboBoxLayoutItem:
    case SE_DateTimeEditLayoutItem:
    case SE_LabelLayoutItem:
    case SE_ProgressBarLayoutItem:
    case SE_PushButtonLayoutItem:
    case SE_RadioButtonLayoutItem:
    case SE_SliderLayoutItem:
    case SE_SpinBoxLayoutItem:
    case SE_ToolButtonLayoutItem:
    case SE_FrameLayoutItem:
    case SE_GroupBoxLayoutItem:
    case SE_TabWidgetLayoutItem:
      return option->rect;
    default:
      return QProxyStyle::subElementRect(element, option, widget);
    }
  }
};
}
#endif

ChoiceButtons::ChoiceButtons(QWidget *parent) : QFrame(parent), m_group(new QButtonGroup(this))
{
  setObjectName(QStringLiteral("choice"));
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(1, 1, 1, 1);
  layout->setSpacing(0);
  setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(m_group, &QButtonGroup::idClicked, this, &ChoiceButtons::activated);
}

void ChoiceButtons::addItem(const QString &title, const QVariant &data)
{
  auto *option = new QPushButton(title, this);
  option->setCheckable(true);
  option->setProperty("edge", m_data.isEmpty() ? QStringLiteral("first") : QStringLiteral("last"));
  if (m_data.size() > 1)
    m_group->button(int(m_data.size()) - 1)->setProperty("edge", QStringLiteral("middle"));
  m_group->addButton(option, int(m_data.size()));
  m_data.append(data);
  layout()->addWidget(option);
}

void ChoiceButtons::setCurrentIndex(int index)
{
  if (auto *option = m_group->button(index))
    option->setChecked(true);
}

int ChoiceButtons::currentIndex() const
{
  return m_group->checkedId();
}

QIcon ProductView::applicationIcon()
{
  loadProductGlyphs();
  return QIcon(QStringLiteral(":/deskskim/product/app-icon.png"));
}

QIcon ProductView::trayIcon(bool symbolic)
{
  QIcon icon;
  for (int size : {16, 20, 24, 32, 48, 64}) {
    QPixmap glyph(size, size);
    glyph.fill(Qt::transparent);
    QPainter p(&glyph);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24., size / 24.);
    const auto ink = QApplication::palette().color(QPalette::WindowText);
    p.setPen(QPen(symbolic ? ink : QColor(Qt::white), 1.6));
    p.setBrush(symbolic ? QApplication::palette().color(QPalette::Window) : QColor("#4338aa"));
    p.drawRoundedRect(QRectF(1.5, 3, 13, 11), 2, 2);
    p.drawRoundedRect(QRectF(9, 10, 13.5, 11), 2, 2);
    p.drawLine(QPointF(13, 17.5), QPointF(18.5, 17.5));
    p.end();
    icon.addPixmap(glyph);
  }
#ifdef Q_OS_MAC
  icon.setIsMask(symbolic);
#endif
  return icon;
}

// Before the first widget is styled, so that none keeps the old font or measures.
void ProductView::prepareApplication()
{
  static bool prepared = false;
  if (std::exchange(prepared, true))
    return;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
  // Named explicitly, because the automatic substitute for Chinese text ignores bold.
  auto font = QApplication::font();
#ifdef Q_OS_MACOS
  QApplication::setStyle(new WholeWidgetStyle);
  font.setFamilies({font.family(), QStringLiteral("PingFang SC")});
#else
  font.setFamilies({font.family(), QStringLiteral("Microsoft YaHei UI")});
#endif
  QApplication::setFont(font);
#endif
}

QString ProductView::styleSheetForWindow()
{
  auto sheet = pref::themed(QString::fromUtf8(kStyle));
#ifndef Q_OS_MACOS
  sheet += pref::themed(QString::fromUtf8(kScrollBars));
#endif
  if (pref::darkTheme()) {
    static const QRegularExpression switches(QStringLiteral("(switch-[a-z-]+)\\.svg"));
    sheet.replace(switches, QStringLiteral("\\1-dark.svg"));
  }
  return sheet;
}

void ProductView::styleLayoutGrid(ComputerSetupView &grid, const deskskim::WorkbenchState *state)
{
  grid.setShowGrid(false);
  grid.setItemDelegate(new LayoutCards(state, &grid));
}

ProductView::ProductView(MainWindow &window, const ProductView *previous) : QWidget(&window), m_window(window)
{
  if (previous) {
    previous->saveLayoutDraft();
    m_state = previous->m_state;
    m_lastObserved = previous->m_lastObserved;
    m_dropped = previous->m_dropped;
    m_lastSettings = previous->m_lastSettings;
    m_coreSettings = previous->m_coreSettings;
    m_corePointerSpeeds = previous->m_corePointerSpeeds;
    m_coreSoundStick = previous->m_coreSoundStick;
    m_audioReceiving = previous->m_audioReceiving;
    m_clientState = previous->m_clientState;
    m_eventDevice = previous->m_eventDevice;
    m_pointerHere = previous->m_pointerHere;
    m_recovery = previous->m_recovery;
    m_recovery->disconnect(previous);
    m_recovery->setParent(this);
    m_switching = previous->m_switching;
    m_returnProblem = previous->m_returnProblem;
    m_returnOver = previous->m_returnOver;
    m_returnCheck = previous->m_returnCheck;
    if (m_returnCheck) {
      m_returnCheck->disconnect(previous);
      m_returnCheck->setParent(this);
      followReturnCheck();
    }
  } else {
    // An attempt that was cut short says nothing about the address.
    if (!deskskim::discovery::foundAddress().confirmed)
      deskskim::discovery::clearFoundAddress();
    m_recovery = new deskskim::discovery::Recovery(this);
  }
  m_switchAddress = [this] {
    if (m_window.m_coreProcess.isStarted())
      restartCore();
    else
      m_window.startCore();
  };
  m_answered.setSingleShot(true);
  m_answered.setInterval(kAnswerValid);
  connect(&m_answered, &QTimer::timeout, this, &ProductView::lookForController);
  followRecovery();
  m_finder = finderSetup ? new deskskim::discovery::Finder(*finderSetup, this) : new deskskim::discovery::Finder(this);
  connect(m_finder, &deskskim::discovery::Finder::found, this, &ProductView::showFoundController);
  connect(m_finder, &deskskim::discovery::Finder::finished, this, [this] {
    QStringList answered;
    for (const auto &controller : m_finder->controllers())
      answered.append(controller.identity);
    keepFoundControllers(answered);
    refresh();
  });
  if (!previous)
    rememberCoreSettings();
  // A running core keeps the settings it started with.
  // A controlled computer learns where the pointer is from its core's log.
  connect(&m_window.m_coreProcess, &deskflow::gui::CoreProcess::logLine, this, [this](const QString &line) {
    if (m_window.coreMode() != Mode::Client)
      return;
    const bool entering = line.contains(QStringLiteral("entering computer"));
    if (!entering && !line.contains(QStringLiteral("leaving computer")))
      return;
    if (m_pointerHere != entering) {
      m_pointerHere = entering;
      refresh();
    }
  });
  // A new connection starts with the pointer on the controller.
  connect(&m_window.m_coreProcess, &deskflow::gui::CoreProcess::connectionStateChanged, this, [this](auto state) {
    if (state != deskflow::core::ConnectionState::Connected) {
      m_pointerHere = false;
      m_returnOver.clear();
    }
  });
  connect(&m_window.m_coreProcess, &deskflow::gui::CoreProcess::processStateChanged, this, [this](auto state) {
    if (state == deskflow::core::ProcessState::Starting || state == deskflow::core::ProcessState::Started)
      rememberCoreSettings();
    // What the last connection left there says nothing about the next one.
    if (state == deskflow::core::ProcessState::Starting) {
      m_returnProblem.clear();
      m_returnOver.clear();
      QFile::remove(deskskim::returnStatePath(Settings::settingsFile()));
    }
    if (state == deskflow::core::ProcessState::Started)
      m_switching = {};
  });
  connect(&m_window.m_coreProcess, &deskflow::gui::CoreProcess::verifiedController, this,
          &ProductView::reachedController);
  connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
    stopReturnCheck();
    if (m_window.m_product == this && m_window.m_saveOnExit)
      saveLayoutDraft();
  });
  setObjectName(QStringLiteral("product"));
  setAttribute(Qt::WA_StyledBackground);
  // Keep the initial focus off the navigation; its ring would look like a second selection.
  setFocusPolicy(Qt::ClickFocus);
  setFocus();
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  m_roles = buildRoles();
  m_roles->hide();
  root->addWidget(m_roles);
  m_shell = new QWidget(this);
  root->addWidget(m_shell);
  auto *outer = new QHBoxLayout(m_shell);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);
  auto *side = new QFrame(this);
  side->setObjectName(QStringLiteral("sidebar"));
  side->setFixedWidth(172);
  auto *navigation = new QVBoxLayout(side);
  navigation->setContentsMargins(10, 17, 10, 12);
  navigation->setSpacing(2);
  auto *brand = new QHBoxLayout;
  brand->setContentsMargins(8, 0, 0, 0);
  brand->setSpacing(9);
  auto *icon = new QLabel(side);
  icon->setPixmap(applicationIcon().pixmap(QSize(26, 26)));
  brand->addWidget(icon);
  auto *brandName = text(QStringLiteral("DeskSkim"), side, "brand");
  brand->addWidget(brandName, 1);
  navigation->addLayout(brand);
  navigation->addSpacing(18);
  const std::array labels{tr("设备"), tr("文件"), tr("快捷操作"), tr("声音"), tr("通用"), tr("切屏"), tr("诊断"),
                          tr("权限"), tr("滚动与键盘"), tr("自动启停"), tr("高级")};
  const auto openPage = [this](Page page) {
    if (page == Diagnostics) showDiagnostics();
    else selectPage(page);
  };
  for (const auto page : {Devices, Files, Controller}) {
    m_navigation[page] = button(navigation, side, labels[page]);
    m_navigation[page]->setProperty("title", labels[page]);
    m_navigation[page]->setAccessibleName(labels[page]);
    connect(m_navigation[page], &QPushButton::clicked, this, [openPage, page] { openPage(page); });
  }
  auto *files = new QHBoxLayout(m_navigation[Files]);
  files->setContentsMargins(0, 0, 10, 0);
  files->addStretch();
  m_filesBadge = shortText(m_navigation[Files], "badge");
  m_filesBadge->setFixedSize(18, 18);
  m_filesBadge->setAlignment(Qt::AlignCenter);
  m_filesBadge->setAttribute(Qt::WA_TransparentForMouseEvents);
  m_filesBadge->hide();
  files->addWidget(m_filesBadge);
  m_settingsButton = button(navigation, side, tr("设置"));
  m_settingsButton->setProperty("title", tr("设置"));
  m_settingsButton->setAccessibleName(tr("设置"));
  connect(m_settingsButton, &QPushButton::clicked, this, [this] { selectPage(m_lastSettings); });

  auto *settings = new QWidget(this);
  settings->setObjectName(QStringLiteral("settingsNavigation"));
  settings->setFixedWidth(20 + 136);
  m_settingsNavigation = settings;
  auto *sections = new QVBoxLayout(settings);
  sections->setContentsMargins(20, kPageTopMargin, 0, 20);
  sections->setSpacing(1);
  m_settingsTitle = text(tr("设置"), settings, "pageTitle");
  sections->addWidget(m_settingsTitle);
  sections->addSpacing(kSettingsHeadingGap);
  const auto section = [&](Page page) {
    m_navigation[page] = button(sections, settings, labels[page]);
    connect(m_navigation[page], &QPushButton::clicked, this, [openPage, page] { openPage(page); });
  };
  for (const auto page : {Preferences, Permissions, Audio, ServerSettings, Scrolling, Automation})
    section(page);
  auto *settingsRule = new QFrame(settings);
  settingsRule->setObjectName(QStringLiteral("separator"));
  settingsRule->setFixedHeight(1);
  sections->addSpacing(6);
  sections->addWidget(settingsRule);
  sections->addSpacing(6);
  section(Diagnostics);
  section(Advanced);
  sections->addStretch();
  for (auto *parent : {static_cast<QWidget *>(side), settings})
    for (auto *tab : parent->findChildren<QPushButton *>()) {
      tab->setObjectName(QStringLiteral("navigation"));
      tab->setProperty("section", parent == settings);
      tab->setCheckable(true);
    }
  navigation->addStretch();
  auto *rule = new QFrame(side);
  rule->setObjectName(QStringLiteral("separator"));
  rule->setFixedHeight(1);
  navigation->addWidget(rule);
  navigation->addSpacing(10);
  // This computer's name, then its role beside the button that changes it.
  auto *self = new QVBoxLayout;
  self->setContentsMargins(10, 0, 0, 10);
  self->setSpacing(6);
  m_selfName = shortText(side, "itemTitle");
  self->addWidget(m_selfName);
  auto *roleLine = new QHBoxLayout;
  roleLine->setSpacing(8);
  m_role = shortText(side, "description");
  roleLine->addWidget(m_role, 1, Qt::AlignVCenter);
  auto *changeRole = button(roleLine, side, tr("更换角色"));
  changeRole->setObjectName(QStringLiteral("changeRole"));
  changeRole->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  connect(changeRole, &QPushButton::clicked, this, &ProductView::editRole);
  self->addLayout(roleLine);
  navigation->addLayout(self);
  outer->addWidget(side);
  m_sidebar = side;
  m_wideOnly = {brandName, rule, m_role, m_selfName, changeRole};

  auto *workspace = new QVBoxLayout;
  workspace->setContentsMargins(0, 0, 0, 0);
  workspace->setSpacing(0);
  // The top bar only says what is happening right now.
  auto *chrome = new QFrame(this);
  chrome->setObjectName(QStringLiteral("chrome"));
  chrome->setMinimumHeight(55);
  auto *bar = new QHBoxLayout(chrome);
  bar->setContentsMargins(20, 9, 20, 9);
  bar->setSpacing(7);
  m_stateDot = dot(chrome);
  bar->addWidget(m_stateDot);
  auto *focus = new QHBoxLayout;
  focus->setSpacing(4);
  m_focus = shortText(chrome);
  focus->addWidget(m_focus);
  m_focusName = shortText(chrome, "itemTitle");
  focus->addWidget(m_focusName);
  bar->addLayout(focus);
  m_returnHome = button(bar, chrome, tr("回到主控"));
  m_returnHome->setObjectName(QStringLiteral("link"));
  connect(m_returnHome, &QPushButton::clicked, this, [this] { m_window.m_coreProcess.sendWorkbenchAction("returnPrimary"); });
  bar->addStretch();
  m_microphoneDot = dot(chrome);
  bar->addWidget(m_microphoneDot);
  m_microphoneMeter = new LevelMeter(chrome, 20);
  m_microphoneMeter->hide();
  bar->addWidget(m_microphoneMeter);
  m_microphoneState = shortText(chrome);
  bar->addWidget(m_microphoneState);
  m_toggleMic = new QCheckBox(chrome);
  m_toggleMic->setProperty("settingsSwitch", true);
  m_toggleMic->setObjectName(QStringLiteral("toggleMicrophone"));
  m_toggleMic->setAccessibleName(tr("共享麦克风"));
  bar->addSpacing(3);
  bar->addWidget(m_toggleMic);
  connect(m_toggleMic, &QCheckBox::clicked, this, [this](bool enabled) {
    rememberMicrophone(enabled);
    if (enabled)
      shareMicrophone();
    else
      m_window.m_coreProcess.sendWorkbenchAction("off");
  });
  // The rule and the space around it come and go together.
  m_serviceRule = new QWidget(chrome);
  auto *ruleBox = new QHBoxLayout(m_serviceRule);
  ruleBox->setContentsMargins(8, 0, 8, 0);
  auto *serviceLine = new QFrame(m_serviceRule);
  serviceLine->setObjectName(QStringLiteral("separator"));
  serviceLine->setFixedSize(1, 22);
  ruleBox->addWidget(serviceLine);
  bar->addWidget(m_serviceRule);
  m_serviceDot = dot(chrome);
  bar->addWidget(m_serviceDot);
  m_service = shortText(chrome);
  m_service->setAccessibleName(tr("共享状态"));
  bar->addWidget(m_service);
  bar->addSpacing(3);
  m_toggle = button(bar, chrome, tr("开始共享"), true);
  m_toggle->setAccessibleName(tr("启动或停止共享"));
  connect(m_toggle, &QPushButton::clicked, this, [this] {
    if (m_window.m_coreProcess.isStarted())
      m_window.stopCore();
    else {
      if (m_window.coreMode() == Mode::Client) m_window.m_checkedServers.clear();
      m_window.startCore();
    }
    refresh();
  });
  workspace->addWidget(chrome);
#ifdef Q_OS_MACOS
  m_accessibilityNotice = new QWidget(this);
  auto *strip = new QVBoxLayout(m_accessibilityNotice);
  strip->setContentsMargins(20, 14, 20, 0);
  auto *banner = new QFrame(m_accessibilityNotice);
  banner->setObjectName(QStringLiteral("notice"));
  strip->addWidget(banner);
  auto *notice = new QHBoxLayout(banner);
  notice->setContentsMargins(14, 9, 11, 9);
  auto *instructions = text(tr("在“辅助功能”中允许 DeskSkim 控制这台电脑。如果列表中没有 DeskSkim，请用加号添加“应用程序”里的 DeskSkim，再回来连接。"), m_accessibilityNotice);
  instructions->setWordWrap(true);
  notice->addWidget(instructions, 1);
  connect(button(notice, m_accessibilityNotice, tr("打开辅助功能设置")), &QPushButton::clicked, this, [] {
    QDesktopServices::openUrl(QUrl("x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"));
  });
  workspace->addWidget(m_accessibilityNotice);
  connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
    if (state == Qt::ApplicationActive)
      refresh();
  });
#endif
  m_pages = new QStackedWidget(this);
  auto *content = new QHBoxLayout;
  content->setContentsMargins(0, 0, 0, 0);
  content->setSpacing(0);
  content->addWidget(settings);
  content->addWidget(m_pages, 1);
  workspace->addLayout(content, 1);
  m_reconnect = new QFrame(this);
  m_reconnect->setObjectName(QStringLiteral("applyBar"));
  m_reconnect->hide();
  auto *reconnect = new QHBoxLayout(m_reconnect);
  reconnect->setContentsMargins(20, 10, 20, 10);
  reconnect->setSpacing(10);
  m_reconnectText = text({}, m_reconnect);
  reconnect->addWidget(m_reconnectText, 1);
  auto *apply = button(reconnect, m_reconnect, tr("现在重连"), true);
  connect(apply, &QPushButton::clicked, this, [this] {
    restartCore();
    refresh();
  });
  workspace->addWidget(m_reconnect);
  outer->addLayout(workspace, 1);

  buildDevices(addPage(Devices, labels[Devices], {}));
  m_files = new PeerPanel(m_pages, [this](int waiting) {
    m_filesBadge->setText(QString::number(waiting));
    m_filesBadge->setVisible(waiting > 0);
    m_navigation[Files]->setAccessibleName(waiting > 0 ? tr("文件，%1 个待处理").arg(waiting) : tr("文件"));
    // The sender waits for an answer, so show the question.
    if (waiting > 0 && m_pages->currentIndex() != Files) selectPage(Files);
  });
  m_pages->insertWidget(Files, m_files);
  buildController(addPage(Controller, labels[Controller], {}));
  buildAudio(addPage(Audio, {}, {}));
  buildPreferences(addPage(Preferences, {}, {}));
  buildServerSettings(addPage(ServerSettings, {}, {}));
  buildDiagnostics(addPage(Diagnostics, {}, {}));
  buildPermissions(addPage(Permissions, {}, tr("这里决定已配对的设备能对这台电脑做什么。每台电脑各自设置。")));
  buildScrolling(addPage(Scrolling, {}, {}));
  buildAutomation(addPage(Automation, {}, {}));
  buildAdvanced(addPage(Advanced, {}, tr("大多数情况下不用改。")));
  connect(Settings::instance(), &Settings::settingsWritableChanged, this, [this] { refresh(); });
  updateAddress();
  auto *ipTimer = new QTimer(this);
  connect(ipTimer, &QTimer::timeout, this, &ProductView::updateAddress);
  ipTimer->start(5000);
  auto *receiverTimer = new QTimer(this);
  connect(receiverTimer, &QTimer::timeout, this, [this] {
    if (m_window.coreMode() == Mode::Client) refreshAudio(false);
    if (m_pages->currentIndex() == Diagnostics) renderEvents();
  });
  receiverTimer->start(1000);
  auto *levelTimer = new QTimer(this);
  connect(levelTimer, &QTimer::timeout, this, [this] {
    if (m_microphoneMeter->isVisible() || m_receiverMeter->isVisible())
      showReceivedLevel();
  });
  levelTimer->start(100);
  pref::applyAppearance();
  connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &ProductView::applyTheme);
  applyTheme();
  selectPage(Devices);
  m_files->devicesChanged = [this] { refresh(); };
}

ProductView::~ProductView()
{
  // While it is destroyed with the other children it would still report here.
  stopReturnCheck();
}

QWidget *ProductView::addPage(Page page, const QString &title, const QString &description)
{
  auto *scroll = new QScrollArea(m_pages);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto *surface = new QWidget(scroll);
  surface->setObjectName(QStringLiteral("page"));
  auto *layout = new QVBoxLayout(surface);
  layout->setContentsMargins(20, kPageTopMargin, 20, 24);
  layout->setSpacing(title.isEmpty() ? kSettingsCardGap : 16);
  if (!title.isEmpty()) {
    auto *heading = text(title, surface, "pageTitle");
    auto *summary = text(description, surface, "description");
    auto *labels = new QVBoxLayout;
    labels->setSpacing(0);
    labels->addWidget(heading);
    labels->addWidget(summary);
    summary->setVisible(!description.isEmpty() || page == Devices);
    auto *header = new QHBoxLayout;
    header->addLayout(labels, 1);
    layout->addLayout(header);
    if (page == Devices) {
      m_homeHeader = header;
      m_homeTitle = heading;
      m_homeDescription = summary;
    }
  } else if (!description.isEmpty()) {
    layout->addWidget(text(description, surface, "description"));
  }
  scroll->setWidget(surface);
  m_pages->insertWidget(page, scroll);
  return surface;
}

void ProductView::buildDevices(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  const auto plain = [&] {
    auto *frame = new QFrame(page);
    frame->setObjectName(QStringLiteral("plain"));
    auto *body = new QVBoxLayout(frame);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(16);
    layout->addWidget(frame);
    return frame;
  };
  const auto banner = [](QFrame *parent) { return noticeCard(static_cast<QVBoxLayout *>(parent->layout())); };
  m_encryptionNotice = noticeCard(layout);
  m_encryptionText = text({}, m_encryptionNotice);
  auto *encryption = static_cast<QHBoxLayout *>(m_encryptionNotice->layout());
  encryption->addWidget(m_encryptionText, 1);
  connect(button(encryption, m_encryptionNotice, tr("恢复加密")), &QPushButton::clicked, this, &ProductView::restoreEncryption);
  connect(button(encryption, m_encryptionNotice, tr("暂不")), &QPushButton::clicked, this, [this] {
    Settings::setValue(pref::kEncryptionNoticeDismissed, true);
    Settings::save();
    refresh();
  });
  m_hostPanel = plain();
  auto *host = static_cast<QVBoxLayout *>(m_hostPanel->layout());
  m_pairingNotice = banner(m_hostPanel);
  auto *notice = static_cast<QHBoxLayout *>(m_pairingNotice->layout());
  auto *noticeText = text({}, m_pairingNotice, "pairingNotice");
  notice->addWidget(noticeText, 1);
  connect(button(notice, m_pairingNotice, tr("核对配对码…")), &QPushButton::clicked, this, [this] {
    m_window.reviewPendingPeer();
  });
  connect(button(notice, m_pairingNotice, tr("忽略")), &QPushButton::clicked, this, [this] {
    // Remember the device so its retries do not bring the notice back.
    if (!m_window.m_pendingPeers.isEmpty())
      m_window.m_checkedClients.append(m_window.m_pendingPeers.takeFirst().section(u' ', 0, 0));
    refresh();
  });
  m_offlineNotice = banner(m_hostPanel);
  auto *offline = static_cast<QHBoxLayout *>(m_offlineNotice->layout());
  auto *offlineLabels = new QVBoxLayout;
  offlineLabels->setSpacing(0);
  m_offlineTitle = text({}, m_offlineNotice, "itemTitle");
  offlineLabels->addWidget(m_offlineTitle);
  offlineLabels->addWidget(text(tr("主控正在重试。请确认那台电脑已登录桌面，并且和主控在同一网络。"), m_offlineNotice));
  offline->addLayout(offlineLabels, 1);
  connect(button(offline, m_offlineNotice, tr("查看记录")), &QPushButton::clicked, this, [this] {
    showDeviceEvents(m_dropped.size() == 1 ? m_dropped.constFirst() : QString{});
  });
  m_layoutState = text({}, m_hostPanel, "description");
  m_layoutState->hide();
  host->addWidget(m_layoutState);
  auto *desk = new DeskFrame(m_hostPanel);
  m_desk = desk;
  desk->setFixedHeight(366);
  host->addWidget(desk);
  m_layoutGrid = new ComputerSetupView(desk);
  desk->hold(m_layoutGrid);
  m_layoutGrid->setObjectName(QStringLiteral("topology"));
  styleLayoutGrid(*m_layoutGrid, &m_state);
  m_layoutGrid->setAccessibleName(tr("屏幕位置"));
  m_layoutGrid->setAccessibleDescription(tr("按 Tab 选择设备，按方向键移动位置。"));
  m_layoutGrid->setFrameShape(QFrame::NoFrame);
  m_layoutGrid->setTabKeyNavigation(false);
  m_layoutGrid->installEventFilter(this);
  m_layoutGrid->viewport()->installEventFilter(this);
  m_applyLayoutTimer = new QTimer(this);
  m_applyLayoutTimer->setSingleShot(true);
  connect(m_applyLayoutTimer, &QTimer::timeout, this, &ProductView::applyLayout);
  m_pending = new QComboBox(m_hostPanel);
  m_pending->setAccessibleName(tr("待摆放的已配对设备"));
  host->addWidget(m_pending);
  connect(m_pending, &QComboBox::activated, this, [this](int index) {
    if (index > 0) addScreen(m_pending->itemData(index).toString());
  });
  m_editLayout = button(m_homeHeader, page, tr("添加设备"), true);
  connect(m_editLayout, &QPushButton::clicked, this, [this] {
    addDevice();
  });
  buildDeviceDetails(host);

  m_clientPanel = plain();
  auto *client = static_cast<QVBoxLayout *>(m_clientPanel->layout());
  m_connection = new ConnectionView(m_clientPanel);
  m_connection->setFixedHeight(208);
  client->addWidget(m_connection);
  buildFoundControllers(client);
  auto *connection = settingsCard(client);
  auto *addressLine = settingsLine(connection);
  m_address = new QLineEdit(addressLine);
  m_address->setAccessibleName(tr("主控地址"));
  m_address->setPlaceholderText(tr("主机名或 IP 地址"));
  m_address->setFixedWidth(167);
  auto *address = row(addressLine, tr("主控地址"), QStringLiteral(" "));
  m_addressNote = addressLine->findChild<QLabel *>(QStringLiteral("description"));
  address->addWidget(m_address, 0, Qt::AlignVCenter);
  m_changeAddress = button(address, addressLine, tr("连接"));
  address->setAlignment(m_changeAddress, Qt::AlignVCenter);
  connect(m_changeAddress, &QPushButton::clicked, this, &ProductView::connectToAddress);
  connect(m_address, &QLineEdit::returnPressed, this, &ProductView::connectToAddress);
  // While connected, a new address waits for the button.
  connect(m_address, &QLineEdit::editingFinished, this, [this] {
    if (m_window.m_coreProcess.isStarted() || !m_address->isModified())
      return;
    m_address->setModified(false);
    m_window.setProductAddress(m_address->text().trimmed());
    refresh();
  });
  connect(m_address, &QLineEdit::textChanged, this, [this] {
    const bool filled = !m_address->text().trimmed().isEmpty();
    m_changeAddress->setEnabled(filled);
    m_toggle->setEnabled(m_window.m_coreProcess.isStarted() || filled);
  });

  auto *heading = new QHBoxLayout;
  m_permissionsTitle = text({}, m_clientPanel, "sectionTitle");
  heading->addWidget(m_permissionsTitle, 1);
  auto *edit = button(heading, m_clientPanel, tr("修改权限"));
  edit->setObjectName(QStringLiteral("link"));
  connect(edit, &QPushButton::clicked, this, &ProductView::editDevicePermissions);
  client->addLayout(heading);
  auto *permissions = new QGridLayout(card(client, false));
  permissions->setContentsMargins(16, 15, 16, 15);
  permissions->setHorizontalSpacing(8);
  permissions->setVerticalSpacing(18);
  permissions->setColumnStretch(1, 1);
  permissions->setColumnStretch(3, 1);
  for (int i = 0; i < int(m_permissions.size()); ++i) {
    auto *owner = permissions->parentWidget();
    m_permissions[i] = {new QLabel(owner), text({}, owner, "description")};
    m_permissions[i].mark->setFixedSize(18, 18);
    permissions->addWidget(m_permissions[i].mark, i / 2, i % 2 * 2);
    permissions->addWidget(m_permissions[i].detail, i / 2, i % 2 * 2 + 1);
  }
  layout->addStretch();
}

// Controllers that are sharing on this network, shown until this computer is connected to one.
void ProductView::buildFoundControllers(QVBoxLayout *layout)
{
  m_foundPanel = new QFrame(m_clientPanel);
  m_foundPanel->setObjectName(QStringLiteral("plain"));
  auto *body = new QVBoxLayout(m_foundPanel);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(layout->spacing());
  layout->addWidget(m_foundPanel);
  auto *heading = new QHBoxLayout;
  heading->addWidget(text(tr("找到的主控"), m_foundPanel, "sectionTitle"), 1);
  m_searchAgain = button(heading, m_foundPanel, tr("再找一次"));
  m_searchAgain->setObjectName(QStringLiteral("link"));
  auto policy = QSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  policy.setRetainSizeWhenHidden(true);
  m_searchAgain->setSizePolicy(policy);
  connect(m_searchAgain, &QPushButton::clicked, this, [this] {
    startSearch();
    refresh();
  });
  body->addLayout(heading);
  m_foundCard = settingsCard(body);
  m_noneFound = settingsLine(m_foundCard);
  row(m_noneFound, QStringLiteral(" "), tr("请确认主控正在共享，并且两台电脑在同一个网络。"));
  m_noneTitle = m_noneFound->findChild<QLabel *>(QStringLiteral("itemTitle"));
}

void ProductView::startSearch()
{
  m_finder->start(deskskim::discovery::chosenController().host);
}

// While the user can see the list. macOS hides the whole app without hiding its windows, so visible is not enough.
bool ProductView::searchWanted() const
{
  const auto *handle = window()->windowHandle();
  return m_window.coreMode() == Mode::Client && m_pages->currentIndex() == Devices && isVisible() && handle &&
         handle->isExposed() &&
         m_window.m_coreProcess.connectionState() != deskflow::core::ConnectionState::Connected;
}

// Finding the paired controller again after its address changed is Recovery's work, which has a finder of its own.
void ProductView::updateSearch()
{
  const bool wanted = searchWanted();
  if (wanted == m_searchWanted)
    return;
  m_searchWanted = wanted;
  if (wanted) {
    keepFoundControllers({});
    startSearch();
  } else {
    m_finder->stop();
  }
}

void ProductView::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (auto *handle = window()->windowHandle())
    handle->installEventFilter(this);
  refresh();
}

void ProductView::hideEvent(QHideEvent *event)
{
  QWidget::hideEvent(event);
  updateSearch();
}

// The name and the system are what the network said, so they are only shown as plain text.
void ProductView::showFoundController(const deskskim::discovery::Controller &controller)
{
  auto shown = std::ranges::find(m_found, controller.identity, &FoundController::identity);
  if (shown == m_found.end()) {
    FoundController added;
    added.identity = controller.identity;
    added.line = settingsLine(m_foundCard);
    added.line->setProperty("divided", !m_found.isEmpty());
    auto *content = new QHBoxLayout;
    content->setSpacing(16);
    auto *labels = new QVBoxLayout;
    labels->setSpacing(1);
    added.name = new FileNameLabel({}, added.line, "itemTitle");
    labels->addWidget(added.name);
    added.details = text({}, added.line, "description");
    labels->addWidget(added.details);
    content->addLayout(labels, 1);
    added.connect = button(content, added.line, tr("连接"));
    added.connect->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    content->setAlignment(added.connect, Qt::AlignVCenter);
    static_cast<QVBoxLayout *>(added.line->layout())->addLayout(content);
    setTabOrder(m_found.isEmpty() ? m_searchAgain : m_found.last().connect, added.connect);
    connect(added.connect, &QPushButton::clicked, this, [this, identity = added.identity] {
      if (const auto found = std::ranges::find(m_found, identity, &FoundController::identity); found != m_found.end()) {
        m_address->setText(found->address);
        connectToAddress();
      }
    });
    m_found.append(added);
    shown = std::prev(m_found.end());
  }
  const auto &address = controller.addresses.first();
  shown->address = controller.port == Settings::value(Settings::Core::Port).toInt()
                       ? address : address + u':' + QString::number(controller.port);
  shown->name->setText(controller.name);
  shown->details->setText(controller.system.isEmpty() ? shown->address : tr("%1，%2").arg(controller.system, shown->address));
  shown->connect->setAccessibleName(tr("连接 %1").arg(controller.name));
  refresh();
}

void ProductView::keepFoundControllers(const QStringList &identities)
{
  m_found.removeIf([&](const FoundController &controller) {
    if (identities.contains(controller.identity))
      return false;
    m_foundCard->layout()->removeWidget(controller.line);
    controller.line->hide();
    controller.line->deleteLater();
    return true;
  });
  if (!m_found.isEmpty() && m_found.first().line->property("divided").toBool()) {
    m_found.first().line->setProperty("divided", false);
    repolish(m_found.first().line);
  }
}

void ProductView::refreshFoundControllers(bool started)
{
  const bool searching = m_finder->isSearching();
  m_noneFound->setVisible(m_found.isEmpty());
  m_noneTitle->setText(searching ? tr("正在找主控…") : tr("没有找到主控"));
  // With an empty list the card says it already.
  m_searchAgain->setVisible(!searching || !m_found.isEmpty());
  m_searchAgain->setEnabled(!searching);
  m_searchAgain->setText(searching ? tr("正在找…") : tr("再找一次"));
  const auto chosen = Settings::value(Settings::Client::RemoteHost).toString();
  for (const auto &controller : std::as_const(m_found)) {
    const bool trying = started && controller.address == chosen;
    controller.connect->setText(trying ? tr("正在连接") : tr("连接"));
    controller.connect->setEnabled(!trying);
    setPrimary(controller.connect, m_found.size() == 1 && !started);
  }
}

void ProductView::buildDeviceDetails(QVBoxLayout *layout)
{
  auto *frame = settingsCard(layout);
  auto *body = new QHBoxLayout;
  static_cast<QVBoxLayout *>(frame->layout())->addLayout(body);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  m_detailBody = body;

  auto *summary = new QWidget(frame);
  m_detailSummary = summary;
  summary->setFixedWidth(220);
  auto *labels = new QVBoxLayout(summary);
  labels->setContentsMargins(16, 16, 12, 16);
  labels->setSpacing(3);
  m_deviceName = text({}, summary, "sectionTitle");
  labels->addWidget(m_deviceName);
  m_deviceSystem = text({}, summary, "description");
  m_deviceState = text({}, summary, "deviceState");
  labels->addWidget(m_deviceSystem);
  labels->addWidget(m_deviceState);
  labels->addStretch();
  labels->addSpacing(12);
  auto *actions = new QHBoxLayout;
  actions->setSpacing(6);
  m_sendFiles = button(actions, summary, tr("发送文件"));
  connect(m_sendFiles, &QPushButton::clicked, this, &ProductView::showFiles);
  m_copyAddress = button(actions, summary, tr("复制主控地址"));
  connect(m_copyAddress, &QPushButton::clicked, this, [this] { copyAddress(m_copyAddress); });
  m_deviceMenu = button(actions, summary, tr("更多"));
  connect(m_deviceMenu, &QPushButton::clicked, this, &ProductView::showDeviceOptions);
  actions->addStretch();
  labels->addLayout(actions);
  body->addWidget(summary);
  auto *rule = new QFrame(frame);
  rule->setObjectName(QStringLiteral("separator"));
  rule->setFixedWidth(1);
  m_detailRule = rule;
  body->addWidget(rule);

  m_capabilityGrid = new QGridLayout;
  m_capabilityGrid->setContentsMargins(16, 15, 16, 15);
  m_capabilityGrid->setHorizontalSpacing(8);
  m_capabilityGrid->setVerticalSpacing(20);
  for (int half : {0, 1}) {
    m_capabilityGrid->setColumnMinimumWidth(half * 4 + 1, 76);
    m_capabilityGrid->setColumnStretch(half * 4 + 2, 1);
  }
  m_capabilityGrid->setColumnMinimumWidth(3, 12);
  const std::array names{tr("键鼠"), tr("剪贴板"), tr("截图"), tr("文件"), tr("麦克风"), tr("声音"), tr("锁屏")};
  for (int i = 0; i < int(m_capabilities.size()); ++i) {
    auto &capability = m_capabilities[i];
    capability = {new QLabel(frame), text({}, frame, "description"), shortText(frame, "itemTitle")};
    capability.mark->setFixedSize(18, 18);
    capability.name->setText(names[i]);
    capability.detail->setAccessibleName(names[i]);
  }
  body->addLayout(m_capabilityGrid, 1);
  arrangeCapabilities(false);

  m_soundStickLine = settingsLine(frame);
  m_soundStick = settingSwitch(m_soundStickLine, QStringLiteral("Sound Stick"), QStringLiteral(" "));
  m_soundStick->setObjectName(QStringLiteral("soundStick"));
  m_soundStickText = m_soundStickLine->findChild<QLabel *>(QStringLiteral("description"));
  m_soundStickMark = new QLabel(m_soundStickLine);
  m_soundStickMark->setFixedSize(20, 20);
  static_cast<QHBoxLayout *>(m_soundStickLine->layout()->itemAt(0)->layout())->insertWidget(0, m_soundStickMark, 0, Qt::AlignVCenter);
  connect(m_soundStick, &QCheckBox::clicked, this, [this](bool enabled) {
    // The device this line was showing when it was clicked.
    setSoundStick(enabled ? m_soundStick->property("device").toString() : QString{});
  });
}

// The controller itself has only two lines, which stay side by side.
void ProductView::arrangeCapabilities(bool self)
{
  const QList<int> shown = self ? QList<int>{Pointer, Microphone}
                                : QList<int>{Pointer, Clipboard, Screenshot, FileTransfer, Microphone, Sound, Lock};
  if (m_shownCapabilities == shown)
    return;
  m_shownCapabilities = shown;
  for (int id = 0; id < CapabilityCount; ++id) {
    auto &capability = m_capabilities[id];
    const auto place = shown.indexOf(id);
    capability.setVisible(place >= 0);
    int column = int(place % 2) * 4;
    for (auto *label : {capability.mark, capability.name, capability.detail}) {
      m_capabilityGrid->removeWidget(label);
      if (place >= 0)
        m_capabilityGrid->addWidget(label, int(place / 2), column++, Qt::AlignTop);
    }
  }
}

void ProductView::copyAddress(QPushButton *source)
{
  QApplication::clipboard()->setText(m_lanAddress);
  if (source->property("copied").toBool())
    return;
  const auto title = source->text();
  source->setMinimumWidth(source->width());
  source->setText(tr("已复制"));
  source->setProperty("copied", true);
  QTimer::singleShot(1200, source, [source, title] {
    source->setText(title);
    source->setProperty("copied", false);
  });
}

namespace {
enum ReceiveFiles { ReceiveNone, ReceiveAsk, ReceiveSave, ReceiveOpen };

QJsonObject sharingPolicy()
{
  return deskskim::peer::readObject(deskskim::peer::policyPath(pref::peerDataDirectory()));
}

bool saveSharingPolicy(QWidget *parent, const std::function<void(QJsonObject &)> &change)
{
  auto policy = sharingPolicy();
  change(policy);
  if (deskskim::peer::writeObject(deskskim::peer::policyPath(pref::peerDataDirectory()), policy))
    return true;
  QMessageBox::warning(parent, ProductView::tr("权限"), ProductView::tr("无法保存接收设置。"));
  return false;
}

ReceiveFiles receiveMode(const QJsonObject &policy)
{
  if (!policy["receiveFiles"].toBool(Settings::value(pref::kFiles).toBool()))
    return ReceiveNone;
  if (!policy["directReceive"].toBool())
    return ReceiveAsk;
  return policy["autoOpen"].toBool() ? ReceiveOpen : ReceiveSave;
}
} // namespace

void ProductView::addDevice()
{
  m_window.setPairingOpen(true);
  const auto closePairing = qScopeGuard([this] { m_window.setPairingOpen(false); refresh(); });
  Sheet dialog(this, tr("添加设备"));
  dialog.setObjectName(QStringLiteral("addDevice"));
  m_addDialog = &dialog;
  dialog.body->addWidget(text(tr("在另一台电脑上打开 DeskSkim，选「另一台电脑」，输入这个地址："), &dialog));
  auto *box = new QFrame(&dialog);
  box->setObjectName(QStringLiteral("addressBox"));
  auto *line = new QHBoxLayout(box);
  line->setContentsMargins(14, 12, 14, 12);
  line->setSpacing(10);
  auto *address = text(m_lanAddress.isEmpty() ? tr("没有连接到局域网") : m_lanAddress, box, "address");
  address->setTextInteractionFlags(Qt::TextSelectableByMouse);
  line->addWidget(address, 1);
  auto *copy = button(line, box, tr("复制"));
  copy->setAutoDefault(false);
  copy->setEnabled(!m_lanAddress.isEmpty());
  connect(copy, &QPushButton::clicked, &dialog, [this, copy] { copyAddress(copy); });
  dialog.body->addWidget(box);
  const auto port = Settings::value(Settings::Core::Port).toInt();
  if (port != Settings::defaultValue(Settings::Core::Port).toInt())
    dialog.body->addWidget(text(tr("这台主控用的端口是 %1。在那台电脑的「设置 → 高级」里改成一样的。").arg(port), &dialog));
  dialog.body->addWidget(text(m_window.m_coreProcess.isStarted()
                                  ? tr("正在等待设备连接。只有这个窗口打开时，新设备才能请求配对。")
                                  : tr("共享还没有开始。开始共享后，新设备才能连接。"), &dialog, "description"));
  connect(dialog.answer(tr("取消")), &QPushButton::clicked, &dialog, &QDialog::reject);
  if (!m_window.m_coreProcess.isStarted())
    connect(dialog.answer(tr("开始共享"), true), &QPushButton::clicked, &dialog, [this, &dialog] {
      m_window.startCore();
      refresh();
      dialog.done(StartedSharing);
    });
  if (dialog.exec() == StartedSharing)
    QTimer::singleShot(0, this, &ProductView::addDevice);
}

void ProductView::showDeviceOptions()
{
  const auto name = displayedLayoutDevice();
  if (name.isEmpty())
    return;
  Sheet dialog(this, name);
  dialog.setObjectName(QStringLiteral("deviceOptions"));
  auto *options = settingsCard(dialog.body);
  const auto option = [&](const QString &title, const QString &description, const QString &action) {
    auto *line = settingsLine(options);
    auto *content = row(line, title, description);
    auto *control = button(content, line, action);
    content->setAlignment(control, Qt::AlignVCenter);
    control->setAutoDefault(false);
    control->setAccessibleName(title);
    return control;
  };
  const bool service = Settings::value(Settings::Core::ProcessMode).value<Settings::ProcessMode>() ==
                       Settings::ProcessMode::Service;
  auto *speed = settingChoice(options, tr("指针速度"), service ? tr("只影响这台设备，重连后生效。")
                                                               : tr("只影响这台设备，选好后立即生效。"));
  speed->setObjectName(QStringLiteral("pointerSpeed"));
  speed->setEnabled(Settings::isWritable());
  const auto speedText = [](double value) {
    const auto number = QString::number(value, 'g', QLocale::FloatingPointShortest);
    return number.contains(u'.') ? number : number + QStringLiteral(".0");
  };
  for (const double value : kPointerSpeeds)
    speed->addItem(speedText(value), value);
  const auto stored = pref::pointerSpeed(name);
  if (speed->findData(stored) < 0)
    speed->addItem(speedText(stored), stored);
  speed->setCurrentIndex(speed->findData(stored));
  connect(speed, &QComboBox::activated, &dialog, [this, speed, name](int index) {
    setPointerSpeed(name, speed->itemData(index).toDouble());
  });
  auto *remove = option(tr("移出布局"), tr("保留配对，以后可以再摆回来。"), tr("移出"));
  remove->setEnabled(m_layoutGrid->isEnabled());
  connect(remove, &QPushButton::clicked, &dialog, [&] {
    dialog.accept();
    removeScreen(name);
  });
  auto *unpair = option(tr("取消配对"), tr("只断开这台设备，其他设备不受影响。"), tr("取消配对"));
  unpair->setObjectName(QStringLiteral("danger"));
  const auto paired = pairedDevices();
  unpair->setEnabled(std::ranges::any_of(paired, [&](const auto &device) { return device.second == name; }));
  connect(unpair, &QPushButton::clicked, &dialog, [&] {
    dialog.accept();
    for (const auto &[fingerprint, device] : paired)
      if (device == name && !m_window.removeTrust(fingerprint))
        break;
    refresh();
  });
  connect(dialog.answer(tr("查看记录")), &QPushButton::clicked, &dialog, [&] {
    dialog.accept();
    showDeviceEvents(name);
  });
  connect(dialog.answer(tr("完成"), true), &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.exec();
}

void ProductView::setPointerSpeed(const QString &device, double speed)
{
  if (speed == pref::pointerSpeed(device))
    return;
  auto speeds = Settings::value(pref::kPointerSpeeds).toMap();
  speeds.insert(device, speed);
  Settings::setValue(pref::kPointerSpeeds, speeds);
  Settings::save();
  refresh();
}

// Returns false while the running core still uses an older speed. A core that has just started takes it as soon as it
// listens. A core run by the service takes no live changes, so the user decides when to reconnect.
bool ProductView::applyPointerSpeeds()
{
  auto &core = m_window.m_coreProcess;
  if (m_window.coreMode() != Mode::Server || !core.isStarted())
    return true;
  const auto saved = Settings::value(pref::kPointerSpeeds).toMap();
  bool applied = true;
  for (auto entry = saved.cbegin(); entry != saved.cend(); ++entry) {
    const auto speed = pref::pointerSpeedValue(entry.value());
    if (speed == pref::pointerSpeedValue(m_corePointerSpeeds.value(entry.key())))
      continue;
    if (core.canControlWorkbench()) {
      core.sendWorkbenchAction(pref::pointerSpeedAction(entry.key(), speed));
      m_corePointerSpeeds.insert(entry.key(), speed);
    } else {
      applied = false;
    }
  }
  return applied;
}

void ProductView::setSoundStick(const QString &device)
{
  const auto before = soundStick();
  if (device == before)
    return;
  Settings::setValue(pref::kSoundStick, device);
  Settings::save();
  recordEvent(device.isEmpty() ? QStringLiteral("soundStick/off") : QStringLiteral("soundStick/on"),
              device.isEmpty() ? before : device);
  refresh();
}

// Like applyPointerSpeeds().
bool ProductView::applySoundStick()
{
  auto &core = m_window.m_coreProcess;
  const auto chosen = soundStick();
  if (m_window.coreMode() != Mode::Server || !core.isStarted() || chosen == m_coreSoundStick)
    return true;
  if (!core.canControlWorkbench())
    return false;
  core.sendWorkbenchAction(actionCommand(QStringLiteral("soundStick"), chosen));
  m_coreSoundStick = chosen;
  return true;
}

QList<std::pair<Fingerprint, QString>> ProductView::pairedDevices() const
{
  const bool host = m_window.coreMode() == Mode::Server;
  const auto names = Settings::value(host ? QStringLiteral("deskskimProduct/pairedClients") : kPairedHosts).toMap();
  QList<std::pair<Fingerprint, QString>> devices;
  FingerprintDatabase db;
  if (db.read(m_window.trustedFingerprintDatabase()))
    for (const auto &fingerprint : db.fingerprints())
      devices.append({fingerprint, names.value(QString::fromLatin1(fingerprint.data.toHex())).toString()});
  return devices;
}

// Reaches paired computers that are not on the desk, and the controller on a controlled computer.
void ProductView::managePairedDevices()
{
  Sheet dialog(this, tr("已配对的设备"));
  dialog.setObjectName(QStringLiteral("pairedDevices"));
  const bool host = m_window.coreMode() == Mode::Server;
  const auto paired = pairedDevices();
  if (paired.isEmpty())
    dialog.body->addWidget(text(tr("还没有配对过的设备。"), &dialog, "description"));
  auto *list = paired.isEmpty() ? nullptr : settingsCard(dialog.body);
  for (const auto &[fingerprint, name] : paired) {
    auto *line = settingsLine(list);
    const auto title = name.isEmpty() ? tr("尚未识别的设备") : name;
    auto *content = row(line, title, tr("配对码 %1").arg(host ? Fingerprint::pairingCode(m_window.m_fingerprint, fingerprint)
                                                            : Fingerprint::pairingCode(fingerprint, m_window.m_fingerprint)));
    auto *remove = button(content, line, tr("取消配对"));
    remove->setObjectName(QStringLiteral("danger"));
    remove->setAutoDefault(false);
    remove->setAccessibleName(tr("取消与 %1 的配对").arg(title));
    content->setAlignment(remove, Qt::AlignVCenter);
    connect(remove, &QPushButton::clicked, &dialog, [this, line, remove, fingerprint] {
      if (m_window.removeTrust(fingerprint)) {
        remove->setEnabled(false);
        line->setEnabled(false);
        remove->setText(tr("已取消"));
        refresh();
      }
    });
  }
  connect(dialog.answer(tr("完成"), true), &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.exec();
}

void ProductView::connectToAddress()
{
  const auto address = m_address->text().trimmed();
  if (address.isEmpty())
    return;
  const bool started = m_window.m_coreProcess.isStarted();
  if (started && address == Settings::value(Settings::Client::RemoteHost).toString()) {
    m_address->setFocus();
    m_address->selectAll();
    return;
  }
  m_address->setModified(false);
  m_window.setProductAddress(address);
  m_window.m_checkedServers.clear();
  m_clientState.clear();
  m_switchAddress();
  refresh();
}

bool ProductView::eventFilter(QObject *object, QEvent *event)
{
  if (event->type() == QEvent::Expose) {
    // It arrives while the window is being drawn.
    QMetaObject::invokeMethod(this, [this] {
      if (searchWanted() != m_searchWanted)
        refresh();
    }, Qt::QueuedConnection);
    return false;
  }
  const bool grid = object == m_layoutGrid;
  if (grid && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
    const auto reason = static_cast<QFocusEvent *>(event)->reason();
    const bool keyboard = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason;
    m_layoutGrid->setProperty("keyboard", event->type() == QEvent::FocusIn && keyboard);
    m_layoutGrid->viewport()->update();
  } else if (event->type() == QEvent::MouseButtonPress && object == m_layoutGrid->viewport()) {
    m_layoutGrid->setProperty("keyboard", false);
    // An empty place keeps the current device selected.
    if (m_layoutGrid->indexAt(static_cast<QMouseEvent *>(event)->position().toPoint()).data().toString().isEmpty())
      return true;
  } else if (event->type() == QEvent::MouseButtonDblClick && object == m_layoutGrid->viewport()) {
    return true;
  } else if (grid && event->type() == QEvent::KeyPress) {
    const auto *key = static_cast<QKeyEvent *>(event);
    const auto move = [&](int row, int column) {
      m_layoutGrid->setProperty("keyboard", true);
      moveScreen(row, column);
      m_layoutGrid->viewport()->update();
      return true;
    };
    if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab)
      return selectNextScreen(key->key() == Qt::Key_Tab ? 1 : -1);
    if (key->modifiers() & ~Qt::KeypadModifier)
      return false;
    switch (key->key()) {
    case Qt::Key_Left: return move(0, -1);
    case Qt::Key_Right: return move(0, 1);
    case Qt::Key_Up: return move(-1, 0);
    case Qt::Key_Down: return move(1, 0);
    default: break;
    }
  }
  return QWidget::eventFilter(object, event);
}

// Returns false after the last device, so that Tab leaves the desk.
bool ProductView::selectNextScreen(int step)
{
  const auto *model = m_layoutGrid->model();
  if (!model)
    return false;
  QList<QModelIndex> screens;
  for (int row = 0; row < model->rowCount(); ++row)
    for (int column = 0; column < model->columnCount(); ++column)
      if (const auto index = model->index(row, column); !index.data().toString().isEmpty())
        screens.append(index);
  const auto next = screens.indexOf(m_layoutGrid->currentIndex()) + step;
  if (next < 0 || next >= screens.size())
    return false;
  m_layoutGrid->setProperty("keyboard", true);
  m_layoutGrid->setCurrentIndex(screens.at(next));
  return true;
}

void ProductView::removeScreen(const QString &name)
{
  if (!m_layoutGrid->isEnabled())
    return;
  // First, because the new layout can restart the core.
  if (soundStick() == name)
    setSoundStick({});
  for (auto &screen : m_layoutComputers)
    if (!screen.isNull() && !screen.isServer() && screen.name() == name)
      screen = Computer();
  applyLayout();
  refresh();
}

void ProductView::showDeviceEvents(const QString &device)
{
  m_eventDevice = device;
  selectPage(Diagnostics);
}

void ProductView::buildController(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *shared = settingsCard(layout);
  buildShortcut(LockShortcut, shared, tr("锁定全部设备"), tr("本机和下面选中的设备一起锁屏。"));
  buildShortcut(LightShortcut, shared, tr("点亮全部屏幕"),
                tr("本机和连着的设备一起亮屏，锁着的不会解锁。设备要打开扩展功能才有效。"));
  buildShortcut(CaptureShortcut, shared, tr("区域截图"), tr("在键鼠所在的设备上圈选，图片进入那台的剪贴板。"));
  buildShortcut(FileShortcut, shared, tr("打开文件窗口"), tr("在任何应用里打开「文件」。"));
  buildShortcut(ImeShortcut, shared, tr("切换中英文"), tr("作用等同单按 Caps Lock，可以不设。"));
  layout->addWidget(text(tr("手势"), page, "sectionTitle"));
  auto *gestures = settingsCard(layout);
  m_capsLock = settingSwitch(
      settingsLine(gestures), tr("单按 Caps Lock 切换输入法"), tr("作用于键鼠所在的设备，需要那台电脑允许切换输入法。")
  );
  connect(m_capsLock, &QCheckBox::clicked, this, [this](bool enabled) {
    if (enabled && Settings::value(Settings::Security::TlsEnabled).toBool() &&
        Settings::value(Settings::Security::CheckPeers).toBool() &&
        !Settings::value(Settings::Security::ExtensionChannel).toBool()) {
      const auto answer = QMessageBox::question(
          this, tr("允许扩展功能"),
          tr("单按 Caps Lock 需要打开已配对设备之间的扩展功能。图片剪贴板、截图、文件等权限保持关闭，可以在「设置 → 权限」里单独打开。现在打开吗？"),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No
      );
      if (answer != QMessageBox::Yes) {
        const QSignalBlocker blocked(m_capsLock);
        m_capsLock->setChecked(false);
        return;
      }
      if (!openExtensions()) {
        refresh();
        return;
      }
    }
    Settings::setValue(pref::kHostGestures, enabled);
    restartCore();
    refresh();
  });
  m_mouseShake = settingSwitch(settingsLine(gestures), tr("晃动鼠标回到主控"), tr("快速左右晃几下，指针回到主控屏幕中央。"));
  connect(m_mouseShake, &QCheckBox::clicked, this, [this](bool enabled) {
    Settings::setValue(pref::kMouseShakeReturn, enabled);
    m_window.m_coreProcess.sendWorkbenchAction(enabled ? "mouseShakeOn" : "mouseShakeOff");
    refresh();
  });
  layout->addWidget(text(tr("锁定全部设备时包括"), page, "sectionTitle"));
  m_lockScope = settingsCard(layout);
  auto *rules = m_shortcutRules = button(layout, page, tr("更多按键规则"));
  rules->setObjectName(QStringLiteral("link"));
  layout->setAlignment(rules, Qt::AlignLeft);
  connect(rules, &QPushButton::clicked, this, &ProductView::editShortcutRules);
  layout->addStretch();
}

void ProductView::buildAudio(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  m_sender = settingsCard(layout);
#ifndef Q_OS_WIN
  row(settingsLine(m_sender), tr("这台电脑还不能发送麦克风"), tr("目前只有 Windows 主控支持。这台电脑作为被控时可以接收。"));
#endif
  m_audioSource = settingChoice(m_sender, tr("使用的麦克风"), tr("声音发送到键鼠所在的设备。"));
  m_audioSource->setMaximumWidth(260);
  m_audioSource->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_audioSource->setMinimumContentsLength(18);
  connect(m_audioSource, &QComboBox::activated, this, [this](int index) {
    const auto id = m_audioSource->itemData(index).toString();
    Settings::setValue(pref::kAudioInput, id);
    m_window.m_coreProcess.sendWorkbenchAction(actionCommand(QStringLiteral("source"), id));
  });
  m_shareMicrophone = settingSwitch(settingsLine(m_sender), tr("共享麦克风"), tr("也可以在窗口顶部随时开关。"));
  connect(m_shareMicrophone, &QCheckBox::clicked, this, [this] { m_toggleMic->click(); });
#ifndef Q_OS_WIN
  m_audioSource->parentWidget()->hide();
  m_shareMicrophone->parentWidget()->hide();
#endif

  m_receiver = settingsCard(layout);
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
  auto *outputLine = settingsLine(m_receiver);
  auto *output = row(outputLine, tr("1. 虚拟麦克风"), QStringLiteral(" "));
  m_audioOutputStatus = outputLine->findChild<QLabel *>(QStringLiteral("description"));
#ifdef Q_OS_LINUX
  m_installAudioOutput = button(output, outputLine, tr("创建虚拟麦克风"));
#else
  m_installAudioOutput = button(output, outputLine, tr("安装虚拟麦克风"));
#endif
  output->setAlignment(m_installAudioOutput, Qt::AlignVCenter);
  m_installAudioOutput->setObjectName(QStringLiteral("installVirtualMicrophone"));
  connect(m_installAudioOutput, &QPushButton::clicked, this, &ProductView::installVirtualMicrophone);
  m_audioOutput = new QComboBox(outputLine);
  m_audioOutput->setAccessibleName(tr("虚拟麦克风"));
  m_audioOutput->addItem(tr("不接收"), QStringLiteral(""));
  m_audioOutput->addItem(virtualMicrophoneLabel, virtualMicrophoneId);
  output->addWidget(m_audioOutput, 0, Qt::AlignVCenter);
  connect(m_audioOutput, &QComboBox::activated, this, [this](int index) {
    selectAudioOutput(m_audioOutput->itemData(index).toString());
  });
  m_receiverApp = settingsLine(m_receiver);
  row(m_receiverApp, tr("2. 在录音或听写软件里选它"), tr("把那个软件的输入设备设为 %1。").arg(
#ifdef Q_OS_WIN
      QStringLiteral("CABLE Output")
#else
      virtualMicrophoneLabel
#endif
      ));
  m_receiverCheck = settingsLine(m_receiver);
  auto *check = row(m_receiverCheck, tr("3. 检查声音"), tr("在主控那边说句话。"));
  auto *sound = new QHBoxLayout;
  sound->setSpacing(7);
  m_receiverMeter = new LevelMeter(m_receiverCheck, 28);
  sound->addWidget(m_receiverMeter, 0, Qt::AlignVCenter);
  m_receiverState = shortText(m_receiverCheck);
  sound->addWidget(m_receiverState, 0, Qt::AlignVCenter);
  check->addLayout(sound);
  m_receiverVolume = settingsLine(m_receiver);
  auto *volume = row(m_receiverVolume, tr("接收音量"), tr("超过 100% 会放大声音，过响的部分自动压低。"));
  auto *level = new QHBoxLayout;
  level->setSpacing(10);
  m_volume = new VolumeSlider(m_receiverVolume);
  m_volume->setAttribute(Qt::WA_Hover);
  m_volume->setObjectName(QStringLiteral("volume"));
  m_volume->setAccessibleName(tr("接收音量"));
  m_volume->setRange(0, pref::kMaxAudioVolume);
  m_volume->setSingleStep(5);
  m_volume->setPageStep(10);
  m_volume->setFixedWidth(180);
  m_volume->setValue(pref::audioVolume());
  level->addWidget(m_volume, 0, Qt::AlignVCenter);
  m_volumeValue = shortText(m_receiverVolume);
  m_volumeValue->setMinimumWidth(m_volumeValue->fontMetrics().horizontalAdvance(QStringLiteral("200%")));
  m_volumeValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_volumeValue->setText(QStringLiteral("%1%").arg(m_volume->value()));
  level->addWidget(m_volumeValue, 0, Qt::AlignVCenter);
  volume->addLayout(level);
  connect(m_volume, &QSlider::valueChanged, this, [this](int value) {
    m_volumeValue->setText(QStringLiteral("%1%").arg(value));
    Settings::setValue(pref::kAudioVolume, value);
    pref::publishAudioVolume();
    if (!m_volume->isSliderDown())
      Settings::save();
  });
  connect(m_volume, &QSlider::sliderReleased, this, [] { Settings::save(); });
#endif
  buildReturnAudio(layout);
  layout->addStretch();
  refreshInputSources();
}

// The other direction: the sound of a controlled computer, played on the controller.
void ProductView::buildReturnAudio(QVBoxLayout *layout)
{
  m_returned = settingsCard(layout);
  auto *playing = settingsLine(m_returned);
  auto *returned = row(playing, tr("被控电脑的声音"), QStringLiteral(" "));
  m_returnedText = playing->findChild<QLabel *>(QStringLiteral("description"));
  m_allowReturned = button(returned, playing, tr("允许播放"));
  returned->setAlignment(m_allowReturned, Qt::AlignVCenter);
  connect(m_allowReturned, &QPushButton::clicked, this, [this] {
    if (openExtensions()) {
      recordEvent("permissions");
      Settings::save();
    }
    refresh();
  });

  m_returning = settingsCard(layout);
#ifdef Q_OS_WIN
  row(settingsLine(m_returning), tr("这台电脑的声音还不能在主控播放"), tr("目前支持 macOS 14.2 以上和 Linux。"));
#else
  auto *line = settingsLine(m_returning);
  m_returnAudio = settingSwitch(line, tr("在主控播放这台电脑的声音"), QStringLiteral(" "));
  m_returnAudio->setObjectName(QStringLiteral("returnAudio"));
  m_returningText = line->findChild<QLabel *>(QStringLiteral("description"));
  connect(m_returnAudio, &QCheckBox::clicked, this, [this](bool enabled) {
    stopReturnCheck();
    m_returnProblem.clear();
    // It uses the extension channel. Everything else that depends on it stays off.
    if (!enabled || openExtensions()) {
      Settings::setValue(deskskim::kReturnAudio, enabled);
      recordEvent("permissions");
      Settings::save();
      if (enabled)
        checkReturnAudio();
    }
    refresh();
  });
#endif
}

bool ProductView::returnCaptureSupported()
{
#ifdef Q_OS_MACOS
  return returnSupported.value_or(QOperatingSystemVersion::current() >= QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 14, 2));
#else
  return returnSupported.value_or(true); // without PipeWire the core reports it
#endif
}

// macOS cannot be asked whether it allows this, only tried. That may show its question, so it happens when the user
// turns the switch on and never by itself.
void ProductView::checkReturnAudio()
{
#ifdef Q_OS_MACOS
  if (!returnCaptureSupported())
    return;
  // The check reports into the file of the connection. After one of these the core does not try again before it connects anew,
  // so being allowed to capture does not make the sound ready.
  using enum deskskim::ReturnState;
  const auto state = storedReturnState();
  const auto over = {ControllerTooOld, ControllerCannotPlay, Failed, Disconnected};
  m_returnOver = std::ranges::any_of(over, [&state](auto name) { return state == returnStateName(name); }) ? state : QString{};
  m_returnCheck = new QProcess(this);
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QLatin1String(deskskim::returnStateVariable), deskskim::returnStatePath(Settings::settingsFile()));
  m_returnCheck->setProcessEnvironment(environment);
  m_returnCheck->setStandardOutputFile(QProcess::nullDevice());
  m_returnCheck->setStandardErrorFile(QProcess::nullDevice());
  followReturnCheck();
  m_returnCheck->start(returnProgram.isEmpty() ?
                           QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-audio-sender") : returnProgram,
                       {QStringLiteral("--check")});
#endif
}

// Puts back what the check has replaced, unless the core has written something newer.
void ProductView::restoreReturnState()
{
  using enum deskskim::ReturnState;
  const auto state = storedReturnState();
  const auto checked = {Standby, NoPermission, Failed, Unsupported};
  if (!m_returnOver.isEmpty() &&
      std::ranges::any_of(checked, [&state](auto name) { return state == returnStateName(name); })) {
    QSaveFile file(deskskim::returnStatePath(Settings::settingsFile()));
    if (file.open(QIODevice::WriteOnly) && file.write(m_returnOver.toLatin1()) > 0)
      file.commit();
  }
  m_returnOver.clear();
}

void ProductView::followReturnCheck()
{
  auto *check = m_returnCheck.data();
  const auto finish = [this, check](const QString &problem) {
    if (m_returnCheck != check)
      return;
    m_returnCheck.clear();
    check->deleteLater();
    m_returnProblem = problem;
    restoreReturnState();
    refresh();
  };
  connect(check, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
    if (status == QProcess::NormalExit && code == deskskim::ReturnExitNormal) {
      finish({});
      return;
    }
    const auto state = status == QProcess::NormalExit ? storedReturnState() : QString{};
    finish(state == returnStateName(deskskim::ReturnState::NoPermission) ||
                   state == returnStateName(deskskim::ReturnState::Unsupported) ?
               state : returnStateName(deskskim::ReturnState::Failed));
  });
  connect(check, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart)
      finish(returnStateName(deskskim::ReturnState::Failed));
  });
}

void ProductView::stopReturnCheck()
{
  auto *check = m_returnCheck.data();
  if (!check || check->parent() != this) // a new view has taken it over
    return;
  m_returnCheck.clear();
  check->disconnect(this);
  connect(check, &QProcess::finished, check, &QObject::deleteLater);
  check->kill();
  restoreReturnState();
}

// Under the switch of a controlled computer, and whether the user has to do something about it.
std::pair<QString, bool> ProductView::returningText() const
{
  using enum deskskim::ReturnState;
  if (!pref::encrypted(Mode::Client))
    return {tr("需要先恢复加密。"), true};
#ifdef Q_OS_MACOS
  const auto unsupported = tr("需要 macOS 14.2 或更高版本。");
  const auto denied = tr("没有权限。先在「系统设置 → 隐私与安全性 → 录屏与系统录音」里允许 DeskSkim，再回来把这个开关关掉重新打开。");
  if (!returnCaptureSupported())
    return {unsupported, true};
#else
  const auto unsupported = tr("需要 PipeWire。安装并启动 PipeWire 后重新连接主控。");
  const auto denied = QString{};
#endif
  const auto usual = tr("鼠标移到这台电脑，或主控对它开启 Sound Stick 时，声音改从主控播放，这台电脑的扬声器不响。");
  if (!m_returnAudio->isChecked())
    return {usual, false};
  if (m_returnCheck)
    return {tr("正在检查。系统询问是否允许 DeskSkim 录制系统音频时，请点允许。"), false};

  const auto &core = m_window.m_coreProcess;
  const bool connected = core.isStarted() && core.connectionState() == deskflow::core::ConnectionState::Connected &&
                         m_coreSettings.value(deskskim::kReturnAudio) == QStringLiteral("true");
  // The check is newer than what the core has tried, unless the sound is playing.
  auto state = connected ? storedReturnState() : QString{};
  const bool checked = !m_returnProblem.isEmpty() && state != returnStateName(Playing);
  if (checked)
    state = m_returnProblem;
  const auto is = [&state](deskskim::ReturnState expected) { return state == returnStateName(expected); };
  if (is(Playing)) return {tr("正在把声音送到主控，这台电脑的扬声器不响。听不到时，看主控的「设置 → 声音」。"), false};
  if (is(ControllerTooOld)) return {tr("主控的 DeskSkim 版本太旧，不能播放。更新主控的 DeskSkim，再重新连接。"), true};
  if (is(ControllerCannotPlay)) return {tr("主控的系统还不能播放。目前只有 Windows 主控支持。"), true};
  if (is(Unsupported)) return {unsupported, true};
  if (is(NoPermission)) return {denied, true};
  if (is(Disconnected)) return {tr("声音的连接断开了。断开主控再重新连接就能恢复。"), true};
#ifdef Q_OS_MACOS
  if (is(Failed) && checked)
    return {tr("没能完成检查。确认这台电脑有可用的输出设备，再把这个开关关掉重新打开。"), true};
  // Known before the pointer comes here: nothing is captured until the check has succeeded.
  if (!QFile::exists(deskskim::returnAllowedPath(deskskim::returnStatePath(Settings::settingsFile()))))
    return {denied, true};
  if (is(Failed))
    return {tr("没能播放。主控要用 Windows，DeskSkim 要更新到最新版，并在「设置 → 声音」里允许播放。也确认这台电脑有可用的输出设备，再重新连接。"), true};
#else
  if (is(Failed))
    return {tr("没能播放。主控要用 Windows，DeskSkim 要更新到最新版，并在「设置 → 声音」里允许播放。也确认这台电脑的 WirePlumber 在运行，再重新连接。"), true};
#endif
  if (is(Standby)) return {tr("已就绪。鼠标移到这台电脑，或主控对它开启 Sound Stick 时，声音改从主控播放。"), false};
  return {usual, false};
}

// The core of a controller reports it. Without a core only Windows is known to.
bool ProductView::returnedCanPlay() const
{
#ifdef Q_OS_WIN
  return true;
#else
  const auto output = m_state.devices().isEmpty() ? QString{} : m_window.m_workbenchSnapshot.value("returnOutput").toString();
  return !output.isEmpty() && output != "unavailable";
#endif
}

// On the controller.
std::pair<QString, bool> ProductView::returnedText() const
{
  const auto &snapshot = m_window.m_workbenchSnapshot;
  const auto output = m_state.devices().isEmpty() ? QString{} : snapshot.value("returnOutput").toString();
  if (!returnedCanPlay())
    return {tr("这台主控还不能播放。目前只有 Windows 主控支持。"), false};
  if (!pref::encrypted(Mode::Server))
    return {tr("需要先恢复加密。"), true};
  if (!pref::extensionPermission(Mode::Server))
    return {tr("允许后，打开了这项功能的被控电脑可以在这里播放声音。"), false};
  if (output == "no-device")
    return {tr("没有可用的输出设备。接上扬声器或耳机后会自动播放。"), true};
  if (output == "no-session")
    return {tr("Windows 现在不让播放声音。登录并解锁后会自动重试。"), true};
  if (output == "failed")
    return {tr("没能打开输出设备，正在重试。一直没有声音时，在 Windows 的声音设置里换一个输出设备。"), true};
  if (const auto device = snapshot.value("returnDevice").toString(); output == "playing" && !device.isEmpty())
    return {tr("正在播放 %1 的声音。").arg(device), false};
  return {tr("在被控电脑的「设置 → 声音」里打开后，鼠标移过去就能在这里听到它的声音。"), false};
}

void ProductView::refreshReturnAudio()
{
  const bool client = m_window.coreMode() == Mode::Client;
  if (m_returnCheck && (!client || !pref::returnAudio()))
    stopReturnCheck();
  if (m_pages->currentIndex() != Audio)
    return;
  if (!client) {
    showState(m_returnedText, returnedText());
    m_allowReturned->setVisible(returnedCanPlay() && pref::encrypted(Mode::Server) &&
                                !pref::extensionPermission(Mode::Server));
    m_allowReturned->setEnabled(Settings::isWritable());
  } else if (m_returnAudio) {
    // Nothing is sent while the extension channel is off, whatever was chosen before.
    const bool on = pref::returnAudio() && pref::encrypted(Mode::Client) && pref::extensionPermission(Mode::Client);
    m_returnAudio->setChecked(on);
    m_returnAudio->setEnabled(Settings::isWritable() && pref::encrypted(Mode::Client) && (on || returnCaptureSupported()));
    showState(m_returningText, returningText());
  }
}

#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
void ProductView::selectAudioOutput(const QString &id)
{
  if (id == Settings::value(pref::kAudioOutput) && pref::extensionPermission(Mode::Client))
    return;
  // Receiving needs the extension channel. Everything else that depends on it stays off.
  if (!id.isEmpty() && !openExtensions()) {
    refresh();
    return;
  }
  Settings::setValue(pref::kAudioOutput, id);
  recordEvent("permissions");
  saveSettings();
}
#endif

#ifdef Q_OS_MAC
void ProductView::installVirtualMicrophone()
{
  if (deskskim::blackHoleOutputAvailable()) {
    refreshAudio(false);
    return;
  }
  // Keep the vendor installer separate from DeskSkim and pin the exact package we open.
  static constexpr auto url = "https://existential.audio/downloads/BlackHole2ch-0.7.1.pkg";
  static constexpr auto sha256 = "57b540f27a3e29c37e310e01bee0fdfab76733087e47f997ef9dccf851400dcf";
  constexpr auto maxPackageBytes = 4 * 1024 * 1024;
  auto directory = std::make_shared<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("deskskim-microphone.XXXXXX")));
  if (!directory->isValid()) {
    m_audioInstallStatus = tr("无法准备安装目录，请重试。");
    refreshAudio(false);
    return;
  }
  const auto packagePath = directory->filePath(QStringLiteral("BlackHole 2ch.pkg"));
  auto *download = new QProcess(this);
  m_installAudioOutput->setEnabled(false);
  m_audioInstallStatus = tr("正在下载 BlackHole 2ch 安装包…");
  refreshAudio(false);
  const auto done = [this, download](const QString &status) {
    m_audioInstallStatus = status;
    m_installAudioOutput->setEnabled(true);
    download->deleteLater();
    refreshAudio(false);
  };
  connect(download, &QProcess::errorOccurred, this, [this, done](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart)
      done(tr("无法下载虚拟麦克风安装包，请重试。"));
  });
  connect(download, &QProcess::finished, this,
          [this, directory, packagePath, done](int code, QProcess::ExitStatus status) {
    if (status != QProcess::NormalExit || code != 0) {
      done(tr("无法下载虚拟麦克风安装包，请重试。"));
      return;
    }
    {
      QFile package(packagePath);
      QCryptographicHash hash(QCryptographicHash::Sha256);
      if (!package.open(QIODevice::ReadOnly) || package.size() > maxPackageBytes || !hash.addData(&package) ||
          hash.result().toHex() != sha256) {
        done(tr("安装包校验失败，请重试。"));
        return;
      }
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(packagePath))) {
      done(tr("无法打开 macOS 安装器，请重试。"));
      return;
    }
    // Installer reads the package asynchronously; macOS can clean up the temporary directory later.
    directory->setAutoRemove(false);
    done(tr("请在 macOS 安装器中完成安装，按提示重启后选择 BlackHole 2ch。"));
  });
  download->setStandardErrorFile(QProcess::nullDevice());
  download->start(QStringLiteral("/usr/bin/curl"),
                  {"--disable", "--proto", "=https", "--fail", "--silent", "--max-time", "45", "--max-filesize",
                   QString::number(maxPackageBytes), "--output", packagePath, QString::fromLatin1(url)});
}
#elif defined(Q_OS_WIN)
void ProductView::installVirtualMicrophone()
{
  if (deskskim::virtualCableAvailable()) {
    refreshAudio(false);
    return;
  }
  const auto system = QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/");
  const auto directory = std::make_shared<QTemporaryDir>(QDir::temp().filePath("deskskim-vb-cable.XXXXXX"));
  if (!directory->isValid() || !QDir::isAbsolutePath(system)) {
    m_audioInstallStatus = tr("无法准备安装目录，请重试。");
    refreshAudio(false);
    return;
  }
  constexpr auto maxPackageBytes = 4 * 1024 * 1024;
  static constexpr auto url = "https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack46.zip";
  static constexpr auto sha256 = "bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90";
  const auto archive = directory->filePath("VBCABLE_Driver_Pack46.zip");
  m_installAudioOutput->setEnabled(false);
  m_audioInstallStatus = tr("正在下载 VB-CABLE 安装包…");
  refreshAudio(false);
  const auto done = [this](const QString &status) {
    m_audioInstallStatus = status;
    m_installAudioOutput->setEnabled(true);
    refreshAudio(false);
  };
  const auto hiddenProcess = [this] {
    auto *process = new QProcess(this);
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *options) {
      options->flags |= CREATE_NO_WINDOW;
    });
    return process;
  };
  auto *download = hiddenProcess();
  connect(download, &QProcess::errorOccurred, this, [this, download, done](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      download->deleteLater();
      done(tr("无法下载虚拟麦克风安装包，请重试。"));
    }
  });
  connect(download, &QProcess::finished, this,
          [this, download, directory, system, archive, hiddenProcess, done](int code, QProcess::ExitStatus status) {
    download->deleteLater();
    if (status != QProcess::NormalExit || code != 0) {
      done(tr("无法下载虚拟麦克风安装包，请重试。"));
      return;
    }
    {
      QFile package(archive);
      QCryptographicHash hash(QCryptographicHash::Sha256);
      if (!package.open(QIODevice::ReadOnly) || package.size() > maxPackageBytes || !hash.addData(&package) ||
          hash.result().toHex() != sha256) {
        done(tr("安装包校验失败，请重试。"));
        return;
      }
    }
    auto *extract = hiddenProcess();
    connect(extract, &QProcess::errorOccurred, this, [this, extract, done](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart) {
        extract->deleteLater();
        done(tr("无法解压虚拟麦克风安装包。"));
      }
    });
    connect(extract, &QProcess::finished, this, [this, extract, directory, done](int code, QProcess::ExitStatus status) {
      extract->deleteLater();
      const auto file = QDir::toNativeSeparators(directory->filePath("VBCABLE_Setup_x64.exe"));
      if (status != QProcess::NormalExit || code != 0 || !QFileInfo(file).isFile()) {
        done(tr("无法解压虚拟麦克风安装包。"));
        return;
      }
      const auto location = QDir::toNativeSeparators(directory->path());
      SHELLEXECUTEINFOW launch{};
      launch.cbSize = sizeof(launch);
      launch.fMask = SEE_MASK_NOCLOSEPROCESS;
      launch.lpVerb = L"runas";
      launch.lpFile = reinterpret_cast<LPCWSTR>(file.utf16());
      launch.lpDirectory = reinterpret_cast<LPCWSTR>(location.utf16());
      launch.nShow = SW_SHOWNORMAL;
      if (!ShellExecuteExW(&launch) || !launch.hProcess) {
        done(tr("未打开 VB-CABLE 安装器，请重试。"));
        return;
      }
      directory->setAutoRemove(false);
      m_audioInstallStatus = tr("请在 VB-CABLE 安装器中完成安装，按提示重启。");
      refreshAudio(false);
      auto *watcher = new QWinEventNotifier(launch.hProcess, this);
      const auto handle = std::shared_ptr<void>(launch.hProcess, [](HANDLE process) { CloseHandle(process); });
      connect(watcher, &QWinEventNotifier::activated, this, [this, watcher, directory, handle, done] {
        watcher->setEnabled(false);
        directory->setAutoRemove(true);
        watcher->deleteLater();
        done(tr("安装器已关闭。完成安装后请按提示重启，再选择 VB-CABLE。"));
      });
    });
    extract->start(system + "tar.exe", {"-xf", archive, "-C", directory->path()});
  });
  download->start(system + "curl.exe",
                  {"--disable", "--proto", "=https", "--fail", "--silent", "--max-time", "120", "--max-filesize",
                   QString::number(maxPackageBytes), "--output", archive, QString::fromLatin1(url)});
}
#elif defined(Q_OS_LINUX)
void ProductView::installVirtualMicrophone()
{
  if (!deskskim::pipeWireToolsAvailable())
    return;
  m_audioOutput->setCurrentIndex(m_audioOutput->findData(virtualMicrophoneId));
  selectAudioOutput(virtualMicrophoneId);
}
#endif

void ProductView::buildShortcut(ShortcutId id, QFrame *card, const QString &title, const QString &description)
{
  auto *line = settingsLine(card);
  auto &display = m_shortcuts[id];
  display.description = description;
  auto *content = row(line, title, description);
  display.note = line->findChild<QLabel *>(QStringLiteral("description"));
  display.status = shortText(line, "description");
  content->addWidget(display.status, 0, Qt::AlignVCenter);
  display.keys = new QVBoxLayout;
  display.keys->setSpacing(4);
  content->addLayout(display.keys);
  display.recorder = new ShortcutRecorder(
      line, [this, id](const QKeyEvent &event, QLineEdit &) { recordShortcut(id, event); },
      [this, id] { setRecording(id, false); }
  );
  display.recorder->setObjectName(QStringLiteral("shortcutRecorder"));
  display.recorder->setAccessibleName(tr("按下新的组合键"));
  display.recorder->setAlignment(Qt::AlignRight);
  display.recorder->hide();
  content->addWidget(display.recorder, 0, Qt::AlignVCenter);
  display.edit = button(content, line, tr("设置"));
  // Taking the focus would end the recording before the click on Cancel arrives.
  display.edit->setFocusPolicy(Qt::TabFocus);
  display.edit->setAccessibleName(tr("更改%1快捷键").arg(title));
  content->setAlignment(display.edit, Qt::AlignVCenter);
  connect(display.edit, &QPushButton::clicked, this, [this, id] { setRecording(id, !m_shortcuts[id].recording); });
}

// Keys are recorded in the line itself. Another line, another window or Esc ends it.
void ProductView::setRecording(ShortcutId id, bool recording)
{
  auto &display = m_shortcuts[id];
  if (display.recording == recording)
    return;
  display.recording = recording;
  display.note->setText(display.description);
  display.note->setProperty("tone", {});
  display.note->style()->polish(display.note);
  const auto prompt = display.bindings.isEmpty() ? tr("按下新的组合键，Esc 取消")
                                                 : tr("按下新的组合键，退格清除，Esc 取消");
  display.recorder->setText(prompt);
  display.recorder->setFixedWidth(display.recorder->fontMetrics().horizontalAdvance(prompt) + 14);
  display.recorder->setVisible(recording);
  if (recording)
    display.recorder->setFocus();
  refreshShortcuts(m_window.coreMode() == Mode::Server);
}

void ProductView::recordShortcut(ShortcutId id, const QKeyEvent &event)
{
  const bool clear = event.modifiers() == Qt::NoModifier && (event.key() == Qt::Key_Backspace || event.key() == Qt::Key_Delete);
  const bool files = id == FileShortcut || id == ClientFileShortcut;
  // The file window has its shortcut in a setting of its own, so each side looks at the other one.
  const auto &hotkeys = std::as_const(m_window.m_serverConfig).hotkeys();
  const auto keys = recordedSequence(event.keyCombination());
  const bool taken = !clear && (files ? std::ranges::any_of(hotkeys, [&](const Hotkey &entry) {
                                  return sameKeys(entry.keySequence(), keys);
                                }) : opensFiles(keys));
  const auto problem = !clear && !ordinaryKey(event.keyCombination()) ? symbolKeys()
                       : taken ? tr("这个组合键已用于其他操作。")
                       : files ? saveFileShortcut(clear ? QKeySequence{} : QKeySequence(event.keyCombination()))
                               : saveShortcut(kBindingTypes[id], clear ? nullptr : &event);
  if (problem.isEmpty()) {
    setRecording(id, false);
    refresh();
    return;
  }
  auto &display = m_shortcuts[id];
  display.note->setText(problem);
  display.note->setProperty("tone", QStringLiteral("warn"));
  display.note->style()->polish(display.note);
}

// The shortcut works in both roles, but only the controller has a shortcuts page.
QString ProductView::saveFileShortcut(const QKeySequence &shortcut)
{
  if (shortcut == pref::fileSharingShortcut())
    return {};
  const auto result = m_window.m_fileSharingShortcut.setSequence(shortcut);
  if (result == FileSharingShortcut::Result::Unavailable)
    return tr("这个组合键已被系统或其他应用占用，请换一个。");
  if (result != FileSharingShortcut::Result::Applied)
    return tr("请使用 Ctrl、Alt 或系统修饰键加一个支持的按键。");
  Settings::setValue(pref::kFileSharingShortcut, shortcut.toString(QKeySequence::PortableText));
  Settings::save();
  return {};
}

// Without an event the binding is removed.
QString ProductView::saveShortcut(Action::Type type, const QKeyEvent *event)
{
  const auto isTarget = [type](const Action &action) { return action.type() == static_cast<int>(type); };
  const auto candidate = event ? recordedSequence(event->keyCombination()) : KeySequence{};
  if (event && !candidate.valid())
    return unusableKeys();
  HotkeyList updated;
  bool current = false;
  for (auto entry : std::as_const(m_window.m_serverConfig).hotkeys()) {
    const bool same = event && sameKeys(candidate, entry.keySequence());
    if (same && !std::ranges::all_of(entry.actions(), isTarget))
      return tr("这个组合键已用于其他操作。");
    current |= same;
    for (qsizetype i = entry.actions().size(); i-- > 0;)
      if (isTarget(entry.actions().at(i)))
        entry.removeActionAt(i);
    if (!entry.actions().isEmpty())
      updated.append(entry);
  }
  if (event) {
    if (!current && !systemShortcutAvailable(event->nativeVirtualKey(), event->modifiers()))
      return tr("这个组合键已被系统或其他应用占用，请换一个。");
    Hotkey hotkey;
    hotkey.setKeySequence(candidate);
    Action action;
    action.setType(static_cast<int>(type));
    hotkey.addAction(action);
    updated.append(hotkey);
  }
  saveHotkeys(updated);
  return {};
}

void ProductView::saveSettings()
{
  Settings::save();
  refresh();
}

void ProductView::connectSettingSwitch(QCheckBox *control, const QString &key)
{
  connect(control, &QCheckBox::clicked, this, [this, key](bool checked) {
    Settings::setValue(key, checked);
    saveSettings();
  });
}

void ProductView::buildAutomation(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *section = settingsCard(layout);
  m_autoStart = settingSwitch(settingsLine(section), tr("在本机解锁后开始共享"), tr("远程解锁不会触发。"));
  m_uuYield = settingSwitch(settingsLine(section), tr("远程控制软件接入时停止共享"),
                            tr("避免两边抢键鼠。目前能识别 UU 远程。"));
  connectSettingSwitch(m_autoStart, pref::kStartOnUnlock);
  connectSettingSwitch(m_uuYield, pref::kYieldToUu);
  m_sessionStatus = text({}, page, "description");
  layout->addWidget(m_sessionStatus);
  layout->addStretch();
}

void ProductView::buildPreferences(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *startup = settingsCard(layout);
  m_launchAtLogin = settingSwitch(settingsLine(startup), tr("登录后自动打开"), {});
  connect(m_launchAtLogin, &QCheckBox::clicked, this, [this](bool enabled) {
    if (enabled != pref::launchesAtLogin() && !pref::setLaunchAtLogin(enabled)) {
      refresh();
      QMessageBox::warning(this, tr("无法保存设置"), tr("无法更新 DeskSkim 的开机自启动项。"));
      return;
    }
    saveSettings();
  });
  m_startInTray = settingSwitch(settingsLine(startup), tr("自动打开时只留在托盘"), tr("不弹出主窗口。"));
  connect(m_startInTray, &QCheckBox::clicked, this, [this](bool enabled) {
    // Entries written by older versions do not say that the app was opened at login.
    if (enabled && !pref::setLaunchAtLogin(true)) {
      refresh();
      QMessageBox::warning(this, tr("无法保存设置"), tr("无法更新 DeskSkim 的开机自启动项。"));
      return;
    }
    Settings::setValue(Settings::Gui::Autohide, enabled);
    saveSettings();
  });
  m_startWithApp = settingSwitch(settingsLine(startup), tr("打开后自动开始共享"), {});
  connectSettingSwitch(m_startWithApp, pref::kStartSharingWithApp);
  m_closeBehavior = settingButtons(startup, tr("关闭窗口时"));
  m_closeBehavior->addItem(tr("留在托盘"), true);
  m_closeBehavior->addItem(tr("退出"), false);
  connect(m_closeBehavior, &ChoiceButtons::activated, this, [this](int index) {
    Settings::setValue(Settings::Gui::CloseToTray, m_closeBehavior->itemData(index));
    saveSettings();
  });
  m_preventSleep = settingSwitch(settingsLine(startup), tr("共享时阻止电脑睡眠"), {});
  connectSettingSwitch(m_preventSleep, Settings::Core::PreventSleep);

  auto *interfaceCard = settingsCard(layout);
  m_language = settingChoice(interfaceCard, tr("界面语言"));
  m_language->setObjectName(QStringLiteral("interfaceLanguage"));
  m_language->addItem(tr("跟随系统"), "");
  m_language->addItem(QStringLiteral("简体中文"), "zh_CN");
  m_language->addItem(QStringLiteral("English"), "en");
  for (const auto &name : I18N::detectedLanguages()) {
    const auto id = I18N::nativeTo639Name(name);
    if (!id.isEmpty() && m_language->findData(id) < 0)
      m_language->addItem(name, id);
  }
  connect(m_language, &QComboBox::activated, this, [this](int index) {
    const auto choice = m_language->itemData(index).toString();
    I18N::setLanguage(choice.isEmpty() ? (QLocale::system().language() == QLocale::Chinese ? "zh_CN" : "en") : choice);
    Settings::setValue(Settings::Core::Language, choice);
    saveSettings();
  });
  m_appearance = settingButtons(interfaceCard, tr("外观"));
  m_appearance->addItem(tr("跟随系统"), QString{});
  m_appearance->addItem(tr("浅色"), QStringLiteral("light"));
  m_appearance->addItem(tr("深色"), QStringLiteral("dark"));
  connect(m_appearance, &ChoiceButtons::activated, this, [this](int index) {
    Settings::setValue(pref::kAppearance, m_appearance->itemData(index));
    saveSettings();
    pref::applyAppearance();
    applyTheme();
  });
  buildShortcut(ClientFileShortcut, interfaceCard, tr("打开文件窗口"), tr("在任何应用里打开「文件」。"));
  auto *version = text(QStringLiteral("DeskSkim %1").arg(QString::fromLatin1(kDisplayVersion)), page, "description");
  version->setObjectName(QStringLiteral("productVersion"));
  version->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
  auto *about = new QHBoxLayout;
  about->setSpacing(2);
  about->addWidget(version, 1);
  // Windows and Linux have no menu bar, so these need a place in the window.
  for (const auto &[title, open] : {std::pair{tr("使用帮助"), m_window.m_actionShowHelp},
                                    std::pair{tr("关于 DeskSkim"), m_window.m_actionAbout}}) {
    auto *link = button(about, page, title);
    link->setObjectName(QStringLiteral("link"));
    connect(link, &QPushButton::clicked, open, &QAction::trigger);
  }
  layout->addLayout(about);
  layout->addStretch();
}

void ProductView::buildAdvanced(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *network = settingsCard(layout);
  m_network = settingChoice(network, tr("使用的网络"), tr("有多块网卡时指定一个。"));
  connect(m_network, &QComboBox::activated, this, [this](int index) {
    Settings::setValue(Settings::Core::Interface, m_network->itemData(index));
    Settings::setValue("deskskimProduct/preferredAddress", m_network->itemData(index));
    saveSettings();
    updateAddress();
  });
  const auto number = [this, network](const QString &title, const QString &description, int maximum, const QString &key,
                                      const QString &unit = {}) {
    auto *field = settingNumber(settingsLine(network), title, description, unit);
    field->setRange(1, maximum);
    connect(field, &QSpinBox::editingFinished, this, [this, field, key] {
      if (!field->isEnabled() || field->value() == Settings::value(key).toInt())
        return;
      Settings::setValue(key, field->value());
      saveSettings();
    });
    return field;
  };
  m_port = number(tr("端口"), tr("两端要一致。"), 65535, Settings::Core::Port);
  m_clipboardLimit = number(tr("单次剪贴板上限"), {}, kMaxClipboardMegabytes, Settings::Server::ClipboardSize,
                            QStringLiteral("MB"));

  auto *behavior = settingsCard(layout);
  m_useService = settingSwitch(settingsLine(behavior), tr("在登录界面和管理员窗口中也能控制"),
                               tr("改由后台服务运行，正在共享时会立即重连。打开后「自动启停」不可用。"));
  connect(m_useService, &QCheckBox::clicked, this, [this](bool enabled) {
    if (enabled)
      Settings::setValue(Settings::Daemon::Elevate, true);
    Settings::setValue(Settings::Core::ProcessMode, enabled ? Settings::ProcessMode::Service : Settings::ProcessMode::Desktop);
    Settings::save();
    m_window.configureProductSession();
    // Stopping looks up the mode in the settings, so a running core cannot wait for a later reconnect.
    restartCore();
    refresh();
  });
  m_runCommands = settingSwitch(settingsLine(behavior), tr("切屏时运行命令"), tr("鼠标进入或离开这台电脑时运行。"));
  connect(m_runCommands, &QCheckBox::clicked, this, [this](bool enabled) {
    m_commandsOpen = enabled;
    for (const auto &[flag, command] :
         {std::pair{Settings::Core::EnableEnterCommand, Settings::Core::ComputerEnterCommand},
          std::pair{Settings::Core::EnableExitCommand, Settings::Core::ComputerExitCommand}})
      Settings::setValue(flag, enabled && !Settings::value(command).toString().isEmpty());
    saveSettings();
  });
  const auto command = [this, behavior](const QString &title, const QString &flag, const QString &key) {
    auto *line = settingsLine(behavior);
    auto *field = new QLineEdit(line);
    field->setAccessibleName(title);
    row(line, title, {})->addWidget(field, 2);
    connect(field, &QLineEdit::editingFinished, this, [this, field, flag, key] {
      if (!field->isModified())
        return;
      field->setModified(false);
      const auto value = field->text().trimmed();
      m_commandsOpen = true;
      Settings::setValue(key, value);
      Settings::setValue(flag, !value.isEmpty());
      saveSettings();
    });
    return field;
  };
  m_enterCommand = command(tr("进入时"), Settings::Core::EnableEnterCommand, Settings::Core::ComputerEnterCommand);
  m_exitCommand = command(tr("离开时"), Settings::Core::EnableExitCommand, Settings::Core::ComputerExitCommand);
  m_protocol = settingChoice(behavior, tr("兼容旧客户端"), tr("还有电脑在用旧软件时，选它用的那一种。"));
  for (const auto protocol : {NetworkProtocol::Barrier, NetworkProtocol::Synergy})
    m_protocol->addItem(networkProtocolToName(protocol), networkProtocolToOption(protocol));
  connect(m_protocol, &QComboBox::activated, this, [this](int index) {
    Settings::setValue(Settings::Server::Protocol, m_protocol->itemData(index));
    saveSettings();
  });
  auto *layoutLine = settingsLine(behavior);
  m_externalLayout = settingSwitch(layoutLine, tr("使用外部布局文件"), tr("打开后，屏幕位置和快捷键改为只读。"));
  connect(m_externalLayout, &QCheckBox::clicked, this, &ProductView::useExternalLayout);
  m_changeLayoutFile = button(static_cast<QVBoxLayout *>(layoutLine->layout()), layoutLine, tr("更换文件…"));
  m_changeLayoutFile->setObjectName(QStringLiteral("link"));
  m_changeLayoutFile->setFlat(true);
  m_changeLayoutFile->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(m_changeLayoutFile, &QPushButton::clicked, this, [this] { useExternalLayout(true); });

  auto *reset = settingsCard(layout);
  auto *pairedLine = settingsLine(reset);
  auto *paired = row(pairedLine, tr("已配对的设备"), tr("查看配对码，或取消不再使用的配对。"));
  auto *manage = button(paired, pairedLine, tr("管理"));
  manage->setAccessibleName(tr("已配对的设备"));
  paired->setAlignment(manage, Qt::AlignVCenter);
  connect(manage, &QPushButton::clicked, this, &ProductView::managePairedDevices);
  const auto danger = [reset](const QString &title, const QString &description, const QString &action) {
    auto *line = settingsLine(reset);
    auto *content = row(line, title, description);
    auto *control = button(content, line, action);
    content->setAlignment(control, Qt::AlignVCenter);
    control->setObjectName(QStringLiteral("danger"));
    control->setAccessibleName(title);
    return control;
  };
  m_resetIdentity = danger(tr("重置本机身份"), tr("重新生成证书。所有设备都要重新配对。"), tr("重置"));
  connect(m_resetIdentity, &QPushButton::clicked, this, &ProductView::resetIdentity);
  m_clearSettings = danger(tr("清除全部设置"), tr("恢复到刚安装的状态，配对也会清除。"), tr("清除"));
  connect(m_clearSettings, &QPushButton::clicked, this, &ProductView::clearAllSettings);
  layout->addStretch();
}

void ProductView::useExternalLayout(bool enabled)
{
  if (enabled) {
    // The default path is the file DeskSkim generates itself, so a layout file always has to be chosen.
    const auto file = QFileDialog::getOpenFileName(this, tr("选择布局文件"), {}, tr("布局文件 (*.conf);;所有文件 (*)"));
    if (file.isEmpty()) {
      refresh();
      return;
    }
    Settings::setValue(Settings::Server::ExternalConfigFile, file);
  }
  Settings::setValue(Settings::Server::ExternalConfig, enabled);
  saveSettings();
}

void ProductView::resetIdentity()
{
  const auto certificate = Settings::value(Settings::Security::Certificate).toString();
  auto question = tr("所有已配对的设备都要重新配对，正在进行的共享会断开。此操作无法撤销。");
  if (certificate != Settings::defaultValue(Settings::Security::Certificate).toString())
    question += u'\n' + tr("会覆盖证书文件 %1。").arg(QDir::toNativeSeparators(certificate));
  if (QMessageBox::question(this, tr("重置本机身份"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
      QMessageBox::Yes)
    return;
  if (!deskflow::gui::TlsUtility::generateCertificate()) {
    QMessageBox::warning(this, tr("重置本机身份"), tr("无法生成新的证书。"));
    return;
  }
  m_window.m_fingerprint = {QCryptographicHash::Sha256, deskflow::gui::TlsUtility::certFingerprint()};
  m_window.updateFingerprintButton();
  restartCore();
  refresh();
}

void ProductView::clearAllSettings()
{
  if (QMessageBox::question(this, tr("清除全部设置"), tr("布局、快捷键、权限和配对都会清除，DeskSkim 会重新打开。此操作无法撤销。"),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
    return;
  if (pref::launchesAtLogin() && !pref::setLaunchAtLogin(false)) {
    QMessageBox::warning(this, tr("清除全部设置"), tr("无法更新 DeskSkim 的开机自启动项。"));
    return;
  }
  m_window.clearSettings();
}

void ProductView::refreshAdvanced(bool host)
{
  const bool writable = Settings::isWritable();
  for (auto *control : std::initializer_list<QWidget *>{m_network, m_port, m_clipboardLimit, m_runCommands, m_enterCommand,
                                                        m_exitCommand, m_useService, m_protocol, m_externalLayout,
                                                        m_changeLayoutFile, m_clearSettings})
    control->setEnabled(writable);
  const auto show = [](QSpinBox *field, int value) {
    if (field->hasFocus())
      return;
    field->setMinimum(qMin(1, value));
    field->setValue(value);
  };
  show(m_port, Settings::value(Settings::Core::Port).toInt());
  show(m_clipboardLimit, Settings::value(Settings::Server::ClipboardSize).toInt());
  m_clipboardLimit->parentWidget()->setVisible(host);

  const bool enter = Settings::value(Settings::Core::EnableEnterCommand).toBool();
  const bool exit = Settings::value(Settings::Core::EnableExitCommand).toBool();
  const bool commands = enter || exit || m_commandsOpen;
  m_runCommands->setChecked(commands);
  for (const auto &[field, value] :
       {std::pair{m_enterCommand, enter ? Settings::value(Settings::Core::ComputerEnterCommand).toString() : QString{}},
        std::pair{m_exitCommand, exit ? Settings::value(Settings::Core::ComputerExitCommand).toString() : QString{}}}) {
    field->parentWidget()->setVisible(commands);
    if (!field->hasFocus() && field->text() != value)
      field->setText(value);
  }

#ifdef Q_OS_WIN
  m_useService->parentWidget()->setVisible(!Settings::isPortableMode());
#else
  m_useService->parentWidget()->hide();
#endif
  m_useService->setChecked(Settings::value(Settings::Core::ProcessMode).value<Settings::ProcessMode>() ==
                           Settings::ProcessMode::Service);
  m_protocol->parentWidget()->setVisible(host);
  if (!m_protocol->view()->isVisible())
    m_protocol->setCurrentIndex(qMax(0, m_protocol->findData(networkProtocolToOption(Settings::networkProtocol()))));

  const bool external = Settings::value(Settings::Server::ExternalConfig).toBool();
  m_externalLayout->parentWidget()->setVisible(host);
  m_externalLayout->setChecked(external);
  m_changeLayoutFile->setVisible(external);
  m_externalLayout->parentWidget()->findChild<QLabel *>(QStringLiteral("description"))->setText(
      external ? tr("屏幕位置和快捷键只读，来自 %1。")
                     .arg(QDir::toNativeSeparators(Settings::value(Settings::Server::ExternalConfigFile).toString()))
               : tr("打开后，屏幕位置和快捷键改为只读。"));
}

bool ProductView::coreSettingsChanged() const
{
  return m_coreSettings != pref::coreSettings();
}

// Sound travels over the extension channel, and the core only opens that when it starts.
void ProductView::shareMicrophone()
{
  if (pref::encrypted(Mode::Server) && !pref::extensionPermission(Mode::Server)) {
    if (openExtensions()) {
      recordEvent("permissions");
      Settings::save();
      restartCore();
      // The microphone is off in a core that just started. Wait for its first report to turn it on.
      m_microphoneRequest.setRemainingTime(15000);
      m_window.updateWorkbench({});
    }
    refresh();
    return;
  }
  auto &core = m_window.m_coreProcess;
  const auto source = Settings::value(pref::kAudioInput);
  if (source.isValid())
    core.sendWorkbenchAction(actionCommand(QStringLiteral("source"), source.toString()));
  core.sendWorkbenchAction("follow");
}

void ProductView::rememberMicrophone(bool on)
{
  if (Settings::value(pref::kMicrophoneOn).toBool() == on)
    return;
  Settings::setValue(pref::kMicrophoneOn, on);
  Settings::save();
}

void ProductView::restartCore()
{
  if (m_window.m_coreProcess.isStarted())
    m_window.resetCore();
  rememberCoreSettings();
}

// The certificate of the paired controller at the address in the settings, or empty. Only this one is looked for: an
// address the user typed must not lead back to an earlier controller.
QString ProductView::pairedController() const
{
  const auto host = Settings::value(Settings::Client::RemoteHost).toString();
  if (host.isEmpty() || !Settings::value(Settings::Security::TlsEnabled).toBool())
    return {};
  const auto known = Settings::value(kControllerIdentity).toMap();
  auto fingerprint = known.value("fingerprint").toString();
  if (known.value("host").toString() != host) {
    const auto paired = Settings::value(kPairedHosts).toMap().keys(host);
    fingerprint = paired.size() == 1 ? paired.first() : QString{};
  }
  const Fingerprint sha256{QCryptographicHash::Sha256, QByteArray::fromHex(fingerprint.toLatin1())};
  FingerprintDatabase db;
  return sha256.isValid() && db.read(m_window.trustedFingerprintDatabase()) && db.isTrusted(sha256) ? fingerprint :
                                                                                                      QString{};
}

void ProductView::followRecovery()
{
  connect(m_recovery, &deskskim::discovery::Recovery::proposed, this, &ProductView::useFoundAddress);
  connect(m_recovery, &deskskim::discovery::Recovery::abandoned, this, [this] { useFoundAddress({}); });
}

// After the address of the controller changed, look for it under a new one.
void ProductView::lookForController()
{
  if (!m_switching.hasExpired())
    return;
  const auto &core = m_window.m_coreProcess;
  const bool connected = core.connectionState() == deskflow::core::ConnectionState::Connected;
  // Only a controller that refuses the session has an answer worth remembering.
  if (connected || !core.isStarted())
    m_answered.stop();
  // Nobody will tell any more whether this attempt was right.
  if (const auto found = deskskim::discovery::foundAddress();
      !core.isStarted() && !found.address.isEmpty() && !found.confirmed)
    deskskim::discovery::clearFoundAddress();
  deskskim::discovery::Recovery::Target target;
  if (m_window.coreMode() == Mode::Client && core.isStarted() && !connected && !m_answered.isActive()) {
    target.identity = deskskim::peer::desktopIdentity(QByteArray::fromHex(pairedController().toLatin1()));
    for (const auto &address : deskskim::discovery::serverAddresses())
      target.addresses.append(deskskim::discovery::endpoint(address).host);
    target.port = static_cast<quint16>(deskskim::discovery::chosenController().port);
  }
  m_recovery->update(target);
}

// Lets the core try this address before the one in the settings, or only the latter again.
void ProductView::useFoundAddress(const QString &address)
{
  m_chosenRefused = false;
  if (address.isEmpty()) {
    deskskim::discovery::clearFoundAddress();
  } else {
    const auto chosen = Settings::value(Settings::Client::RemoteHost).toString().section(u',', 0, 0).trimmed();
    const auto port = deskskim::discovery::endpoint(chosen).port;
    deskskim::discovery::setFoundAddress({port > 0 ? address + u':' + QString::number(port) : address, pairedController()});
  }
  if (!m_window.m_coreProcess.isStarted())
    return;
  m_switching.setRemainingTime(kLongestRestart);
  m_switchAddress();
}

// The core reached somebody else than the paired controller. False when the user has to know.
bool ProductView::refuseFoundController()
{
  // Still from the core that is being replaced.
  if (!m_switching.hasExpired())
    return true;
  const auto found = deskskim::discovery::foundAddress().address;
  if (found.isEmpty())
    return false;
  if (deskskim::discovery::endpoint(found).host != m_window.m_coreProcess.triedController()) {
    // At the chosen address. The core goes on to the found one, so ask only when that did not help.
    return !std::exchange(m_chosenRefused, true);
  }
  m_recovery->refused();
  useFoundAddress({});
  return true;
}

// The user paired with this one at the address in the settings, whoever was there before.
void ProductView::choseController(const QString &fingerprint)
{
  deskskim::discovery::clearFoundAddress();
  rememberController(fingerprint);
}

void ProductView::rememberController(const QString &fingerprint)
{
  Settings::setValue(kControllerIdentity,
                     QVariantMap{{"host", Settings::value(Settings::Client::RemoteHost)}, {"fingerprint", fingerprint}});
}

// The core reached a trusted controller. It may still refuse the session, for example because of the name.
void ProductView::reachedController(const QString &fingerprint, const QString &address)
{
  using namespace deskskim::discovery;
  const auto host = Settings::value(Settings::Client::RemoteHost).toString();
  const auto known = Settings::value(kControllerIdentity).toMap();
  const auto before = pairedController();
  m_chosenRefused = false;
  if (const auto found = foundAddress(); !found.address.isEmpty() && address == endpoint(found.address).host) {
    // Another controller that this computer is paired with was not asked for either. The core left it already.
    if (fingerprint != found.fingerprint) {
      refuseFoundController();
      return;
    }
    if (host.contains(u',') || QHostAddress(endpoint(host).host).isNull()) {
      // A name stays, it works again as soon as the network knows its new address. So does a list of addresses.
      setFoundAddress({found.address, fingerprint, true});
    } else {
      m_window.setProductAddress(found.address);
      auto paired = Settings::value(kPairedHosts).toMap();
      if (paired.contains(fingerprint)) {
        paired.insert(fingerprint, found.address);
        Settings::setValue(kPairedHosts, paired);
      }
      if (auto shown = Settings::value(kKnownHost).toMap(); shown.value("address").toString() == host) {
        shown.insert("address", found.address);
        Settings::setValue(kKnownHost, shown);
      }
      clearFoundAddress();
    }
  } else if (fingerprint != before && known.value("host").toString() == host &&
             known.value("fingerprint").toString() == before) {
    // Its address or name went to another paired controller. This one may be used as always, but the user chose the other.
    if (!found.confirmed)
      clearFoundAddress();
    m_answered.start();
    return;
  } else if (!found.confirmed || fingerprint != found.fingerprint) {
    clearFoundAddress();
  }
  rememberController(fingerprint);
  Settings::save();
  m_answered.start();
  refresh();
}

void ProductView::rememberCoreSettings()
{
  m_coreSettings = pref::coreSettings();
  m_corePointerSpeeds = Settings::value(pref::kPointerSpeeds).toMap();
  m_coreSoundStick = soundStick();
}

void ProductView::buildServerSettings(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *edges = settingsCard(layout);
  m_edgeSwitch = settingButtons(edges, tr("鼠标碰到屏幕边缘时"), tr("误切较多时，选后两种。"));
  for (const auto &choice : {tr("立即切换"), tr("停留后切"), tr("连碰两次")})
    m_edgeSwitch->addItem(choice);
  connect(m_edgeSwitch, &ChoiceButtons::activated, this, [this](int index) {
    Settings::setValue(Settings::Server::EnableSwitchDelay, index == 1);
    Settings::setValue(Settings::Server::EnableSwitchDoubleTap, index == 2);
    saveSettings();
  });
  const auto duration = [this, edges](const QString &title, const QString &key) {
    auto *field = settingNumber(settingsLine(edges), title, {}, tr("毫秒"));
    field->setSingleStep(50);
    connect(field, &QSpinBox::editingFinished, this, [this, field, key] {
      if (!field->isEnabled() || field->value() == Settings::value(key).toInt())
        return;
      const int value = qBound(kMinSwitchDuration, field->value(), kMaxSwitchDuration);
      field->setRange(kMinSwitchDuration, kMaxSwitchDuration);
      field->setValue(value);
      Settings::setValue(key, value);
      saveSettings();
    });
    return field;
  };
  m_switchDelay = duration(tr("停留时间"), Settings::Server::SwitchDelay);
  m_switchDoubleTap = duration(tr("两次间隔"), Settings::Server::SwitchDoubleTap);

  auto *behavior = settingsCard(layout);
  m_screenLock = settingChoice(behavior, tr("锁定在当前屏幕"), tr("锁定后，鼠标不会穿过边缘。"));
  m_screenLock->addItems({tr("Scroll Lock 切换"), tr("开始共享时就锁定"), tr("不使用")});
  connect(m_screenLock, &QComboBox::activated, this, [this](int index) {
    Settings::setValue(Settings::Server::DisableLockToComputer, index == 2);
    Settings::setValue(Settings::Server::DefaultLockToComputerState, index == 1);
    saveSettings();
  });
  m_relativeMouse = settingSwitch(settingsLine(behavior), tr("游戏和三维软件模式"),
                                 tr("视角乱转时打开。只发送移动量，不发送位置。"));
  connectSettingSwitch(m_relativeMouse, Settings::Server::RelativeMouseMoves);
  layout->addStretch();
}

void ProductView::buildScrolling(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  auto *scrolling = settingsCard(layout);
  m_invertScroll = settingSwitch(settingsLine(scrolling), tr("反转滚动方向"), tr("主控滚轮和这台电脑的方向相反时打开。"));
  connect(m_invertScroll, &QCheckBox::clicked, this, [this](bool invert) {
    Settings::setValue(Settings::Client::InvertYScroll, invert);
    Settings::setValue(Settings::Client::InvertXScroll, invert);
    saveSettings();
  });
  m_smoothScrolling = settingSwitch(settingsLine(scrolling), tr("平滑滚动"),
                                    tr("用主控的滚轮时，页面连续滚动。不要和 LinearMouse 的平滑滚动同时打开。"));
  connectSettingSwitch(m_smoothScrolling, pref::kSmoothScrolling);
#ifndef Q_OS_MACOS
  m_smoothScrolling->parentWidget()->hide();
#endif
  m_scrollSpeed = settingChoice(scrolling, tr("滚动速度"));
  for (const double speed : kScrollSpeeds)
    m_scrollSpeed->addItem(QString::number(speed, 'f', 1), speed);
  connect(m_scrollSpeed, &QComboBox::activated, this, [this](int index) {
    const auto speed = m_scrollSpeed->itemData(index);
    Settings::setValue(Settings::Client::YScrollScale, speed);
    Settings::setValue(Settings::Client::XScrollScale, speed);
    saveSettings();
  });
  auto *keyboard = settingsCard(layout);
  m_keyboardLayout = settingSwitch(settingsLine(keyboard), tr("使用主控的键盘布局"), tr("两台电脑需要装有相同的布局。"));
  connectSettingSwitch(m_keyboardLayout, Settings::Client::LanguageSync);
  layout->addStretch();
}

void ProductView::buildDiagnostics(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  m_eventProfile = Settings::settingsFile() + QStringLiteral(".events");
  const auto stored = QSettings(m_eventProfile, QSettings::IniFormat).value("events").toByteArray();
  const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-14).toMSecsSinceEpoch();
  for (const auto &value : QJsonDocument::fromJson(stored).array()) {
    const auto event = value.toObject();
    if (event.value("time").toInteger() >= cutoff) m_events.append(event);
  }
  m_eventFilter = new QWidget(page);
  auto *filter = new QHBoxLayout(m_eventFilter);
  filter->setContentsMargins(0, 0, 0, 0);
  m_eventFilterText = text({}, m_eventFilter, "description");
  filter->addWidget(m_eventFilterText, 1);
  auto *all = button(filter, m_eventFilter, tr("显示全部"));
  all->setObjectName(QStringLiteral("link"));
  connect(all, &QPushButton::clicked, this, &ProductView::showDiagnostics);
  layout->addWidget(m_eventFilter);
  auto *events = settingsCard(layout);
  m_eventsView = new QTableWidget(0, 2, events);
  m_eventsView->setObjectName(QStringLiteral("eventTable"));
  m_eventsView->setAccessibleName(tr("事件日志"));
  m_eventsView->horizontalHeader()->hide();
  m_eventsView->verticalHeader()->hide();
  m_eventsView->verticalHeader()->setDefaultSectionSize(kEventHeight);
  m_eventsView->verticalHeader()->setMinimumSectionSize(kEventHeight);
  m_eventsView->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  m_eventsView->setColumnWidth(0, 88);
  m_eventsView->setShowGrid(false);
  m_eventsView->setWordWrap(false);
  m_eventsView->setFrameShape(QFrame::NoFrame);
  m_eventsView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_eventsView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_eventsView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_eventsView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_eventsView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_eventsView->setTabKeyNavigation(false);
  events->layout()->setContentsMargins(1, 1, 1, 1);
  events->layout()->addWidget(m_eventsView);
  m_noEvents = text(tr("还没有记录。"), events, "description");
  m_noEvents->setContentsMargins(15, 13, 15, 13);
  events->layout()->addWidget(m_noEvents);
  renderEvents();
  auto *tools = settingsCard(layout);
  auto *exportLine = settingsLine(tools);
  auto *exportRow = row(exportLine, tr("导出诊断包"), tr("包含事件、版本和连接状态。设备名会换成代号，导出前可以预览。"));
  auto *exportLog = button(exportRow, exportLine, tr("预览并导出"));
  exportRow->setAlignment(exportLog, Qt::AlignVCenter);
  connect(exportLog, &QPushButton::clicked, this, &ProductView::previewDiagnostic);
  m_detailedLog = settingSwitch(settingsLine(tools), tr("详细日志"), tr("排查问题时打开，会占用更多磁盘。"));
  connect(m_detailedLog, &QCheckBox::clicked, this, [this](bool detailed) {
    Settings::setValue(Settings::Log::Level, LogLevel::toOption(detailed ? LogLevel::Level::Debug : LogLevel::Level::Info));
    Settings::setValue(Settings::Log::ToFile, detailed);
    Settings::setValue(Settings::Log::GuiDebug, detailed);
    saveSettings();
  });
  layout->addStretch();
}

void ProductView::selectPage(Page page)
{
  m_pages->setCurrentIndex(page);
  if (page == Diagnostics) renderEvents();
  for (int index = 0; index < PageCount; ++index)
    m_navigation[index]->setChecked(index == page);
  const bool settings = page >= Audio;
  if (settings) m_lastSettings = page;
  m_settingsButton->setChecked(settings);
  m_settingsNavigation->setVisible(settings);
  if (page == Audio)
    refreshInputSources();
  refresh();
}

void ProductView::showDevices()
{
  selectPage(Devices);
}

void ProductView::showDiagnostics()
{
  m_eventDevice.clear();
  selectPage(Diagnostics);
}

// Nothing else is useful before this choice, so it takes the whole window.
QWidget *ProductView::buildRoles()
{
  auto *page = new QWidget(this);
  auto *outer = new QHBoxLayout(page);
  outer->setContentsMargins(24, 24, 24, 24);
  auto *column = new QWidget(page);
  column->setMaximumWidth(660);
  outer->addStretch();
  outer->addWidget(column, 100);
  outer->addStretch();
  auto *layout = new QVBoxLayout(column);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(4);
  layout->addStretch();
  layout->addWidget(text(tr("键盘和鼠标插在哪台电脑上？"), column, "pageTitle"));
  layout->addWidget(text(tr("以后可以在左下角更换。"), column, "description"));
  layout->addSpacing(16);
  auto *pair = new QHBoxLayout;
  pair->setSpacing(14);
  const auto choice = [&](int index, const QString &title, const QString &description, Mode role) {
    auto *option = button(pair, column, {});
    option->setObjectName(QStringLiteral("role"));
    option->setAccessibleName(title);
    option->setAccessibleDescription(description);
    option->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *body = new QVBoxLayout(option);
    body->setContentsMargins(20, 20, 20, 20);
    body->setSpacing(0);
    m_roleIcons[index] = new QLabel(option);
    body->addWidget(m_roleIcons[index]);
    body->addSpacing(19);
    body->addWidget(text(title, option, "roleTitle"));
    body->addWidget(text(description, option, "description"));
    body->addStretch();
    for (auto *label : option->findChildren<QLabel *>())
      label->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(option, &QPushButton::clicked, this, [this, role] {
      m_window.setProductRole(role);
      selectPage(Devices);
    });
  };
  choice(0, tr("这台电脑"), tr("把这套键鼠共享给其他电脑。这台是主控。"), Mode::Server);
  choice(1, tr("另一台电脑"), tr("用那台的键鼠控制这台。这台是被控。"), Mode::Client);
  layout->addLayout(pair);
  layout->addStretch();
  return page;
}

void ProductView::editRole()
{
  const bool host = m_window.coreMode() == Mode::Server;
  const auto peer = m_connectedHost.isEmpty() ? tr("主控") : m_connectedHost;
  Sheet dialog(this, tr("更换角色？"), tr("更换角色？"));
  dialog.setObjectName(QStringLiteral("changeRole"));
  dialog.body->addWidget(text((host ? tr("改成被控后，这台电脑会停止共享，已连接的设备会断开。")
                                    : tr("改成主控后，会断开与 %1 的连接。").arg(peer)) +
                              tr("屏幕位置和配对都会保留。"), &dialog));
  auto *cancel = dialog.answer(tr("取消"));
  connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  auto *change = dialog.answer(host ? tr("改成被控") : tr("改成主控"), true);
  connect(change, &QPushButton::clicked, &dialog, &QDialog::accept);
  cancel->setFocus();
  if (dialog.exec() != QDialog::Accepted)
    return;
  m_window.setProductRole(host ? Mode::Client : Mode::Server);
  selectPage(Devices);
}

// The extension channel has no switch of its own. Choices that were stored while it was closed were not in
// effect, so opening it for one feature must not bring the others back.
bool ProductView::openExtensions()
{
  const auto mode = m_window.coreMode();
  if (pref::extensionPermission(mode))
    return true;
  if (!saveSharingPolicy(this, [](QJsonObject &policy) {
        policy["receiveFiles"] = false;
        policy["receiveLinks"] = false;
      }))
    return false;
  for (const auto &key : {Settings::Security::ClipboardChannel, pref::kAllowCapture, pref::kFiles, pref::kAllowLock,
                          pref::kAllowIme, pref::kAllowVoice})
    Settings::setValue(key, false);
  Settings::setValue(pref::kAudioOutput, QStringLiteral(""));
  Settings::setValue(deskskim::kReturnAudio, false);
  Settings::setValue(Settings::Security::ExtensionChannel, true);
  const QSignalBlocker blocked(m_window.m_actionExtensionChannel);
  m_window.m_actionExtensionChannel->setChecked(true);
  return true;
}

void ProductView::restoreEncryption()
{
  // Extensions that were only off because of this must stay off until the user allows them.
  if (!Settings::value(Settings::Security::ExtensionChannel).isValid())
    Settings::setValue(Settings::Security::ExtensionChannel, false);
  Settings::setValue(Settings::Security::TlsEnabled, true);
  if (m_window.coreMode() == Mode::Server)
    Settings::setValue(Settings::Security::CheckPeers, true);
  Settings::save();
  refresh();
}

void ProductView::buildPermissions(QWidget *page)
{
  auto *layout = static_cast<QVBoxLayout *>(page->layout());
  m_permissionNotice = noticeCard(layout);
  auto *notice = static_cast<QHBoxLayout *>(m_permissionNotice->layout());
  notice->addWidget(text(tr("加密已关闭，这些权限暂时不起作用。"), m_permissionNotice), 1);
  connect(button(notice, m_permissionNotice, tr("恢复加密")), &QPushButton::clicked, this, &ProductView::restoreEncryption);

  const auto changed = [this] {
    recordEvent("permissions");
    Settings::save();
  };
  const auto connectSwitch = [this, changed](QCheckBox *control, const std::function<void(bool)> &change) {
    connect(control, &QCheckBox::clicked, this, [this, changed, change](bool enabled) {
      if (!enabled || openExtensions()) {
        change(enabled);
        changed();
      }
      refresh();
    });
  };

  auto *clipboard = settingsCard(layout);
  auto *clipboardLine = settingsLine(clipboard);
  m_shareClipboard = settingSwitch(clipboardLine, tr("同步剪贴板"), tr("文字和图片。"));
  m_shareImages = button(static_cast<QVBoxLayout *>(clipboardLine->layout()), clipboardLine, tr("同时同步图片"));
  m_shareImages->setObjectName(QStringLiteral("link"));
  m_shareImages->setFlat(true);
  m_shareImages->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  const auto share = [this, changed](bool enabled) {
    const auto mode = m_window.coreMode();
    const bool images = enabled && pref::encrypted(mode);
    if (!images || openExtensions()) {
      if (mode == Mode::Server) {
        if (Settings::value(Settings::Server::EnableClipboard).toBool() != enabled) {
          // The desktop portal has to ask again.
          Settings::setValue(Settings::Server::XdpRestoreToken, QString());
          Settings::setValue(Settings::Server::XdpClipboardRetried, false);
        }
        Settings::setValue(Settings::Server::EnableClipboard, enabled);
        if (enabled && !Settings::value(Settings::Server::ClipboardSize).toUInt())
          Settings::setValue(Settings::Server::ClipboardSize, Settings::defaultValue(Settings::Server::ClipboardSize));
      }
      if (images && !Settings::value(pref::kAllowCapture).isValid())
        Settings::setValue(pref::kAllowCapture, false);
      Settings::setValue(Settings::Security::ClipboardChannel, images);
      changed();
    }
    refresh();
  };
  connect(m_shareClipboard, &QCheckBox::clicked, this, share);
  connect(m_shareImages, &QPushButton::clicked, this, [share] { share(true); });
  m_allowCapture = settingSwitch(settingsLine(clipboard), tr("区域截图"), QStringLiteral(" "));
  connectSwitch(m_allowCapture, [](bool enabled) { Settings::setValue(pref::kAllowCapture, enabled); });

  auto *incoming = settingsCard(layout);
  auto *filesLine = settingsLine(incoming);
  m_receiveFiles = new QComboBox(filesLine);
  m_receiveFiles->addItems({tr("不接收"), tr("每次询问"), tr("直接保存"), tr("保存并打开")});
  m_receiveFiles->setAccessibleName(tr("接收文件"));
  row(filesLine, tr("接收文件"), tr("保存到「%1」。").arg(QString{}))->addWidget(m_receiveFiles, 0, Qt::AlignVCenter);
  m_receiveFolder = button(static_cast<QVBoxLayout *>(filesLine->layout()), filesLine, tr("更改文件夹…"));
  m_receiveFolder->setObjectName(QStringLiteral("link"));
  m_receiveFolder->setFlat(true);
  m_receiveFolder->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(m_receiveFolder, &QPushButton::clicked, this, [this] {
    const auto folder = QFileDialog::getExistingDirectory(this, tr("选择接收目录"),
                                                          deskskim::peer::receiveDirectory(sharingPolicy()));
    if (!folder.isEmpty() && saveSharingPolicy(this, [&](QJsonObject &policy) { policy["directory"] = folder; }))
      refresh();
  });
  connect(m_receiveFiles, &QComboBox::activated, this, [this, changed](int mode) {
    if (mode == ReceiveNone || openExtensions()) {
      const bool saved = saveSharingPolicy(this, [mode](QJsonObject &policy) {
        policy["receiveFiles"] = mode != ReceiveNone;
        if (mode != ReceiveNone) {
          policy["directReceive"] = mode != ReceiveAsk;
          policy["autoOpen"] = mode == ReceiveOpen;
        }
      });
      if (saved) {
        Settings::setValue(pref::kFiles, mode != ReceiveNone);
        changed();
      }
    }
    refresh();
  });
  // Phones have nothing to do with paired computers, so this works whatever is allowed here.
  m_encryptPhone = settingSwitch(settingsLine(incoming), tr("加密手机传输"), tr("手机连接时会先提示不安全，需要手动继续。"));
  connectSettingSwitch(m_encryptPhone, pref::kEncryptPhone);
  m_receiveLinks = settingSwitch(settingsLine(incoming), tr("打开对方发来的网页链接"), tr("用本机默认浏览器打开。"));
  connectSwitch(m_receiveLinks, [this](bool enabled) {
    saveSharingPolicy(this, [enabled](QJsonObject &policy) { policy["receiveLinks"] = enabled; });
  });

  m_clientPermissions = settingsCard(layout);
  m_allowLock = settingSwitch(settingsLine(m_clientPermissions), tr("锁定这台电脑"), {});
  m_allowIme = settingSwitch(settingsLine(m_clientPermissions), tr("切换输入法"), {});
  m_allowVoice = settingSwitch(settingsLine(m_clientPermissions), tr("触发听写"),
                               tr("主控按住右 Ctrl 时，在这台电脑上按下听写键。"));
  for (const auto &[control, key] : {std::pair{m_allowLock, pref::kAllowLock}, std::pair{m_allowIme, pref::kAllowIme},
                                     std::pair{m_allowVoice, pref::kAllowVoice}})
    connectSwitch(control, [key](bool enabled) { Settings::setValue(key, enabled); });
  layout->addStretch();
}

void ProductView::refreshPermissions(bool host)
{
  const auto mode = m_window.coreMode();
  const bool encrypted = pref::encrypted(mode);
  const bool extensions = encrypted && pref::extensionPermission(mode);
  const bool images = extensions && Settings::value(Settings::Security::ClipboardChannel).toBool();
  const bool textOnly = host && !images && Settings::value(Settings::Server::EnableClipboard).toBool();
  const auto describe = [](const QWidget *control, const QString &value) {
    control->parentWidget()->findChild<QLabel *>(QStringLiteral("description"))->setText(value);
  };

  m_permissionNotice->setVisible(!encrypted);
  m_shareClipboard->setChecked(images || textOnly);
  m_shareClipboard->setEnabled(host || encrypted);
  describe(m_shareClipboard, textOnly ? tr("目前只同步文字。") : host ? tr("文字和图片。") :
                                 tr("文字和图片。如果主控只同步文字，关闭后仍会收到文字。"));
  m_shareImages->setVisible(textOnly && encrypted);
  m_allowCapture->parentWidget()->setVisible(images);
  m_allowCapture->setChecked(images && pref::capturePermission());
  auto *recording = m_allowCapture->parentWidget()->findChild<QLabel *>(QStringLiteral("description"));
#ifdef Q_OS_MACOS
  recording->setVisible(!host);
  recording->setText(tr("还需要在 macOS 的「屏幕录制」中允许 DeskSkim。"));
#else
  recording->hide();
#endif

  const auto policy = sharingPolicy();
  if (!m_receiveFiles->view()->isVisible())
    m_receiveFiles->setCurrentIndex(extensions ? receiveMode(policy) : ReceiveNone);
  m_receiveFiles->setEnabled(encrypted);
  m_receiveFolder->setVisible(encrypted && m_receiveFiles->currentIndex() != ReceiveNone);
  describe(m_receiveFiles, tr("保存到「%1」。").arg(PeerPanel::receiveDirectoryLabel(policy)));
  m_receiveLinks->setChecked(extensions && deskskim::peer::receivesLinks(policy));
  m_receiveLinks->setEnabled(encrypted);
  m_encryptPhone->setChecked(Settings::value(pref::kEncryptPhone).toBool());
  m_encryptPhone->setEnabled(Settings::isWritable());

  m_clientPermissions->setVisible(!host);
  m_clientPermissions->setEnabled(encrypted);
  m_allowLock->setChecked(extensions && pref::lockPermission());
  m_allowIme->setChecked(extensions && pref::receiveIme());
  m_allowVoice->setChecked(extensions && pref::voicePermission());

  m_encryptionNotice->setVisible(mode != Mode::None && !encrypted &&
                                 !Settings::value(pref::kEncryptionNoticeDismissed).toBool());
  m_encryptionText->setText(
      Settings::value(Settings::Security::TlsEnabled).toBool()
          ? tr("这台电脑关闭了设备身份核对，没有配对的设备也能连接。恢复后，没有配对过的设备需要重新配对，以前允许过的图片剪贴板、截图和文件会重新生效。")
          : tr("这台电脑关闭了加密，键盘输入会以明文经过局域网。恢复后，其他电脑也要恢复加密才能连接，以前允许过的图片剪贴板、截图和文件会重新生效。")
  );
}

void ProductView::refreshSettings(bool host)
{
  const bool writable = Settings::isWritable();
  for (auto *control : std::initializer_list<QWidget *>{
           m_launchAtLogin, m_startWithApp, m_closeBehavior, m_preventSleep, m_language, m_appearance,
           m_edgeSwitch, m_switchDelay, m_switchDoubleTap, m_screenLock, m_relativeMouse, m_invertScroll,
           m_smoothScrolling, m_scrollSpeed, m_keyboardLayout, m_detailedLog, m_startInTray})
    control->setEnabled(writable);

  const bool atLogin = pref::launchesAtLogin();
  m_launchAtLogin->setChecked(atLogin);
  m_startInTray->parentWidget()->setVisible(atLogin);
  m_startInTray->setChecked(Settings::value(Settings::Gui::Autohide).toBool());
  const auto startTitle = m_window.coreMode() == Mode::Client ? tr("打开后自动连接主控") : tr("打开后自动开始共享");
  m_startWithApp->setAccessibleName(startTitle);
  m_startWithApp->parentWidget()->findChild<QLabel *>(QStringLiteral("itemTitle"))->setText(startTitle);
  m_startWithApp->setChecked(Settings::value(pref::kStartSharingWithApp).toBool());
  m_preventSleep->setChecked(Settings::value(Settings::Core::PreventSleep).toBool());
  if (!m_language->view()->isVisible())
    m_language->setCurrentIndex(qMax(0, m_language->findData(Settings::value(Settings::Core::Language).toString())));
  for (const auto &[control, value] : {std::pair{m_closeBehavior, QVariant(Settings::value(Settings::Gui::CloseToTray).toBool())},
                                       std::pair{m_appearance, QVariant(Settings::value(pref::kAppearance).toString())}})
    control->setCurrentIndex(qMax(0, control->findData(value)));
  m_shortcuts[ClientFileShortcut].edit->parentWidget()->setVisible(m_window.coreMode() == Mode::Client);

  const bool delay = Settings::value(Settings::Server::EnableSwitchDelay).toBool();
  const bool doubleTap = !delay && Settings::value(Settings::Server::EnableSwitchDoubleTap).toBool();
  m_edgeSwitch->setCurrentIndex(delay ? 1 : doubleTap ? 2 : 0);
  const auto showDuration = [](QSpinBox *field, bool visible, const QString &key) {
    field->parentWidget()->setVisible(visible);
    if (!field->hasFocus()) {
      const int value = Settings::value(key).toInt();
      field->setRange(qMin(kMinSwitchDuration, value), qMax(kMaxSwitchDuration, value));
      field->setValue(value);
    }
  };
  showDuration(m_switchDelay, delay, Settings::Server::SwitchDelay);
  showDuration(m_switchDoubleTap, doubleTap, Settings::Server::SwitchDoubleTap);
  if (!m_screenLock->view()->isVisible())
    m_screenLock->setCurrentIndex(Settings::value(Settings::Server::DisableLockToComputer).toBool() ? 2 :
                                  Settings::value(Settings::Server::DefaultLockToComputerState).toBool() ? 1 : 0);
  m_relativeMouse->setChecked(Settings::value(Settings::Server::RelativeMouseMoves).toBool());

  m_invertScroll->setChecked(Settings::value(Settings::Client::InvertYScroll).toBool());
  m_smoothScrolling->setChecked(pref::smoothScrollingEnabled());
  if (!m_scrollSpeed->view()->isVisible()) {
    const auto stored = Settings::value(Settings::Client::YScrollScale);
    const auto speed = stored.toDouble();
    // Keep the final item only while the current profile needs a custom speed.
    constexpr int customIndex = kScrollSpeeds.size();
    if (m_scrollSpeed->count() > customIndex && m_scrollSpeed->itemData(customIndex).toDouble() != speed)
      m_scrollSpeed->removeItem(customIndex);
    auto index = m_scrollSpeed->findData(speed);
    if (index < 0) {
      index = m_scrollSpeed->count();
      m_scrollSpeed->addItem(stored.toString(), speed);
    }
    m_scrollSpeed->setCurrentIndex(index);
  }
  m_keyboardLayout->setChecked(Settings::value(Settings::Client::LanguageSync).toBool());

  m_autoStart->setEnabled(writable && host && m_window.productAutomationAvailable());
  m_uuYield->setEnabled(writable && host && m_window.productUuAvailable());
  m_autoStart->setChecked(Settings::value(pref::kStartOnUnlock).toBool());
  m_uuYield->setChecked(Settings::value(pref::kYieldToUu).toBool());
  m_sessionStatus->setText(tr("当前状态：%1").arg(m_window.productSessionStatus()));
  m_detailedLog->setChecked(LogLevel::fromOption(Settings::logLevelText()) > LogLevel::Level::Info ||
                            Settings::value(Settings::Log::ToFile).toBool() ||
                            Settings::value(Settings::Log::GuiDebug).toBool());
}

// Changes the running core has not picked up yet wait here until the user reconnects.
void ProductView::refreshReconnect(int devices)
{
  const auto current = pref::coreSettings();
  const bool speedsApplied = applyPointerSpeeds();
  const bool applied = applySoundStick() && speedsApplied;
  const bool pending = m_window.m_coreProcess.isStarted() && (current != m_coreSettings || !applied);
  m_reconnect->setVisible(pending);
  if (!pending)
    return;
  const QStringList permissions{Settings::Security::ExtensionChannel, Settings::Security::ClipboardChannel,
                                Settings::Server::EnableClipboard,    pref::kAllowCapture,
                                pref::kAllowLock,                     pref::kAllowIme,
                                pref::kAllowVoice,                    deskskim::kReturnAudio};
  const bool revoked = std::ranges::any_of(permissions, [&](const QString &key) {
    return m_coreSettings.value(key) == QStringLiteral("true") && current.value(key) != QStringLiteral("true");
  });
  const auto effect = m_window.coreMode() == Mode::Client ? tr("有改动要重新连接主控后生效。") :
                      devices > 0 ? tr("有改动要重连 %1 台设备后生效。").arg(devices) : tr("有改动要重新开始共享后生效。");
  m_reconnectText->setText(revoked ? effect + tr("刚关闭的权限在那之前仍然有效。") : effect);
}

void ProductView::saveHotkeys(const HotkeyList &updated)
{
  const auto previous = std::as_const(m_window.m_serverConfig).hotkeys();
  if (updated == previous)
    return;
  m_window.m_previousWorkbenchHotkeys = previous;
  m_window.m_appliedWorkbenchHotkeys = updated;
  m_window.m_serverConfig.replaceHotkeys(updated);
  Settings::save();
  m_window.refreshWorkbenchShortcuts();
  restartCore();
  refresh();
}

void ProductView::editShortcutRules()
{
  auto rules = std::as_const(m_window.m_serverConfig).hotkeys();
  Sheet dialog(this, tr("更多按键规则"));
  dialog.setObjectName(QStringLiteral("shortcutRules"));
  auto *area = new QScrollArea(&dialog);
  area->setWidgetResizable(true);
  area->setFrameShape(QFrame::NoFrame);
  area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  area->viewport()->setAutoFillBackground(false);
  dialog.body->addWidget(area);
  auto *add = dialog.answer(tr("添加规则"));
  connect(dialog.answer(tr("完成"), true), &QPushButton::clicked, &dialog, &QDialog::accept);

  std::function<void()> render = [&] {
    auto *surface = new QWidget;
    auto *list = new QVBoxLayout(surface);
    list->setContentsMargins(0, 0, 0, 0);
    QFrame *frame = nullptr;
    for (qsizetype i = 0; i < rules.size(); ++i) {
      const auto &entry = std::as_const(rules).at(i);
      for (qsizetype j = 0; j < entry.actions().size(); ++j) {
        const auto &action = entry.actions().at(j);
        if (!listedAsRule(action))
          continue;
        if (!frame)
          frame = settingsCard(list);
        auto *line = settingsLine(frame);
        const auto title = ruleText(action);
        auto *content = row(line, title, {});
        for (const auto &key : shortcutKeycaps(entry.keySequence())) {
          auto *cap = shortText(line, "keycap");
          cap->setText(key);
          cap->setAlignment(Qt::AlignCenter);
          cap->setFixedHeight(26);
          content->addWidget(cap, 0, Qt::AlignVCenter);
        }
        content->setSpacing(4);
        // The buttons go away with the list, so rebuild it after their click is done.
        auto *change = button(content, line, tr("更改"));
        change->setObjectName(QStringLiteral("link"));
        change->setAccessibleName(tr("更改%1快捷键").arg(title));
        connect(change, &QPushButton::clicked, &dialog, [&, i, j] {
          if (editShortcutRule(rules, i, j))
            QTimer::singleShot(0, &dialog, render);
        });
        auto *remove = button(content, line, tr("删除"));
        remove->setObjectName(QStringLiteral("link"));
        remove->setAccessibleName(tr("删除 %1").arg(title));
        connect(remove, &QPushButton::clicked, &dialog, [&, i, j] {
          rules[i].removeActionAt(int(j));
          if (std::as_const(rules).at(i).actions().isEmpty())
            rules.removeAt(i);
          QTimer::singleShot(0, &dialog, render);
        });
      }
    }
    if (!frame)
      list->addWidget(text(tr("还没有规则。可以添加切到某台设备、锁定当前屏幕等快捷键。"), surface, "description"));
    list->addStretch();
    area->setWidget(surface);
    surface->setAutoFillBackground(false);
    area->setFixedHeight(qBound(60, surface->sizeHint().height(), 380));
  };
  connect(add, &QPushButton::clicked, &dialog, [&] {
    if (editShortcutRule(rules, -1, -1))
      render();
  });
  render();
  if (dialog.exec() == QDialog::Accepted)
    saveHotkeys(rules);
}

bool ProductView::editShortcutRule(HotkeyList &rules, qsizetype hotkey, qsizetype index)
{
  const bool adding = hotkey < 0;
  auto candidate = adding ? KeySequence{} : std::as_const(rules).at(hotkey).keySequence();
  const auto original = candidate;
  const auto previous = adding ? Action{} : std::as_const(rules).at(hotkey).actions().at(index);
  quint32 virtualKey = 0;
  Qt::KeyboardModifiers modifiers;
  bool files = false;
  bool ordinary = true;
  KeySequence sent;

  Sheet dialog(this, adding ? tr("添加规则") : tr("更改规则"));
  dialog.setObjectName(QStringLiteral("shortcutRule"));
  auto *layout = dialog.body;
  auto *choice = new QComboBox(&dialog);
  choice->setAccessibleName(tr("要做的事"));
  auto choices = ruleChoices(m_window.m_serverConfig);
  if (!adding && std::ranges::none_of(choices, [&](const Action &item) { return item.text() == previous.text(); }))
    choices.prepend(previous);
  for (const auto &item : choices) {
    choice->addItem(ruleText(item));
    if (!adding && item.text() == previous.text())
      choice->setCurrentIndex(choice->count() - 1);
  }
  choice->addItem(tr("向全部设备发送按键…"));
  const int sendKeys = choice->count() - 1;
  auto *feedback = text({}, &dialog, "description");
  feedback->setWordWrap(true);
  QPushButton *save = nullptr;
  const auto validate = [&] {
    QString message;
    if (!ordinary)
      message = symbolKeys();
    else if (!candidate.valid())
      message = adding && std::as_const(candidate).sequence().isEmpty() ? QString{} : unusableKeys();
    else if (files || std::ranges::any_of(rules, [&](const Hotkey &entry) {
               return sameKeys(entry.keySequence(), candidate) && !sameKeys(entry.keySequence(), original);
             }))
      message = tr("这个组合键已用于其他操作。");
    else if (virtualKey && !sameKeys(candidate, original) && !systemShortcutAvailable(virtualKey, modifiers))
      message = tr("此组合键已被系统或其他应用占用。");
    feedback->setText(message);
    save->setEnabled(candidate.valid() && message.isEmpty() && (choice->currentIndex() != sendKeys || sent.valid()));
  };
  const auto prompt = tr("直接按下新的组合键");
  auto *recorder = new ShortcutRecorder(&dialog, [&](const QKeyEvent &event, QLineEdit &field) {
    candidate = recordedSequence(event.keyCombination());
    virtualKey = event.nativeVirtualKey();
    modifiers = event.modifiers();
    files = opensFiles(candidate);
    ordinary = ordinaryKey(event.keyCombination());
    field.setText(candidate.valid() ? shortcutText(candidate) : QString());
    validate();
  });
  recorder->setObjectName(QStringLiteral("shortcutRecorder"));
  recorder->setAccessibleName(prompt);
  recorder->setPlaceholderText(prompt);
  recorder->setText(shortcutText(candidate));
  auto *output = new ShortcutRecorder(&dialog, [&](const QKeyEvent &event, QLineEdit &field) {
    sent = recordedSequence(event.keyCombination());
    field.setText(sent.valid() ? shortcutText(sent) : QString());
    validate();
  });
  output->setObjectName(QStringLiteral("sentKeysRecorder"));
  output->setAccessibleName(tr("要发送的按键"));
  output->setPlaceholderText(tr("按下要发送的按键"));
  output->setVisible(false);
  layout->addWidget(recorder);
  layout->addWidget(choice);
  layout->addWidget(output);
  layout->addWidget(feedback);
  connect(dialog.answer(tr("取消")), &QPushButton::clicked, &dialog, &QDialog::reject);
  save = dialog.answer(tr("保存"), true);
  connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
  connect(choice, &QComboBox::currentIndexChanged, &dialog, [&](int current) {
    output->setVisible(current == sendKeys);
    validate();
  });
  validate();
  recorder->setFocus();
  if (dialog.exec() != QDialog::Accepted)
    return false;

  Action action;
  if (choice->currentIndex() == sendKeys) {
    action.setType(static_cast<int>(Action::Type::keystroke));
    action.setKeySequence(sent);
  } else {
    action = choices.at(choice->currentIndex());
  }
  if (!adding) {
    if (action.text() == previous.text())
      action = previous;
    else
      action.setActiveOnRelease(previous.activeOnRelease());
    if (sameKeys(candidate, original)) {
      rules[hotkey].actionAt(int(index)) = action;
      return true;
    }
    rules[hotkey].removeActionAt(int(index));
    if (std::as_const(rules).at(hotkey).actions().isEmpty())
      rules.removeAt(hotkey);
  }
  Hotkey entry;
  entry.setKeySequence(candidate);
  entry.addAction(action);
  rules.append(entry);
  return true;
}

void ProductView::moveScreen(int rowOffset, int columnOffset)
{
  if (!m_layoutGrid->isEnabled() || !m_layoutModel)
    return;
  const auto selected = m_layoutGrid->currentIndex();
  const auto moved = m_layoutModel->moveComputer(selected, rowOffset, columnOffset);
  if (moved.isValid())
    m_layoutGrid->setCurrentIndex(moved);
}

namespace {
QString layoutDraftPath()
{
  return Settings::settingsFile() + QStringLiteral(".layout-draft.json");
}

QJsonArray layoutPositions(const ComputerList &layout)
{
  QJsonArray positions;
  for (const auto &screen : layout)
    positions.append(screen.name());
  return positions;
}

ComputerList restoreLayoutDraft(const ComputerList &saved, int columns)
{
  QFile file(layoutDraftPath());
  if (!file.open(QIODevice::ReadOnly))
    return saved;
  const auto draft = QJsonDocument::fromJson(file.readAll()).object();
  const auto positions = draft.value("positions").toArray();
  if (draft.value("columns").toInt() != columns || draft.value("baseline").toArray() != layoutPositions(saved) ||
      positions.size() != saved.size())
    return saved;

  QHash<QString, Computer> screens;
  for (const auto &screen : saved)
    screens.insert(screen.name(), screen);

  auto restored = saved;
  QSet<QString> seen;
  bool hasPrimary = false;
  static const QRegularExpression screenName(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.-]{0,62}$"));
  for (qsizetype i = 0; i < positions.size(); ++i) {
    const auto name = positions.at(i).toString();
    const auto folded = name.toCaseFolded();
    if (!positions.at(i).isString() ||
        (!name.isEmpty() && (seen.contains(folded) || (!screens.contains(name) && !screenName.match(name).hasMatch()))))
      return saved;
    if (!name.isEmpty())
      seen.insert(folded);
    restored[i] = screens.value(name, Computer(name));
    hasPrimary |= restored.at(i).isServer();
  }
  return hasPrimary ? restored : saved;
}
}

bool ProductView::saveLayoutDraft() const
{
  if (!m_layoutModel || m_window.coreMode() != Settings::CoreMode::Server || m_window.m_serverConfig.useExternalConfig())
    return true;
  const auto path = layoutDraftPath();
  if (m_layoutComputers == m_savedComputers)
    return !QFile::exists(path) || QFile::remove(path);

  const QJsonObject draft{{"columns", m_layoutModel->columnCount()},
                          {"baseline", layoutPositions(m_savedComputers)}, {"positions", layoutPositions(m_layoutComputers)}};
  const auto data = QJsonDocument(draft).toJson(QJsonDocument::Compact);
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

void ProductView::applyLayout()
{
  if (!m_layoutModel || m_window.coreMode() != Settings::CoreMode::Server || m_window.m_serverConfig.useExternalConfig())
    return;
  if (!saveLayoutDraft()) {
    m_layoutState->setText(tr("无法保存布局，请检查配置目录是否可写。"));
    m_layoutState->show();
    return;
  }
  if (m_layoutComputers == m_savedComputers) {
    refreshLayout(true);
    return;
  }

  // The core accepts isolated screens and still applies the links on each
  // populated edge. Check the screen identities independently of reachability.
  QSet<QString> names;
  int screenCount = 0;
  int primaryCount = 0;
  for (const auto &screen : m_layoutComputers) {
    if (screen.isNull()) continue;
    names.insert(screen.name().toCaseFolded());
    ++screenCount;
    primaryCount += screen.isServer();
  }
  if (primaryCount != 1 || names.size() != screenCount) {
    m_layoutState->setText(tr("无法应用布局，请检查主控和设备名称。"));
    m_layoutState->show();
    return;
  }

  auto &core = m_window.m_coreProcess;
  auto draft = m_window.m_serverConfig;
  draft.setComputers(m_layoutComputers);
  if (!core.saveServerLayout(draft)) {
    m_layoutState->setText(tr("无法保存布局，请检查配置目录是否可写。"));
    m_layoutState->show();
    return;
  }

  m_window.m_serverConfig.setComputers(m_layoutComputers);
  m_savedComputers = m_layoutComputers;
  recordEvent("layout");
  Settings::save();
  if (Settings::proxy().get().status() == QSettings::NoError)
    QFile::remove(layoutDraftPath());
  if (core.isStarted() && !core.reloadServerLayout())
    m_window.resetCore();
  refreshLayout(true);
}

void ProductView::refresh()
{
  lookForController();
  updateSearch();
  const auto mode = m_window.coreMode();
  const bool host = mode == Mode::Server;
  const bool client = mode == Mode::Client;
  const auto &core = m_window.m_coreProcess;
  const auto process = core.processState();
  const auto connected = core.connectionState();
  const bool started = core.isStarted();
  const bool busy = process == deskflow::core::ProcessState::Stopping;
  const bool yielded = host && !started && !m_window.productAutomaticStartAllowed();
  m_role->setText(host ? tr("主控") : client ? tr("被控") : QString{});
  m_roles->setVisible(mode == Mode::None);
  m_shell->setVisible(mode != Mode::None);
  const auto self = m_window.m_serverConfig.getServerName();
  m_selfName->setText(m_selfName->fontMetrics().elidedText(self, Qt::ElideRight, 136));
  m_selfName->setToolTip(self);
  QString service = tr("共享已停止");
  if (yielded)
    service = m_window.productSessionStatus();
  else if (client)
    service = started ? tr("正在连接") : tr("未连接");
  else if (host && started)
    service = connected == deskflow::core::ConnectionState::Listening ||
              connected == deskflow::core::ConnectionState::Connected ? tr("共享运行中") : tr("正在开始共享");
  m_toggle->setText(client ? (started ? tr("断开连接") : tr("连接")) : (started ? tr("停止共享") : tr("开始共享")));
  setPrimary(m_toggle, !started);
  m_toggle->setEnabled(!busy && (started || !client || !m_address->text().trimmed().isEmpty()));
  m_hostPanel->setVisible(!client);
  m_hostPanel->setEnabled(host);
  m_clientPanel->setVisible(client);
  if (client && !m_address->hasFocus() && !m_address->isModified()) {
    const QSignalBlocker blocked(m_address);
    m_address->setText(Settings::value(Settings::Client::RemoteHost).toString());
    m_toggle->setEnabled(!busy && (started || !m_address->text().trimmed().isEmpty()));
  }
  m_navigation[Controller]->setVisible(host);
  m_navigation[ServerSettings]->setVisible(host);
  m_navigation[Scrolling]->setVisible(client);
  m_navigation[Automation]->setVisible(host && m_window.productAutomationAvailable());
  m_navigation[Advanced]->setVisible(host || client);
  m_navigation[Audio]->setVisible(host || client);
  m_navigation[Permissions]->setVisible(host || client);
  m_sender->setVisible(host);
  m_receiver->setVisible(client);
  m_returned->setVisible(host);
  m_returning->setVisible(client);
  const auto home = client ? tr("连接") : tr("设备");
  m_navigation[Devices]->setProperty("title", home);
  m_navigation[Devices]->setAccessibleName(home);
  arrangeWidth();
  m_editLayout->setVisible(!client);
  if (m_navigation[m_lastSettings]->isHidden())
    m_lastSettings = Preferences;
  if (m_navigation[m_pages->currentIndex()]->isHidden()) {
    selectPage(Devices);
    return;
  }
  const auto &previous = m_lastObserved;
  const auto &snapshot = m_window.m_workbenchSnapshot;
  if (!host || !started || snapshot.isEmpty() || !m_state.update(snapshot))
    m_state = {};

  const auto address = Settings::value(Settings::Client::RemoteHost).toString();
  if (client) {
    const bool live = started && connected == deskflow::core::ConnectionState::Connected;
    // The first attempt has no connection to lose.
    const auto state = live ? QStringLiteral("connected") : m_clientState.isEmpty() ? QString{} : QStringLiteral("disconnected");
    if (m_clientState != state)
      recordEvent(state, address);
    m_clientState = started ? state : QString{};
    learnController(live, address);
    if (live) service = tr("已连接到 %1").arg(m_connectedHost);
    else if (started && m_clientState == QStringLiteral("disconnected"))
      service = tr("连接断开，正在重试");
  } else {
    m_clientState.clear();
    m_connectedHost.clear();
    m_connectedSystem.clear();
  }
  const auto activeDevices = [](const deskskim::WorkbenchState &state, bool audio) {
    QStringList names;
    for (const auto &peer : state.devices())
      if (!peer.primary && (audio ? peer.receivingAudio : peer.input)) names.append(peer.name);
    return names;
  };
  const bool fresh = !m_state.devices().isEmpty();
  const auto online = activeDevices(m_state, false);
  if (host && fresh) {
    service = tr("共享中，%1 台已连接").arg(online.size());
    for (const auto &name : online)
      if (!activeDevices(previous, false).contains(name)) recordEvent("connected", name);
    m_dropped.removeIf([&online](const QString &name) { return online.contains(name); });
  }
  if (!host || !started)
    m_dropped.clear();
  const bool healthy = client ? started && connected == deskflow::core::ConnectionState::Connected : fresh && !yielded;
#ifdef Q_OS_MACOS
  const bool missingAccess = (host || client) && !hasOSXAccessibilityPermission();
  m_accessibilityNotice->setVisible(missingAccess);
  if (missingAccess && !started) service = tr("等待 macOS 辅助功能授权");
#endif
  m_service->setText(service);
  setTone(m_serviceDot, healthy ? "live" : "");
  // While sharing, the left side says who has the pointer and the right side counts devices.
  const bool sharing = host && healthy;
  for (auto *item : {static_cast<QWidget *>(m_serviceRule), static_cast<QWidget *>(m_serviceDot),
                     static_cast<QWidget *>(m_service)})
    item->setVisible(sharing);
  const auto focus = m_state.focus();
  const bool away = sharing && !focus.isEmpty() && focus != m_window.m_serverConfig.getServerName();
  m_stateDot->setVisible(!sharing);
  setTone(m_stateDot, healthy ? "live" : yielded || (client && started) ? "warn" : "");
  m_focus->setText(sharing ? tr("正在控制") : service);
  m_focusName->setText(away ? focus : tr("本机"));
  m_focusName->setVisible(sharing);
  m_returnHome->setVisible(away);
  m_returnHome->setEnabled(m_window.m_coreProcess.canControlWorkbench());
  if (fresh || !started)
    for (const auto &name : activeDevices(previous, false))
      if (!online.contains(name)) {
        recordEvent("disconnected", name);
        if (host && started) m_dropped.append(name);
      }
  const auto sending = activeDevices(m_state, true);
  const auto wasSending = activeDevices(previous, true);
  if (fresh || !started)
    for (const auto &name : wasSending)
      if (!sending.contains(name)) recordEvent("audioStop", name);
  for (const auto &name : sending)
    if (!wasSending.contains(name)) recordEvent("audioStart", name);
  const auto &modeNow = m_state.microphoneMode();
  // A shortcut can turn the microphone on or off too; remember what the core reports so a restart keeps it.
  if (host && fresh && modeNow != "unavailable" && !modeNow.isEmpty() && modeNow != previous.microphoneMode())
    rememberMicrophone(modeNow != "off");
  if (modeNow != "unavailable" && (modeNow != previous.microphoneMode() ||
      (modeNow == "fixed" && m_state.microphoneTarget() != previous.microphoneTarget())))
    recordEvent("audioMode/" + modeNow, modeNow == "fixed" ? m_state.microphoneTarget() : QString{});
  for (const auto &device : m_state.devices()) {
    const auto *old = layoutDevice(previous, device.name);
    if (!stateText(device.lockState).isEmpty() && (!old || old->lockState != device.lockState))
      recordEvent("lock/" + device.lockState, device.name);
  }
  if (fresh || !started || !host) m_lastObserved = m_state;
  refreshLayout(!client);
  refreshDevice();
  refreshConnection(client && healthy, client && started);
  refreshShortcuts(host);
  refreshAudio(host);
  if (host && fresh && !m_microphoneRequest.hasExpired() && m_window.m_coreProcess.canControlWorkbench()) {
    m_microphoneRequest = {};
    if (modeNow == "off")
      shareMicrophone();
  }
  refreshPermissions(host);
  refreshSettings(host);
  refreshAdvanced(host);
  refreshReconnect(online.size());
}

// The controller introduces itself over the file channel. Its name and system stay known while it is away.
void ProductView::learnController(bool live, const QString &address)
{
  auto known = Settings::value(kKnownHost).toMap();
  if (const auto name = m_files->controller(); live && !name.isEmpty()) {
    const QVariantMap current{{"address", address}, {"name", name}, {"system", m_files->system(name)}};
    if (current != known) {
      known = current;
      Settings::setValue(kKnownHost, known);
    }
  }
  const bool same = !address.isEmpty() && known.value("address").toString() == address;
  m_connectedHost = same ? known.value("name").toString() : address;
  m_connectedSystem = same ? known.value("system").toString() : QString{};
}

// Offline devices keep showing the system they last reported.
QVariantMap ProductView::deviceSystems()
{
  auto systems = Settings::value(kDeviceSystems).toMap();
  auto updated = systems;
  for (const auto &screen : std::as_const(m_layoutComputers))
    if (const auto system = m_files->system(screen.name()); !screen.isNull() && !system.isEmpty())
      updated.insert(screen.name(), system);
  if (updated != systems)
    Settings::setValue(kDeviceSystems, updated);
  updated.insert(m_window.m_serverConfig.getServerName(), deskskim::peer::systemName());
  return updated;
}

void ProductView::refreshLayout(bool host)
{
  if (!host)
    return;
  m_window.m_serverConfig.ensurePrimary();
  const auto &current = std::as_const(m_window.m_serverConfig).computers();
  const bool external = m_window.m_serverConfig.useExternalConfig();
  if (!m_layoutModel || m_savedComputers != current || m_layoutExternal != external) {
    m_applyLayoutTimer->stop();
    m_layoutExternal = external;
    m_savedComputers = current;
    const auto columns = Settings::value(Settings::Server::GridWidth).toInt();
    m_layoutComputers = external ? current : restoreLayoutDraft(current, columns);
    const auto previous = m_layoutModel;
    m_layoutModel = new ComputerSetupModel(m_layoutComputers, columns,
                                           Settings::value(Settings::Server::GridHeight).toInt());
    m_layoutModel->setParent(m_layoutGrid);
    m_layoutGrid->setModel(m_layoutModel);
    // A drag emits changes both at the drop and after the source cell is cleared.
    connect(m_layoutModel, &ComputerSetupModel::computersChanged, m_applyLayoutTimer, qOverload<>(&QTimer::start));
    connect(m_layoutGrid->selectionModel(), &QItemSelectionModel::currentChanged, this, &ProductView::refreshDevice);
    // A card and its focus ring reach a little outside their cell.
    connect(m_layoutGrid->selectionModel(), &QItemSelectionModel::currentChanged, m_layoutGrid->viewport(),
            qOverload<>(&QWidget::update));
    if (previous)
      previous->deleteLater();
    if (m_layoutComputers != m_savedComputers)
      m_applyLayoutTimer->start();
  }
  m_layoutGrid->viewport()->update();
  const bool changed = m_layoutComputers != m_savedComputers;
  const auto trustPath = m_window.trustedFingerprintDatabase();
  const auto modified = QFileInfo(trustPath).lastModified();
  if (m_trustPath != trustPath || m_trustModified != modified) {
    m_trustPath = trustPath;
    m_trustModified = modified;
    FingerprintDatabase db;
    m_trustedIds.clear();
    if (modified.isValid() && db.read(trustPath))
      for (const auto &fp : db.fingerprints()) m_trustedIds.append(QString::fromLatin1(fp.data.toHex()));
  }
  const auto paired = Settings::value("deskskimProduct/pairedClients").toMap();
  QStringList known, waiting;
  int unidentified = 0;
  for (const auto &id : m_trustedIds) {
    const auto name = paired.value(id).toString();
    if (name.isEmpty()) ++unidentified;
    else {
      known.append(name);
      if (!m_window.m_serverConfig.computerExists(name)) waiting.append(name);
    }
  }
  if (m_pending->property("names").toStringList() != waiting || m_pending->property("unknown").toInt() != unidentified) {
    m_pending->clear();
    m_pending->addItem(tr("待摆放的已配对设备"));
    for (const auto &name : waiting) m_pending->addItem(name, name);
    for (int i = 1; i <= unidentified; ++i)
      m_pending->addItem(tr("已配对设备 %1 · 等待连接以识别名称").arg(i), QString());
    m_pending->setProperty("names", waiting);
    m_pending->setProperty("unknown", unidentified);
  }
  const auto pendingPeer = m_window.m_pendingPeers.value(0).section(u' ', 1);
  m_pairingNotice->findChild<QLabel *>(QStringLiteral("pairingNotice"))->setText(
      pendingPeer.isEmpty() ? tr("有未配对的设备想连接。") : tr("未配对的设备 %1 想连接。").arg(pendingPeer));
  m_pairingNotice->setVisible(!m_window.m_pendingPeers.isEmpty());
  m_pending->setVisible(!waiting.isEmpty() || unidentified);
  m_pending->setEnabled(!external);
  m_layoutGrid->setProperty("running", m_window.m_coreProcess.isStarted());
  m_layoutGrid->setProperty("primary", m_window.m_serverConfig.getServerName());
  m_layoutGrid->setProperty("known", known);
  m_layoutGrid->setProperty("systems", deviceSystems());
  m_editLayout->setEnabled(!external);
  m_layoutGrid->setEnabled(!external);
  if (!changed || external) {
    m_layoutState->setText(external ? tr("由外部配置文件管理") : QString{});
    m_layoutState->setVisible(external);
  }
  // A screen that left the layout needs no warning.
  m_dropped.removeIf([this](const QString &name) { return !m_window.m_serverConfig.computerExists(name); });
  m_offlineNotice->setVisible(!m_dropped.isEmpty());
  if (!m_dropped.isEmpty())
    m_offlineTitle->setText(tr("%1 已断开").arg(m_dropped.join(tr("、"))));
}

void ProductView::refreshConnection(bool connected, bool started)
{
  if (m_window.coreMode() != Mode::Client) {
    m_homeTitle->setText(tr("屏幕位置"));
    m_homeDescription->setText(tr("拖动屏幕，摆成它们在桌上的样子。相邻的边就是鼠标穿过的地方。"));
    return;
  }
  const auto &host = m_connectedHost;
  const bool lost = started && !connected && m_clientState == QStringLiteral("disconnected");
  m_homeTitle->setText(connected ? tr("正在使用 %1 的键鼠").arg(host) : lost ? tr("与 %1 的连接断开了").arg(host) :
                       started ? tr("正在连接 %1").arg(host) : tr("还没有连接主控"));
  m_homeDescription->setText(connected ? tr("把鼠标移过屏幕边缘，就能回到主控。") :
                             started ? tr("正在自动重试。请确认主控已开机，并且正在共享。") :
                             !m_found.isEmpty() ? tr("选一台主控，再核对两台电脑上的配对码。") :
                             m_finder->isSearching() ? tr("等它出现在列表里，或者直接填地址。") :
                                                       tr("再找一次，或者直接填地址。"));
  m_connection->setVisible(connected);
  if (connected)
    static_cast<ConnectionView *>(m_connection)->show(host, m_connectedSystem, m_window.m_serverConfig.getServerName(),
                                                      m_pointerHere);
  m_foundPanel->setVisible(!connected);
  refreshFoundControllers(started);
  m_addressNote->setText(connected ? tr("更换地址后，需要在两台电脑上重新核对配对码。")
                                   : tr("列表里没有时，填主控「添加设备」里显示的地址。"));
  // Some fonts need more than the design has.
  m_address->setFixedWidth(std::max(167, m_address->fontMetrics().horizontalAdvance(m_address->placeholderText()) + 28));
  m_changeAddress->setText(connected ? tr("更换") : tr("连接"));
  m_changeAddress->setEnabled(!m_address->text().trimmed().isEmpty());
  m_permissionsTitle->setText(host.isEmpty() ? tr("主控可以在这台电脑上做什么") : tr("%1 可以在这台电脑上做什么").arg(host));

  const bool extensions = pref::encrypted(Mode::Client) && pref::extensionPermission(Mode::Client);
  const bool clipboard = extensions && Settings::value(Settings::Security::ClipboardChannel).toBool();
  const bool capture = clipboard && pref::capturePermission();
  const auto policy = sharingPolicy();
  const std::array permissions{
    std::pair{clipboard && !capture ? tr("剪贴板，截图未允许") : tr("剪贴板和截图"), clipboard},
    std::pair{tr("接收文件"), extensions && receiveMode(policy) != ReceiveNone},
    std::pair{tr("锁定这台电脑"), extensions && pref::lockPermission()},
    std::pair{tr("切换输入法"), extensions && pref::receiveIme()},
    std::pair{tr("打开网页链接"), extensions && deskskim::peer::receivesLinks(policy)}};
  static_assert(std::tuple_size_v<decltype(permissions)> == std::tuple_size_v<decltype(m_permissions)>);
  for (size_t i = 0; i < permissions.size(); ++i)
    m_permissions[i].show(permissions[i].second, permissions[i].second ? permissions[i].first
                                                                       : tr("%1（未允许）").arg(permissions[i].first));
}

QString ProductView::displayedLayoutDevice() const
{
  const auto selected = m_layoutGrid->currentIndex().data().toString();
  return selected.isEmpty() ? m_state.focus() : selected;
}

void ProductView::Capability::show(bool available, const QString &text)
{
  detail->setText(text);
  const auto color = pref::themeColor(available ? u"live" : u"off");
  if (mark->property("shown").value<QColor>() == color && mark->property("available").toBool() == available)
    return;
  mark->setProperty("shown", color);
  mark->setProperty("available", available);
  mark->setPixmap(pref::glyphPixmap(available ? pref::glyph::yes : pref::glyph::no, color, 16));
}

QString ProductView::lastChange(const QString &device, const QString &type) const
{
  for (auto event = m_events.crbegin(); event != m_events.crend(); ++event) {
    if (event->value("type").toString() != type || event->value("device").toString() != device) continue;
    const auto time = QDateTime::fromMSecsSinceEpoch(event->value("time").toInteger());
    return time.date() == QDate::currentDate() ? time.toString("HH:mm") : time.toString("MM-dd HH:mm");
  }
  return {};
}

void ProductView::refreshDevice()
{
  const auto primary = m_window.m_serverConfig.getServerName();
  auto name = displayedLayoutDevice();
  if (name.isEmpty()) name = primary;
  m_state.select(name);
  const bool self = name == primary;
  const bool running = m_window.m_coreProcess.isStarted();
  const auto *live = layoutDevice(m_state, name);
  const auto device = live ? *live : WorkbenchDevice{};
  m_deviceMenu->setVisible(!self);
  m_sendFiles->setVisible(!self);
  m_sendFiles->setEnabled(device.input);
  m_copyAddress->setVisible(self);
  m_copyAddress->setEnabled(!m_lanAddress.isEmpty());
  m_deviceName->setText(name);

  const auto system = m_layoutGrid->property("systems").toMap().value(name).toString();
  QStringList state;
  if (self) {
    state.append(tr("%1，主控").arg(system));
    if (!m_lanAddress.isEmpty()) state.append(m_lanAddress);
  } else {
    if (!system.isEmpty()) state.append(system);
    const auto time = lastChange(name, device.input ? QStringLiteral("connected") : QStringLiteral("disconnected"));
    if (device.input)
      state.append(time.isEmpty() ? tr("已连接") : time.contains(u' ') ? tr("%1 连接").arg(time) : tr("今天 %1 连接").arg(time));
    else if (!running) state.append(tr("共享已停止"));
    else state.append(time.isEmpty() ? tr("等待连接") : tr("%1 断开，正在重试").arg(time));
  }
  m_deviceSystem->setText(state.size() > 1 ? state.first() : QString{});
  m_deviceSystem->setVisible(state.size() > 1);
  m_deviceState->setText(state.last());
  m_deviceState->setToolTip(self ? QString{} : device.address);

  arrangeCapabilities(self);
  const bool windows = system.startsWith(QStringLiteral("Windows"));
  refreshSoundStick(self ? QString{} : name, device, windows);
  if (self) {
    m_capabilities[Pointer].show(true, tr("来自这台电脑"));
    const bool microphone = microphoneEnabled(m_state.microphoneMode());
    m_capabilities[Microphone].show(microphone, microphone ? tr("跟随键鼠发送") : tr("已关闭"));
    return;
  }
  if (!device.input) {
    for (auto &capability : m_capabilities)
      capability.show(false, tr("连接后可用"));
    return;
  }
  const bool reachable = screenReachable(m_layoutGrid->model(), primary, name);
  m_capabilities[Pointer].show(reachable, reachable ? tr("已连接")
                                                    : tr("旁边没有屏幕，鼠标移不过去。把它拖到另一块屏幕旁边。"));
  // Text always travels with the pointer; the rest needs both computers to allow it.
  const bool local = pref::extensionPermission(Mode::Server);
  const bool localImages = local && Settings::value(Settings::Security::ClipboardChannel).toBool();
  const auto missing = [&](bool allowedHere, const QString &section) {
    return allowedHere ? tr("未允许。在 %1 的「设置 → %2」中开启。").arg(name, section)
                       : tr("本机未允许。在「设置 → 权限」中开启。");
  };
  m_capabilities[Clipboard].show(true, device.clipboard ? tr("文字和图片双向同步") : tr("只同步文字。%1").arg(missing(localImages, tr("权限"))));
  m_capabilities[Screenshot].show(device.capture, device.capture ? tr("截在哪台就存进哪台的剪贴板") : missing(localImages, tr("权限")));
  const bool files = m_files->receivesFiles(name);
  m_capabilities[FileTransfer].show(files, !files ? missing(local, tr("权限")) :
                                    m_files->fileMode(name) == "direct" ? tr("对方直接保存") :
                                    m_files->fileMode(name) == "autoOpen" ? tr("对方保存后打开") : tr("发送后由对方确认"));
  m_capabilities[Microphone].show(device.receivingAudio || device.microphone,
                                  device.audioSuspended ? tr("接收已暂停，检查那台电脑的录音设备。") :
                                  device.receivingAudio || device.microphone ? tr("可以接收") :
                                  local ? tr("未选择虚拟麦克风。在 %1 的「设置 → 声音」中设置。").arg(name) :
                                          tr("本机未共享麦克风。在「设置 → 声音」中打开。"));
  const auto [problem, broken] = returnedText();
  m_capabilities[Sound].show(device.sharesSound && !broken,
                             device.sharesSound && broken ? problem :
                             device.sharesSound && soundStick() == name ? tr("一直在这里播放") :
                             device.playingSound ? tr("正在这里播放") :
                             device.sharesSound ? tr("已开启，鼠标移过去时在这里播放") :
                             !returnedCanPlay() ? tr("这台主控还不能播放") :
                             windows ? tr("还不支持 Windows 被控") :
                             local ? tr("未开启。在 %1 的「设置 → 声音」中开启或查看原因。").arg(name) :
                                     tr("本机未允许播放。在「设置 → 声音」中允许。"));
  m_capabilities[Lock].show(device.lock, device.lock ? tr("随「锁定全部设备」一起锁") : missing(local, tr("权限")));
}

// The name is empty for the controller itself.
void ProductView::refreshSoundStick(const QString &name, const WorkbenchDevice &device, bool windows)
{
  // The list of capabilities already says so on a controller that cannot play anything.
  m_soundStickLine->setVisible(!name.isEmpty() && returnedCanPlay());
  const auto stick = soundStick();
  const bool chosen = !name.isEmpty() && stick == name;
  m_soundStick->setProperty("device", name);
  m_soundStick->setChecked(chosen);
  m_soundStick->setEnabled(Settings::isWritable() && (chosen || device.sharesSound));
  m_soundStickMark->setPixmap(pref::glyphPixmap(chosen ? pref::glyph::playing : pref::glyph::speaker,
                                                pref::themeColor(chosen ? u"accent" : u"soft"), 20));
  const auto [problem, broken] = returnedText();
  const auto state = [&]() -> std::pair<QString, bool> {
    if (!device.input)
      return {chosen ? tr("等待 %1 连接，连上后自动继续播放。").arg(name) : tr("%1 连接后可以打开。").arg(name), false};
    if (!device.sharesSound) {
      if (windows) return {tr("还不支持 Windows 被控。"), chosen};
      if (!pref::extensionPermission(Mode::Server)) return {tr("本机未允许播放。在「设置 → 声音」中允许。"), chosen};
      return {tr("先在 %1 的「设置 → 声音」里打开「在主控播放这台电脑的声音」。").arg(name), chosen};
    }
    if (chosen)
      return broken ? std::pair{problem, true} :
                      std::pair{tr("不管鼠标在哪台电脑，都在这里播放 %1 的声音。%1 自己的扬声器不响。").arg(name), false};
    if (!stick.isEmpty())
      return {tr("现在是 %1。打开后换成 %2，%1 恢复为鼠标移过去时播放。").arg(stick, name), false};
    return {tr("打开后，不管鼠标在哪台电脑，都在这里播放 %1 的声音。现在只在鼠标移过去时播放。").arg(name), false};
  }();
  showState(m_soundStickText, state);
}

void ProductView::applyTheme()
{
  const auto sheet = styleSheetForWindow();
  if (m_window.styleSheet() != sheet) m_window.setStyleSheet(sheet);
  const int settingsTop = kPageTopMargin + m_settingsTitle->sizeHint().height() +
                          kSettingsHeadingGap + m_settingsNavigation->layout()->spacing();
  for (const auto page : {Preferences, Audio, ServerSettings, Diagnostics, Permissions, Scrolling, Automation, Advanced}) {
    auto *layout = static_cast<QScrollArea *>(m_pages->widget(page))->widget()->layout();
    auto margins = layout->contentsMargins();
    margins.setTop(settingsTop);
    layout->setContentsMargins(margins);
  }
  const auto ink = pref::themeColor(u"soft");
  const auto accent = pref::themeColor(u"accent");
  m_navigation[Devices]->setIcon(pref::glyphIcon(pref::glyph::devices, ink, accent, 17, 6));
  m_navigation[Files]->setIcon(pref::glyphIcon(pref::glyph::files, ink, accent, 17, 6));
  m_navigation[Controller]->setIcon(pref::glyphIcon(pref::glyph::keys, ink, accent, 17, 6));
  m_settingsButton->setIcon(pref::glyphIcon(pref::glyph::settings, ink, accent, 17, 6));
  for (auto *item : {m_navigation[Devices], m_navigation[Files], m_navigation[Controller], m_settingsButton})
    item->setIconSize(QSize(17 + 6, 17));
  m_roleIcons[0]->setPixmap(pref::glyphPixmap(pref::glyph::host, accent, 30));
  m_roleIcons[1]->setPixmap(pref::glyphPixmap(pref::glyph::devices, accent, 30));
  m_editLayout->setIcon(pref::glyphIcon(pref::glyph::plus, pref::themeColor(u"accent-ink"), {}, 15, 1));
  m_editLayout->setIconSize(QSize(16, 15));
  refresh();
}

// The full sentences need room; a narrow window keeps the dots and the switch.
void ProductView::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  arrangeWidth();
  refreshBar();
}

// A narrow window keeps only the icons of the side bar and puts the device details below each other.
void ProductView::arrangeWidth()
{
  const bool narrow = width() < 860;
  for (auto *item : {m_navigation[Devices], m_navigation[Files], m_navigation[Controller], m_settingsButton}) {
    const auto title = item->property("title").toString();
    item->setText(narrow ? QString{} : title);
    item->setToolTip(narrow ? title : QString{});
  }
  if (m_narrow == narrow)
    return;
  m_narrow = narrow;
  m_sidebar->setFixedWidth(narrow ? 54 : 172);
  auto margins = m_sidebar->layout()->contentsMargins();
  margins.setLeft(narrow ? 8 : 10);
  margins.setRight(narrow ? 8 : 10);
  m_sidebar->layout()->setContentsMargins(margins);
  for (auto *part : std::as_const(m_wideOnly))
    part->setVisible(!narrow);
  m_navigation[Files]->layout()->setContentsMargins(0, 0, narrow ? 0 : 10, narrow ? 16 : 0);
  m_desk->setFixedHeight(narrow ? 300 : 366);
  m_detailBody->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
  m_detailSummary->setMinimumWidth(narrow ? 0 : 220);
  m_detailSummary->setMaximumWidth(narrow ? QWIDGETSIZE_MAX : 220);
  m_detailRule->setMinimumSize(narrow ? 0 : 1, narrow ? 1 : 0);
  m_detailRule->setMaximumSize(narrow ? QWIDGETSIZE_MAX : 1, narrow ? 1 : QWIDGETSIZE_MAX);
}

void ProductView::refreshBar()
{
  const bool compact = width() < 900;
  const auto &service = m_service->text();
  m_serviceDot->setToolTip(service);
  m_service->setVisible(!compact && !m_serviceDot->isHidden());
  m_microphoneState->setText(compact ? tr("麦克风") : m_microphoneState->toolTip());
}

void ProductView::refreshShortcuts(bool host)
{
  const auto &config = std::as_const(m_window.m_serverConfig);
  const bool editable = host && !config.useExternalConfig();
  for (int i = 0; i < ShortcutCount; ++i) {
    auto &display = m_shortcuts[i];
    const bool file = i == FileShortcut || i == ClientFileShortcut;
    QList<QStringList> bindings;
    if (file) {
      if (const auto shortcut = pref::fileSharingShortcut(); !shortcut.isEmpty())
        bindings.append(keycaps(shortcut[0].keyboardModifiers(), shortcut[0].key()));
    } else if (editable) {
      for (const auto &entry : config.hotkeys())
        for (const auto &action : entry.actions())
          if (action.type() == static_cast<int>(kBindingTypes[i]))
            bindings.append(shortcutKeycaps(entry.keySequence()));
    }
    if (bindings != display.bindings) {
      while (auto *item = display.keys->takeAt(0)) {
        auto *chord = item->widget();
        chord->hide();
        chord->deleteLater();
        delete item;
      }
      for (const auto &binding : bindings) {
        auto *chord = new QWidget(display.status->parentWidget());
        auto *keys = new QHBoxLayout(chord);
        keys->setContentsMargins(0, 0, 0, 0);
        keys->setSpacing(4);
        for (const auto &key : binding) {
          auto *cap = shortText(chord, "keycap");
          cap->setText(key);
          cap->setAlignment(Qt::AlignCenter);
          cap->setFixedHeight(26);
          keys->addWidget(cap);
        }
        display.keys->addWidget(chord, 0, Qt::AlignRight | Qt::AlignVCenter);
      }
      display.bindings = std::move(bindings);
    }
    for (int chord = 0; chord < display.keys->count(); ++chord)
      display.keys->itemAt(chord)->widget()->setVisible(!display.recording);
    display.status->setText(file || editable ? tr("未设置") : !host ? tr("在主控上设置") : tr("由外部配置管理"));
    display.status->setVisible(display.bindings.isEmpty() && !display.recording);
    display.edit->setText(display.recording ? tr("取消") : display.bindings.isEmpty() ? tr("设置") : tr("更改"));
    display.edit->setEnabled((file || editable) && Settings::isWritable());
  }
  refreshLockScope(host);
  m_shortcutRules->setEnabled(editable && Settings::isWritable());
  m_capsLock->setEnabled(host);
  m_capsLock->setChecked(pref::hostGesturesEnabled());
  m_mouseShake->setEnabled(host);
  m_mouseShake->setChecked(pref::mouseShakeReturnEnabled());
}

// One line per device, rebuilt only when the devices change.
void ProductView::refreshLockScope(bool host)
{
  const auto &config = std::as_const(m_window.m_serverConfig);
  QStringList names;
  if (host)
    names.append(config.getServerName());
  for (const auto &screen : config.computers())
    if (host && !screen.isNull() && screen.name() != config.getServerName())
      names.append(screen.name());
  if (names != m_lockNames) {
    m_lockNames = names;
    for (auto *line : m_lockScope->findChildren<QFrame *>(QStringLiteral("settingsLine"), Qt::FindDirectChildrenOnly)) {
      m_lockScope->layout()->removeWidget(line);
      line->hide();
      line->deleteLater();
    }
    m_lockSwitches.clear();
    for (const auto &name : std::as_const(names)) {
      auto *control = settingSwitch(settingsLine(m_lockScope), name, QStringLiteral(" "));
      if (m_lockSwitches.isEmpty())
        control->setObjectName(QStringLiteral("alwaysOn"));
      m_lockSwitches.append(control);
      connect(control, &QCheckBox::clicked, this, [name](bool included) {
        auto excluded = Settings::value(pref::kLockExcluded).toStringList();
        excluded.removeAll(name);
        if (!included)
          excluded.append(name);
        // The core reads the list whenever it locks.
        Settings::setValue(pref::kLockExcluded, excluded);
        Settings::save();
      });
    }
  }
  const auto excluded = Settings::value(pref::kLockExcluded).toStringList();
  for (int i = 0; i < m_lockSwitches.size(); ++i) {
    const auto &name = names.at(i);
    auto *control = m_lockSwitches.at(i);
    const auto *device = layoutDevice(m_state, name);
    const bool denied = i > 0 && device && device->input && !device->lock;
    const auto note = i == 0 ? tr("本机始终包括在内。") :
                      denied ? tr("未允许。在 %1 的「设置 → %2」中开启。").arg(name, tr("权限")) : QString{};
    auto *description = control->parentWidget()->findChild<QLabel *>(QStringLiteral("description"));
    description->setText(note);
    description->setVisible(!note.isEmpty());
    control->setChecked(i == 0 || (!denied && !excluded.contains(name)));
    control->setEnabled(i > 0 && !denied && Settings::isWritable());
  }
}

void ProductView::refreshInputSources()
{
  const QSignalBlocker blocked(m_audioSource);
  m_audioSource->clear();
  m_audioSource->addItem(tr("系统默认通信输入"), QStringLiteral(""));
#ifdef Q_OS_WIN
  for (const auto &source : deskskim::WinCapture::sources())
    m_audioSource->addItem(source.name, source.id);
#endif
  const auto preference = Settings::value(pref::kAudioInput);
  const auto selected = preference.isValid() ? preference.toString() : qEnvironmentVariable("DESKSKIM_AUDIO_INPUT");
  const auto match = m_audioSource->findData(selected);
  if (match < 0 && !selected.isEmpty())
    m_audioSource->addItem(tr("已选来源未连接"), selected);
  m_audioSource->setCurrentIndex(match < 0 ? m_audioSource->count() - 1 : match);
}

void ProductView::refreshAudio(bool host)
{
  const auto &mode = m_state.microphoneMode();
  const bool enabled = microphoneEnabled(mode);
  const bool available = host && m_window.m_coreProcess.canControlWorkbench() && (enabled || mode == "off");
  m_toggleMic->setEnabled(available);
  m_toggleMic->setChecked(enabled);
  const auto &focus = m_state.focus();
  const auto *target = layoutDevice(m_state, mode == "fixed" ? m_state.microphoneTarget() : focus);
  QString sending;
  bool live = false;
  if (!enabled) sending = tr("麦克风已关闭");
  else if (mode == "paused") sending = tr("麦克风已暂停");
  else if (!target || target->primary) sending = tr("麦克风留在本机");
  else {
    live = target->receivingAudio;
    sending = (live ? tr("麦克风发送到 %1") : tr("麦克风未发送到 %1")).arg(target->name);
  }
  setTone(m_microphoneDot, live ? "live" : enabled && target && !target->primary ? "warn" : "");
  m_microphoneState->setToolTip(sending);
  // Only Windows can capture the microphone so far; elsewhere the core reports it as unavailable.
  const bool shown = host && !m_state.devices().isEmpty() && mode != "unavailable";
  m_shareMicrophone->setEnabled(available);
  m_shareMicrophone->setChecked(enabled);
  m_toggleMic->setVisible(shown);
  m_microphoneDot->setVisible(shown);
  m_microphoneState->setVisible(shown);
  refreshBar();
#ifdef Q_OS_WIN
  m_audioSource->setEnabled(host);
#else
  m_audioSource->setEnabled(false);
#endif
  const bool client = m_window.coreMode() == Mode::Client;
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
  if (client && m_pages->currentIndex() == Audio) {
#ifdef Q_OS_MAC
    const bool available = deskskim::blackHoleOutputAvailable();
#elif defined(Q_OS_WIN)
    const bool available = deskskim::virtualCableAvailable();
#else
    const bool available = deskskim::pipeWireToolsAvailable();
#endif
    if (!m_audioOutput->view()->isVisible()) {
      // Nothing arrives while the extension channel is off, whatever an older version saved.
      const auto saved = Settings::value(pref::kAudioOutput);
      const auto id = saved.isValid() ? saved.toString() : qEnvironmentVariable("DESKSKIM_AUDIO_OUTPUT");
      m_audioOutput->setCurrentIndex(pref::extensionPermission(Mode::Client) ? qMax(0, m_audioOutput->findData(id)) : 0);
    }
    const bool selected = !m_audioOutput->currentData().toString().isEmpty();
    m_audioOutput->setEnabled(available && pref::encrypted(Mode::Client) && Settings::isWritable());
#ifdef Q_OS_LINUX
    m_installAudioOutput->setVisible(available && !selected);
    m_installAudioOutput->setEnabled(m_audioOutput->isEnabled());
#else
    m_installAudioOutput->setVisible(!available);
#endif
    m_receiverApp->setVisible(available && selected);
    m_receiverCheck->setVisible(available && selected);
    m_receiverVolume->setVisible(available && selected);
    m_volume->setEnabled(Settings::isWritable());
    if (!m_volume->isSliderDown() && m_volume->value() != pref::audioVolume()) {
      const QSignalBlocker blocked(m_volume);
      m_volume->setValue(pref::audioVolume());
      m_volumeValue->setText(QStringLiteral("%1%").arg(m_volume->value()));
    }
    if (available) {
      m_audioInstallStatus.clear();
      m_audioOutputStatus->setText(!pref::encrypted(Mode::Client) ? tr("需要先恢复加密。") :
#ifdef Q_OS_LINUX
          tr("连接主控后自动创建，主控的麦克风声音会送到这里。"));
#else
          tr("%1 已安装。主控的麦克风声音会送到这里。").arg(virtualMicrophoneLabel));
#endif
    } else {
      m_audioOutputStatus->setText(m_audioInstallStatus.isEmpty()
#ifdef Q_OS_WIN
          ? tr("还没有安装 VB-CABLE。点击安装后，按 Windows 安装器的提示继续。") : m_audioInstallStatus);
#elif defined(Q_OS_LINUX)
          ? tr("未找到 PipeWire 工具。请用 DeskSkim 的 Ubuntu 安装包安装所需依赖。") : m_audioInstallStatus);
#else
          ? tr("还没有安装 BlackHole 2ch。点击安装后，按 macOS 安装器的提示继续。") : m_audioInstallStatus);
#endif
    }
  }
#endif
  refreshReturnAudio();
  const bool receiving = client && receivedLevel() >= 0;
  m_microphoneMeter->setVisible(receiving);
  if (client) {
    m_microphoneState->setToolTip(tr("正在接收麦克风"));
    m_microphoneState->setText(m_microphoneState->toolTip());
    m_microphoneDot->hide();
    m_microphoneState->setVisible(receiving);
    m_receiverState->setText(receiving ? tr("正在收到声音") : tr("还没有收到声音"));
    showReceivedLevel();
  }
  if (receiving != m_audioReceiving) {
    m_audioReceiving = receiving;
    recordEvent(receiving ? "audioReceive" : "audioReceiveStop", Settings::value(Settings::Client::RemoteHost).toString());
  }
}

// The receiver rewrites the activity file about ten times a second with the loudest moment since the last
// write. -1 means nothing has arrived for a while; 0 means the sound arriving is silent.
int ProductView::receivedLevel() const
{
  const auto &core = m_window.m_coreProcess;
  if (m_window.coreMode() != Mode::Client || !core.isStarted() ||
      core.connectionState() != deskflow::core::ConnectionState::Connected)
    return -1;
  QFile pulse(Settings::settingsFile() + ".audio-active");
  const auto age = QFileInfo(pulse).lastModified().msecsTo(QDateTime::currentDateTime());
  if (!pulse.exists() || age < 0 || age >= 2200)
    return -1;
  if (age >= 400 || !pulse.open(QIODevice::ReadOnly))
    return 0;
  return std::clamp(pulse.read(8).trimmed().toInt(), 0, 100);
}

void ProductView::showReceivedLevel()
{
  const auto level = receivedLevel();
  m_receiverMeter->setLevel(level);
  m_microphoneMeter->setLevel(level);
}

void ProductView::previewDiagnostic()
{
  QDialog dialog(this);
  dialog.setWindowTitle(tr("诊断摘要预览"));
  auto *layout = new QVBoxLayout(&dialog);
  const auto summary = QString::fromUtf8(QJsonDocument(m_state.diagnosticSummary()).toJson());
  auto *preview = new QPlainTextEdit(summary + u'\n' + eventText(), &dialog);
  preview->setReadOnly(true);
  layout->addWidget(preview);
  saveButtons(dialog, *layout);
  dialog.resize(440, 360);
  if (dialog.exec() != QDialog::Accepted) return;
  const auto path = QFileDialog::getSaveFileName(this, tr("保存日志"), "DeskSkim-events.txt");
  if (path.isEmpty()) return;
  QSaveFile file(path);
  const auto data = preview->toPlainText().toUtf8();
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
    QMessageBox::warning(this, tr("保存日志"), file.errorString());
}

int ProductView::currentPage() const
{
  return m_pages->currentIndex();
}

void ProductView::restorePage(int page)
{
  if (page >= 0 && page < PageCount && !m_navigation[page]->isHidden()) selectPage(static_cast<Page>(page));
}

void ProductView::addScreen(const QString &name)
{
  if (name.isEmpty() || m_window.coreMode() != Mode::Server || m_window.m_serverConfig.useExternalConfig() ||
      m_window.m_serverConfig.isFull() || m_window.m_serverConfig.computerExists(name)) return;
  if (std::any_of(m_layoutComputers.cbegin(), m_layoutComputers.cend(), [&](const Computer &screen) {
        return !screen.isNull() && screen.name().compare(name, Qt::CaseInsensitive) == 0;
      })) return;
  m_layoutComputers.addComputerByPriority(Computer(name));
  applyLayout();
  m_layoutGrid->viewport()->update();
  refresh();
}

void ProductView::updateAddress()
{
  QStringList candidates;
  QStringList labels;
  for (const auto &iface : QNetworkInterface::allInterfaces()) {
    if (!(iface.flags() & QNetworkInterface::IsRunning) ||
        (iface.type() != QNetworkInterface::Ethernet && iface.type() != QNetworkInterface::Wifi) ||
        deskflow::gui::NetworkMonitor::isVirtualInterface(iface.humanReadableName()))
      continue;
    for (const auto &entry : iface.addressEntries())
      if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.ip().isLinkLocal() && !entry.ip().isLoopback()) {
        candidates.append(entry.ip().toString());
        labels.append((iface.type() == QNetworkInterface::Wifi ? tr("Wi-Fi %1") : tr("以太网 %1")).arg(candidates.last()));
      }
  }
  const auto bound = Settings::value(Settings::Core::Interface).toString();
  const auto saved = Settings::value("deskskimProduct/preferredAddress").toString();
  const auto chosen = bound.isEmpty() ? saved : bound;
  if (!chosen.isEmpty() && !candidates.contains(chosen))
    labels.append(tr("%1（当前不可用）").arg(chosen));
  if (!m_network->view()->isVisible()) {
    if (m_network->count() == 0 || m_network->property("addresses").toStringList() != labels) {
      m_network->clear();
      m_network->addItem(tr("自动"), "");
      for (qsizetype i = 0; i < labels.size(); ++i)
        m_network->addItem(labels.at(i), i < candidates.size() ? candidates.at(i) : chosen);
      m_network->setProperty("addresses", labels);
    }
    m_network->setCurrentIndex(qMax(0, m_network->findData(chosen)));
  }
  if (candidates.contains(bound)) m_lanAddress = bound;
  else if (candidates.contains(saved)) m_lanAddress = saved;
  else {
    const auto preferred = deskflow::gui::NetworkMonitor::validAddresses();
    m_lanAddress.clear();
    for (const auto &ip : preferred)
      if (candidates.contains(ip)) { m_lanAddress = ip; break; }
  }
  m_layoutGrid->setProperty("localAddress", m_lanAddress);
}

void ProductView::recordEvent(const QString &type, const QString &device, const QString &other)
{
  if (type == "paired" && m_addDialog)
    m_addDialog->accept();
  const auto now = QDateTime::currentDateTimeUtc();
  m_events.append({{"time", now.toMSecsSinceEpoch()}, {"type", type}, {"device", device}, {"other", other}});
  const auto cutoff = now.addDays(-14).toMSecsSinceEpoch();
  while (m_events.size() > 500 || m_events.front().value("time").toInteger() < cutoff)
    m_events.removeFirst();
  QJsonArray data;
  for (const auto &event : m_events) data.append(event);
  QSettings(m_eventProfile, QSettings::IniFormat).setValue("events", QJsonDocument(data).toJson(QJsonDocument::Compact));
  if (m_pages->currentIndex() == Diagnostics) renderEvents();
}

QString ProductView::eventDescription(const QJsonObject &event, const QHash<QString, QString> &aliases, bool redact) const
{
  const auto type = event.value("type").toString();
  const auto name = [&](const char *key) {
    const auto value = event.value(key).toString();
    return aliases.value(value, value);
  };
  const auto device = name("device");
  QString message;
  if (type == "connected") message = tr("%1 已连接").arg(device);
  else if (type == "disconnected") message = tr("%1 已断开").arg(device);
  else if (type == "focus") message = tr("正在控制 %1").arg(device);
  else if (type == "audioStart") message = tr("麦克风正在发送到 %1").arg(device);
  else if (type == "audioReceive") message = tr("正在接收来自 %1 的麦克风").arg(device);
  else if (type == "audioReceiveStop") message = tr("麦克风接收已停止");
  else if (type == "audioStop") message = tr("已停止向 %1 发送音频").arg(device);
  else if (type == "paused" || type == "audioMode/paused") message = tr("麦克风已暂停发送");
  else if (type == "audioMode/follow") message = tr("麦克风跟随控制焦点");
  else if (type == "audioMode/fixed") message = device.isEmpty() ? tr("麦克风已固定目标") : tr("麦克风已固定到 %1").arg(device);
  else if (type == "audioMode/off") message = tr("麦克风共享已关闭");
  else if (type == "soundStick/on") message = tr("%1 已开启 Sound Stick").arg(device);
  else if (type == "soundStick/off") message = tr("%1 已关闭 Sound Stick").arg(device);
  else if (type == "paired") message = device.isEmpty() ? tr("已批准配对") : tr("已与 %1 配对").arg(device);
  else if (type == "revoked") message = device.isEmpty() ? tr("已撤销配对") : tr("已撤销 %1 的配对").arg(device);
  else if (type == "layout") message = tr("布局已保存");
  else if (type == "permissions") message = tr("权限已更新");
  else if (type.startsWith("lock/")) message = tr("锁屏 · %1 · %2").arg(device, stateText(type.mid(5)));
  else if (type == "file" || type == "link") {
    const auto result = event.value("status").toString();
    const auto peer = device.isEmpty() ? tr("未知设备") : device;
    const bool incoming = event.value("direction").toString() == "in";
    QString status;
    if (result == "requested") status = tr("已请求");
    else if (result == "opened") status = tr("已请求打开浏览器");
    else if (result == "unavailable") status = tr("未授权或不可用");
    else if (result == "refused") status = tr("已拒绝");
    else if (result == "timeout") status = tr("超时");
    else if (result == "busy") status = tr("有操作正在进行");
    else if (result == "failed") status = tr("失败");
    else status = result;
    if (type == "file") {
      message = incoming ? tr("从 %1 接收文件").arg(peer) : tr("向 %1 发送文件").arg(peer);
      const auto filename = event.value("name").toString();
      if (!redact && !filename.isEmpty()) message += QStringLiteral(" · ") + filename;
    } else {
      message = incoming ? tr("从 %1 接收打开链接请求").arg(peer) : tr("请求在 %1 打开链接").arg(peer);
    }
    message += QStringLiteral(" · ") + status;
  }
  else return {};
  if (type == "focus" && !name("other").isEmpty()) message = tr("控制从 %1 移到 %2").arg(name("other"), device);
  return message;
}

// The exported summary always covers every device.
QString ProductView::eventText() const
{
  QStringList lines;
  for (const auto &[time, message] : eventLines(true))
    lines.append(time.toString("yyyy-MM-dd HH:mm:ss") + QStringLiteral("  ") + message);
  return lines.join(u'\n');
}

QList<std::pair<QDateTime, QString>> ProductView::eventLines(bool redact) const
{
  const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-14).toMSecsSinceEpoch();
  auto events = m_events;
  const QDir root(pref::peerDataDirectory());
  for (const auto *folder : {"history", "activity"}) {
    const bool transferHistory = QLatin1String(folder) == "history";
    for (const auto &entry : QDir(root.filePath(QLatin1String(folder))).entryInfoList({"*.json"}, QDir::Files)) {
      if (entry.lastModified().toMSecsSinceEpoch() < cutoff) continue;
      auto event = deskskim::peer::readObject(entry.absoluteFilePath());
      if (event.value("time").toInteger() < cutoff) continue;
      if (transferHistory) event.insert("type", "file");
      event.insert("device", event.value("peer"));
      events.append(std::move(event));
    }
  }
  std::stable_sort(events.begin(), events.end(), [](const auto &first, const auto &second) {
    return first.value("time").toInteger() < second.value("time").toInteger();
  });
  QHash<QString, QString> aliases;
  if (redact) {
    for (const auto &event : events)
      for (const auto *field : {"device", "other"}) {
        const auto name = event.value(field).toString();
        if (!name.isEmpty() && !aliases.contains(name))
          aliases.insert(name, tr("设备 %1").arg(aliases.size() + 1));
      }
  }
  QList<std::pair<QDateTime, QString>> lines;
  for (auto it = events.crbegin(); it != events.crend() && lines.size() < 500; ++it) {
    const auto time = it->value("time").toInteger();
    if (time < cutoff) break;
    if (!redact && !m_eventDevice.isEmpty() && it->value("device").toString() != m_eventDevice &&
        it->value("other").toString() != m_eventDevice) continue;
    const auto description = eventDescription(*it, aliases, redact);
    if (!description.isEmpty()) lines.append({QDateTime::fromMSecsSinceEpoch(time), description});
  }
  return lines;
}

void ProductView::renderEvents()
{
  m_eventFilter->setVisible(!m_eventDevice.isEmpty());
  m_eventFilterText->setText(tr("只显示 %1 的记录。").arg(m_eventDevice));
  const auto lines = eventLines(false);
  m_noEvents->setVisible(lines.isEmpty());
  m_eventsView->setVisible(!lines.isEmpty());
  if (lines == m_shownEvents && m_shownEventDay == QDate::currentDate())
    return;
  m_shownEvents = lines;
  m_shownEventDay = QDate::currentDate();
  m_eventsView->setRowCount(int(lines.size()));
  for (int row = 0; row < lines.size(); ++row) {
    const auto &[time, message] = lines.at(row);
    auto *when = new QTableWidgetItem(time.date() == m_shownEventDay ? time.toString("HH:mm:ss") : time.toString("MM-dd HH:mm"));
    when->setForeground(pref::themeColor(u"soft"));
    when->setToolTip(time.toString("yyyy-MM-dd HH:mm:ss"));
    auto *what = new QTableWidgetItem(message);
    what->setToolTip(message);
    m_eventsView->setItem(row, 0, when);
    m_eventsView->setItem(row, 1, what);
  }
  // The last line has no rule below it, the card ends there.
  m_eventsView->setFixedHeight(qMin(int(lines.size()), kVisibleEvents) * kEventHeight - 1);
  m_eventsView->setVerticalScrollBarPolicy(lines.size() > kVisibleEvents ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
  const bool dated = std::ranges::any_of(lines, [this](const auto &line) { return line.first.date() != m_shownEventDay; });
  m_eventsView->setColumnWidth(0, dated ? 118 : 88);
}
