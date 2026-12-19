// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "WorkbenchDialog.h"

#include "gui/widgets/KeySequenceWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

WorkbenchDialog::WorkbenchDialog(QWidget *parent) : QDialog(parent)
{
  setWindowTitle(tr("设备工作台"));
  auto *layout = new QVBoxLayout(this);
  auto *devices = new QGroupBox(tr("设备状态"), this);
  auto *detail = new QFormLayout(devices);
  m_focus = new QLabel(devices);
  m_focus->setTextFormat(Qt::PlainText);
  detail->addRow(tr("当前控制"), m_focus);
  m_devices = new QComboBox(devices);
  detail->addRow(tr("查看设备(&D)"), m_devices);
  for (const auto &label : {tr("键鼠"), tr("图片剪贴板"), tr("区域截图"), tr("麦克风"),
                           tr("中英文切换"), tr("右 Ctrl 语音"), tr("一键锁屏"), tr("最近锁屏回执")}) {
    auto *value = new QLabel(devices);
    value->setWordWrap(true);
    m_deviceStatus.append(value);
    detail->addRow(label, value);
  }
  m_microphoneMode = new QLabel(devices);
  detail->addRow(tr("麦克风模式"), m_microphoneMode);
  m_audioControl = new QComboBox(devices);
  m_audioControl->addItem(tr("调整麦克风…"), QString{});
  m_audioControl->addItem(tr("跟随焦点"), QStringLiteral("follow"));
  m_audioControl->addItem(tr("固定在当前焦点"), QStringLiteral("fixed"));
  m_audioControl->addItem(tr("暂停发送"), QStringLiteral("pause"));
  m_audioControl->addItem(tr("停止发送"), QStringLiteral("off"));
  detail->addRow(tr("麦克风操作(&M)"), m_audioControl);
  m_returnPrimary = new QPushButton(tr("返回主控(&H)"), devices);
  detail->addRow(m_returnPrimary);
  layout->addWidget(devices);

  auto *shortcuts = new QGroupBox(tr("快捷键"), this);
  auto *bindings = new QFormLayout(shortcuts);
  m_shortcuts = new QComboBox(shortcuts);
  m_shortcuts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_shortcuts->setMinimumContentsLength(14);
  bindings->addRow(tr("查看绑定(&K)"), m_shortcuts);
  m_action = new QLabel(shortcuts);
  m_action->setTextFormat(Qt::PlainText);
  m_action->setWordWrap(true);
  bindings->addRow(tr("动作"), m_action);
  m_trialKey = new KeySequenceWidget(shortcuts);
  m_trialKey->setFocusPolicy(Qt::StrongFocus);
  m_trialKey->setKeyPrefix(QString{});
  m_trialKey->setKeyPostfix(QString{});
  m_trialKey->setObjectName(QStringLiteral("workbenchShortcutProbe"));
  m_trialKey->setAccessibleName(tr("记录试按键"));
  bindings->addRow(tr("试按(&T)"), m_trialKey);
  m_testResult = new QLabel(shortcuts);
  m_testResult->setTextFormat(Qt::PlainText);
  m_testResult->setWordWrap(true);
  bindings->addRow(m_testResult);
  auto *change = new QDialogButtonBox(shortcuts);
  m_edit = change->addButton(tr("编辑(&E)…"), QDialogButtonBox::ActionRole);
  m_restore = change->addButton(tr("撤销上次快捷键修改(&U)"), QDialogButtonBox::ActionRole);
  bindings->addRow(change);
  layout->addWidget(shortcuts);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  auto *preview = buttons->addButton(tr("预览脱敏诊断(&P)…"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
  connect(preview, &QPushButton::clicked, this, &WorkbenchDialog::previewDiagnostic);
  connect(m_edit, &QPushButton::clicked, this, &WorkbenchDialog::editShortcuts);
  connect(m_restore, &QPushButton::clicked, this, &WorkbenchDialog::restoreShortcuts);
  connect(m_returnPrimary, &QPushButton::clicked, this, [this] { Q_EMIT controlRequested("returnPrimary"); });
  connect(m_audioControl, &QComboBox::activated, this, [this](int index) {
    if (index > 0)
      Q_EMIT controlRequested(m_audioControl->itemData(index).toString());
    m_audioControl->setCurrentIndex(0);
  });
  connect(m_devices, &QComboBox::currentIndexChanged, this, [this] {
    if (m_state.select(m_devices->currentData().toString()))
      refreshDevice();
  });
  connect(m_shortcuts, &QComboBox::currentIndexChanged, this, [this] {
    m_trialKey->setKeySequence({});
    refreshShortcutTest();
  });
  connect(m_trialKey, &KeySequenceWidget::keySequenceChanged, this, &WorkbenchDialog::refreshShortcutTest);
  setShortcuts({}, false, false);
  updateSnapshot({});
  setControlsEnabled(false);
}

void WorkbenchDialog::setControlsEnabled(bool available)
{
  m_returnPrimary->setEnabled(available && !m_state.devices().isEmpty());
  m_audioControl->setEnabled(available && m_state.microphoneMode() != "unavailable");
}

void WorkbenchDialog::updateSnapshot(const QJsonObject &snapshot)
{
  if (snapshot.isEmpty())
    m_state = {};
  else if (!m_state.update(snapshot))
    return;
  QStringList names;
  for (const auto &device : m_state.devices())
    names.append(device.name);
  QStringList previous;
  for (int i = 0; i < m_devices->count(); ++i)
    previous.append(m_devices->itemData(i).toString());
  if (previous != names) {
    const QSignalBlocker blocked(m_devices);
    m_devices->clear();
    for (const auto &device : m_state.devices())
      m_devices->addItem(device.primary ? tr("%1（主控）").arg(device.name) : device.name, device.name);
    m_devices->setCurrentIndex(m_devices->findData(m_state.selection()));
  }
  m_devices->setEnabled(!names.isEmpty());
  refreshDevice();
}

void WorkbenchDialog::refreshDevice()
{
  m_focus->setText(m_state.focus().isEmpty() ? tr("等待主控状态") : m_state.focus());
  const auto &mode = m_state.microphoneMode();
  const QHash<QString, QString> modes{{"follow", tr("跟随焦点")}, {"fixed", tr("固定目标")},
                                     {"paused", tr("暂停发送")}, {"off", tr("已关闭")}};
  m_microphoneMode->setText(modes.value(mode, tr("来源不可用")));
  const auto &devices = m_state.devices();
  const auto item = std::find_if(devices.begin(), devices.end(), [this](const auto &device) {
    return device.name == m_state.selection();
  });
  if (item == devices.end()) {
    for (auto *value : m_deviceStatus)
      value->setText(tr("未知"));
    return;
  }
  const auto ready = [this](bool available) { return available ? tr("可用") : tr("不可用"); };
  const auto &device = *item;
  m_deviceStatus[0]->setText(device.input ? tr("已连接") : tr("离线"));
  m_deviceStatus[1]->setText(device.clipboard ? tr("连接可用") : tr("不可用，检查图片剪贴板及扩展授权"));
  m_deviceStatus[2]->setText(ready(device.capture));
  QString audio = ready(device.microphone);
  if (device.receivingAudio)
    audio = tr("正在向此设备发送");
  else if (device.audioSuspended)
    audio = tr("接收已暂停，检查目标录音源");
  else if (!device.microphone && !device.primary)
    audio = tr("未建立音频流，检查扩展授权及虚拟录音设备");
  m_deviceStatus[3]->setText(audio);
  m_deviceStatus[4]->setText(ready(device.ime));
  m_deviceStatus[5]->setText(ready(device.voice));
  m_deviceStatus[6]->setText(ready(device.lock));
  const QHash<QString, QString> locks{{"locked", tr("已锁定")}, {"requested", tr("已请求")},
                                     {"offline", tr("离线")}, {"unavailable", tr("不可用")},
                                     {"failed", tr("失败")}, {"unconfirmed", tr("未确认")}};
  m_deviceStatus[7]->setText(locks.value(device.lockState, tr("未知")));
}

void WorkbenchDialog::setShortcuts(const HotkeyList &hotkeys, bool editable, bool restorable)
{
  m_edit->setEnabled(editable);
  m_restore->setEnabled(editable && restorable);
  if (m_hotkeys == hotkeys && m_shortcuts->count())
    return;
  const auto previous = m_shortcuts->currentText();
  m_hotkeys = hotkeys;
  const QSignalBlocker blocked(m_shortcuts);
  m_shortcuts->clear();
  for (const auto &hotkey : hotkeys)
    m_shortcuts->addItem(hotkey.text());
  m_shortcuts->addItem(tr("CapsLock（单按）"));
  m_shortcuts->addItem(tr("右 Ctrl（按住说话）"));
  const int match = m_shortcuts->findText(previous);
  m_shortcuts->setCurrentIndex(match >= 0 ? match : 0);
  m_trialKey->setKeySequence({});
  refreshShortcutTest();
}

void WorkbenchDialog::refreshShortcutTest()
{
  const auto index = m_shortcuts->currentIndex();
  const bool binding = index >= 0 && index < m_hotkeys.size();
  m_trialKey->setEnabled(binding);
  if (!binding) {
    m_action->setText(index == m_hotkeys.size() ? tr("在焦点设备切换中英文")
                                               : tr("在焦点设备启动或结束豆包语音"));
    m_testResult->setText(tr("在焦点设备的文本窗口试按，设备状态会显示手势是否可用。"));
    return;
  }
  const auto &hotkey = m_hotkeys.at(index);
  QStringList actions;
  for (const auto &action : hotkey.actions())
    actions.append(action.text());
  m_action->setText(actions.isEmpty() ? tr("未设置动作") : actions.join(QStringLiteral(" · ")));
  const auto &pressed = m_trialKey->keySequence();
  if (!pressed.valid()) {
    m_trialKey->setText(tr("记录组合键"));
    m_testResult->setText(tr("点击试按后输入组合键。"));
  } else if (pressed.sameTrigger(hotkey.keySequence()))
    m_testResult->setText(tr("试按与当前绑定一致。"));
  else
    m_testResult->setText(tr("录到 %1，与当前绑定不同。").arg(pressed.toString()));
}

void WorkbenchDialog::previewDiagnostic()
{
  QDialog preview(this);
  preview.setWindowTitle(tr("脱敏诊断预览"));
  auto *layout = new QVBoxLayout(&preview);
  const auto json = QJsonDocument(m_state.diagnosticSummary()).toJson();
  auto *document = new QPlainTextEdit(QString::fromUtf8(json), &preview);
  document->setReadOnly(true);
  document->setAccessibleName(tr("脱敏诊断内容"));
  layout->addWidget(document);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &preview);
  auto *copy = buttons->addButton(tr("复制摘要(&C)"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);
  connect(copy, &QPushButton::clicked, &preview, [document] {
    QApplication::clipboard()->setText(document->toPlainText());
  });
  connect(buttons, &QDialogButtonBox::rejected, &preview, &QDialog::reject);
  preview.resize(460, 400);
  preview.exec();
}
