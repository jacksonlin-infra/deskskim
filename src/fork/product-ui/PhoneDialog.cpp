// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "PhoneDialog.h"

#include "FileWidgets.h"
#include "PeerPanel.h"
#include "phone_protocol.h"

#include <QClipboard>
#include <QComboBox>
#include <QFontMetrics>
#include <QScrollArea>
#include <QTimer>

namespace pref = deskskim::product;
using pref::text;

namespace {
constexpr int kCodeSize = 222;
constexpr int kCodeMargin = 4; // modules
constexpr int kListHeight = 171;
constexpr int kNoteTime = 8000;

// A quiet button that opens and closes the part below it.
class FoldButton final : public QPushButton
{
public:
  FoldButton(const QString &title, QWidget *parent) : QPushButton(title, parent)
  {
    setObjectName(QStringLiteral("link"));
    setFlat(true);
    setCheckable(true);
    setAutoDefault(false);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  }

  QSize sizeHint() const override
  {
    const auto size = QPushButton::sizeHint();
    return {fontMetrics().horizontalAdvance(text()) + 2 + gap + arrow, qMax(size.height(), 24)};
  }

protected:
  void paintEvent(QPaintEvent *event) override
  {
    QPushButton::paintEvent(event);
    const auto shape = isChecked() ? pref::glyph::unfold : pref::glyph::fold;
    QPainter(this).drawPixmap(width() - arrow - 1, (height() - arrow) / 2,
                              pref::glyphPixmap(shape, pref::themeColor(u"accent"), arrow, devicePixelRatio()));
  }

private:
  static constexpr int arrow = 14;
  static constexpr int gap = 8;
};
} // namespace

PhoneCodeView::PhoneCodeView(QWidget *parent) : QWidget(parent)
{
  setFixedSize(kCodeSize, kCodeSize);
}

void PhoneCodeView::setRows(const QStringList &rows)
{
  if (rows == m_rows)
    return;
  m_rows = rows;
  update();
}

void PhoneCodeView::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(pref::themeColor(u"line-strong"), 1));
  painter.setBrush(Qt::white);
  painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 9, 9);
  if (m_rows.isEmpty())
    return;
  // Whole device pixels keep the edges sharp.
  const auto scale = devicePixelRatioF();
  const auto count = int(m_rows.size());
  const auto module = qMax(1, int(kCodeSize * scale) / (count + 2 * kCodeMargin));
  const auto start = (int(kCodeSize * scale) - module * count) / 2;
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.scale(1 / scale, 1 / scale);
  for (int y = 0; y < count; ++y)
    for (int x = 0; x < m_rows.at(y).size(); ++x)
      if (m_rows.at(y).at(x) == u'1')
        painter.fillRect(start + x * module, start + y * module, module, module, Qt::black);
}

PhoneRows::PhoneRows(PhoneSession &session, QVBoxLayout *layout, bool finished)
    : QObject(layout), m_session(session), m_layout(layout), m_first(layout->count()), m_finished(finished)
{
}

void PhoneRows::refresh(int above)
{
  using Item = PhoneSession::Item;
  QSet<QString> shown;
  int index = 0;
  // Until a phone is connected, the QR window says what will be waiting.
  for (const auto &item : m_session.linked() ? m_session.items() : QList<Item>{}) {
    if (!m_finished && (item.stage == Item::Finished || item.stage == Item::Failed))
      continue;
    shown.insert(item.key);
    auto &row = m_rows[item.key];
    if (!row.widget) {
      row.widget = new TransferRow(m_layout->parentWidget());
      row.widget->progress()->setFixedWidth(m_finished ? 84 : 190);
      row.widget->progress()->setAccessibleName(PhoneDialog::tr("文件传输进度"));
      const auto add = [&](const QString &title, auto action) {
        auto *button = new QPushButton(title, row.widget);
        button->setAutoDefault(false);
        row.widget->actions()->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, key = item.key, action] { (m_session.*action)(key); });
        return button;
      };
      row.again = add(PhoneDialog::tr("重新添加"), &PhoneSession::addAgain);
      row.again->setAccessibleName(PhoneDialog::tr("重新添加 %1").arg(item.name));
      row.cancel = add(PhoneDialog::tr("取消"), &PhoneSession::cancel);
      row.cancel->setAccessibleName(PhoneDialog::tr("取消 %1").arg(item.name));
    }
    row.widget->setFile(item.name, PhoneSession::describe(item, m_session.phone()));
    row.widget->setProgress(item.stage == Item::Running,
                            item.total > 0 ? int(qBound(0., double(item.bytes) / double(item.total), 1.) * 1000) : 0);
    row.again->setVisible(item.stage == Item::Changed);
    row.cancel->setVisible(item.stage != Item::Finished && item.stage != Item::Failed);
    row.widget->setDivided(above + index > 0);
    if (m_layout->indexOf(row.widget) != m_first + index)
      m_layout->insertWidget(m_first + index, row.widget);
    row.widget->show();
    ++index;
  }
  m_rows.removeIf([&](QHash<QString, Row>::iterator entry) {
    if (shown.contains(entry.key()))
      return false;
    m_layout->removeWidget(entry.value().widget);
    entry.value().widget->hide();
    entry.value().widget->deleteLater();
    return true;
  });
}

PhoneDialog::PhoneDialog(PeerPanel &panel, PhoneSession &session)
    : Sheet(&panel, tr("用手机扫码传文件")), m_panel(panel), m_session(session)
{
  setObjectName(QStringLiteral("phoneDialog"));
  setAttribute(Qt::WA_DeleteOnClose);
  setModal(true);
  m_wanted = new FileNameLabel({}, this, "wanted");
  titles->addWidget(m_wanted);
  m_saved = text({}, this, "description");
  titles->addWidget(m_saved);
  buildCode();
  buildLinked(panel);
  m_advice = text({}, this);
  body->addWidget(m_advice);
  m_note = text({}, this, "description");
  m_note->setProperty("tone", "warn");
  m_note->hide();
  body->addWidget(m_note);
  m_noteTimer = new QTimer(this);
  m_noteTimer->setSingleShot(true);
  connect(m_noteTimer, &QTimer::timeout, m_note, &QWidget::hide);

  m_safety = text({}, this, "description");
  answers->insertWidget(0, m_safety, 1);
  m_disconnect = answer(tr("断开"));
  connect(m_disconnect, &QPushButton::clicked, &m_session, &PhoneSession::disconnectPhone);
  m_close = answer(tr("关闭"));
  connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
  m_again = answer(tr("重新显示二维码"), true);
  connect(m_again, &QPushButton::clicked, &m_session, [this] { m_session.begin(); });

  connect(&m_session, &PhoneSession::changed, this, &PhoneDialog::refresh);
  connect(&m_session, &PhoneSession::notice, this, [this](const QString &message) { showNote(message); });
  connect(this, &QDialog::finished, &m_session, &PhoneSession::closeWindow);
  refresh();
  // No button looks chosen before the user presses Tab.
  setFocusPolicy(Qt::ClickFocus);
  setFocus();
}

QFrame *PhoneDialog::list(const QStringList &lines)
{
  auto *box = new QFrame(this);
  box->setObjectName(QStringLiteral("addressBox"));
  auto *rows = new QVBoxLayout(box);
  rows->setContentsMargins(14, 12, 14, 12);
  rows->setSpacing(6);
  for (const auto &line : lines) {
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    row->addWidget(text(QStringLiteral("•"), box), 0, Qt::AlignTop);
    row->addWidget(text(line, box), 1);
    rows->addLayout(row);
  }
  return box;
}

void PhoneDialog::buildCode()
{
  m_code = new QWidget(this);
  auto *page = new QVBoxLayout(m_code);
  page->setContentsMargins(0, 0, 0, 0);
  page->setSpacing(14);

  auto *scan = new QHBoxLayout;
  scan->setSpacing(20);
  m_view = new PhoneCodeView(m_code);
  m_view->setAccessibleName(tr("二维码"));
  scan->addWidget(m_view, 0, Qt::AlignTop);
  auto *hints = new QVBoxLayout;
  hints->setSpacing(8);
  hints->addWidget(text(tr("手机和电脑连同一个 Wi-Fi，用相机扫一扫"), m_code, "sectionTitle"));
  auto *rules = new QVBoxLayout;
  rules->setSpacing(1);
  rules->addWidget(text(tr("只给第一台扫码的手机用。"), m_code, "description"));
  rules->addWidget(text(tr("关掉窗口，二维码就失效。"), m_code, "description"));
  hints->addLayout(rules);
  m_warning = text(tr("手机会先提示连接不安全，照下面的步骤继续。"), m_code);
  hints->addWidget(m_warning);
  hints->addStretch();
  auto *status = new QHBoxLayout;
  status->setSpacing(7);
  auto *dot = new QLabel(m_code);
  dot->setObjectName(QStringLiteral("dot"));
  dot->setFixedSize(8, 8);
  status->addWidget(dot);
  m_waiting = text({}, m_code, "pill");
  status->addWidget(m_waiting, 1);
  hints->addLayout(status);
  scan->addLayout(hints, 1);
  page->addLayout(scan);

  auto *box = new QFrame(m_code);
  box->setObjectName(QStringLiteral("addressBox"));
  auto *typed = new QVBoxLayout(box);
  typed->setContentsMargins(14, 12, 14, 12);
  typed->setSpacing(2);
  typed->addWidget(text(tr("也可以在手机浏览器里输入"), box, "description"));
  m_address = text({}, box, "address");
  m_address->setTextInteractionFlags(Qt::TextSelectableByMouse);
  typed->addWidget(m_address);
  auto *address = new QVBoxLayout;
  address->setSpacing(6);
  address->addWidget(box);

  // The words on the buttons of the phone's warning page. Keep them here only, browsers change them.
  m_steps = list({tr("iPhone：点「显示详细信息」，再点「访问此网站」。"), tr("安卓：点「高级」，再点「继续前往」。")});
  address->addWidget(m_steps);
  page->addLayout(address);

  m_networkRow = new QWidget(m_code);
  auto *choice = new QHBoxLayout(m_networkRow);
  choice->setContentsMargins(0, 0, 0, 0);
  choice->setSpacing(12);
  const auto question = tr("手机连的是哪个网络");
  choice->addWidget(text(question, m_networkRow), 1);
  m_network = new QComboBox(m_networkRow);
  m_network->setAccessibleName(question);
  m_network->setFixedWidth(220);
  choice->addWidget(m_network);
  page->addWidget(m_networkRow);
  connect(m_network, &QComboBox::activated, this, [this](int index) {
    m_session.selectNetwork(m_network->itemData(index).toString());
  });

  auto *trouble = new QVBoxLayout;
  trouble->setSpacing(6);
  auto *fold = new FoldButton(tr("手机打不开？"), m_code);
  trouble->addWidget(fold);
  QStringList advice{tr("换到同一个 Wi-Fi，不要用访客网络。"), tr("手机先关掉 VPN。"), tr("用系统相机扫，不要用微信。")};
#ifdef Q_OS_WIN
  // The installer allows phones on private networks only.
  advice.append(tr("如果 Windows 把这个网络当作「公用网络」，防火墙会拦住手机。信得过这个网络的话，打开 Windows 的「设置 → 网络和 Internet」，把它的「网络配置文件类型」改成「专用网络」。"));
#endif
  m_help = list(advice);
  m_firewall = new QFrame(m_help);
  m_firewall->setObjectName(QStringLiteral("plain"));
  auto *firewall = new QVBoxLayout(m_firewall);
  firewall->setContentsMargins(0, 0, 0, 0);
  firewall->setSpacing(6);
  auto *reason = new QHBoxLayout;
  reason->setSpacing(8);
  reason->addWidget(text(QStringLiteral("•"), m_firewall), 0, Qt::AlignTop);
  reason->addWidget(text(tr("这台电脑开着 ufw 防火墙。在终端运行下面这行，手机才连得上："), m_firewall), 1);
  firewall->addLayout(reason);
  auto *command = new QHBoxLayout;
  command->setSpacing(8);
  m_firewallCommand = text({}, m_firewall, "itemTitle");
  m_firewallCommand->setTextInteractionFlags(Qt::TextSelectableByMouse);
  command->addWidget(m_firewallCommand, 1);
  auto *copy = new QPushButton(tr("复制"), m_firewall);
  copy->setAutoDefault(false);
  copy->setAccessibleName(tr("复制命令"));
  connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_firewallCommand->text()); });
  command->addWidget(copy);
  firewall->addLayout(command);
  static_cast<QVBoxLayout *>(m_help->layout())->addWidget(m_firewall);
  m_help->hide();
  trouble->addWidget(m_help);
  page->addLayout(trouble);
  connect(fold, &QPushButton::toggled, m_help, &QWidget::setVisible);
  body->addWidget(m_code);
}

void PhoneDialog::buildLinked(PeerPanel &panel)
{
  m_linked = new QWidget(this);
  auto *page = new QVBoxLayout(m_linked);
  page->setContentsMargins(0, 0, 0, 0);
  page->setSpacing(14);
  auto *drop = new FileDeviceCard(m_linked);
  drop->setObjectName(QStringLiteral("phoneDrop"));
  drop->setFixedHeight(148);
  auto *zone = new QVBoxLayout(drop);
  zone->setSpacing(12);
  zone->addStretch();
  auto *invitation = text(kFileDrops ? tr("把文件拖到这里，发给手机") : tr("选文件发给手机"), drop);
  invitation->setAlignment(Qt::AlignCenter);
  zone->addWidget(invitation);
  auto *choose = new QPushButton(tr("选择文件"), drop);
  choose->setObjectName(QStringLiteral("primary"));
  choose->setAutoDefault(false);
  choose->setAccessibleName(tr("选文件发给手机"));
  panel.offerChoice(choose, PeerPanel::phoneTarget);
  zone->addWidget(choose, 0, Qt::AlignHCenter);
  zone->addStretch();
  panel.acceptFiles(drop, PeerPanel::phoneTarget);
  page->addWidget(drop);

  m_filesPanel = new QFrame(m_linked);
  m_filesPanel->setObjectName(QStringLiteral("panel"));
  auto *frame = new QVBoxLayout(m_filesPanel);
  frame->setContentsMargins(1, 1, 1, 1);
  m_scroll = new QScrollArea(m_filesPanel);
  m_scroll->setWidgetResizable(true);
  m_scroll->setFrameShape(QFrame::NoFrame);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *content = new QWidget(m_scroll);
  content->setObjectName(QStringLiteral("phoneFiles"));
  auto *rows = new QVBoxLayout(content);
  rows->setContentsMargins(0, 0, 0, 0);
  rows->setSpacing(0);
  m_rows = new PhoneRows(m_session, rows, true);
  rows->addStretch();
  m_scroll->setWidget(content);
  frame->addWidget(m_scroll);
  page->addWidget(m_filesPanel);
  page->addWidget(text(tr("关掉这个窗口不会断开。关掉手机上的网页、电脑锁屏，或 %1 分钟没有传输，会自动断开。").arg(deskskim::phone::idleMinutes),
                       m_linked, "description"));
  body->addWidget(m_linked);
}

void PhoneDialog::refresh()
{
  using State = PhoneSession::State;
  const auto state = m_session.state();
  if (state == State::Idle) {
    if (isVisible())
      accept();
    return;
  }
  const bool linked = m_session.linked();
  const bool away = m_session.away();
  const bool ended = state == State::Ended;
  const auto ending = ended ? m_session.ending() : PhoneSession::Ending{};
  heading->setText(ended    ? ending.title
                   : away   ? tr("手机不在网页上")
                   : linked ? tr("%1 已连接").arg(m_session.phone())
                            : windowTitle());
  m_code->setVisible(!linked && !ended);
  m_linked->setVisible(linked);
  m_advice->setVisible(ended);
  m_advice->setText(ending.advice);
  m_saved->setVisible(linked);
  m_disconnect->setVisible(linked);
  m_again->setVisible(ended || away);
  // Going back to the page is the easier way, so a new code is only the alternative while the phone is away.
  if (const auto style = away ? QString{} : QStringLiteral("primary"); m_again->objectName() != style) {
    m_again->setObjectName(style);
    repolish(m_again);
  }
  if (linked)
    refreshLinked();
  else if (!ended)
    refreshCode();
  m_safety->setVisible(!linked && !ended && !m_session.code().rows.isEmpty());
  if (linked || ended)
    m_wanted->hide();
}

void PhoneDialog::refreshCode()
{
  const auto &code = m_session.code();
  const bool ready = !code.rows.isEmpty();
  m_view->setRows(code.rows);
  m_waiting->setText(ready ? tr("正在等手机扫码") : tr("正在准备二维码"));
  m_address->setText(code.address);
  m_warning->setVisible(code.encrypted);
  m_steps->setVisible(code.encrypted);
  m_safety->setText(code.encrypted ? tr("传输已加密。")
                                   : tr("传输没有加密，只在信得过的 Wi-Fi 里使用。可以在「设置 → 权限」里打开加密。"));
  const auto command = m_session.firewallCommand();
  m_firewall->setVisible(!command.isEmpty());
  m_firewallCommand->setText(command);

  const auto files = m_session.items();
  m_wanted->setVisible(!files.isEmpty());
  if (files.size() == 1)
    m_wanted->setText(tr("扫码后就能下载 %1").arg(files.first().name));
  else if (!files.isEmpty())
    m_wanted->setText(tr("扫码后就能下载 %1 个文件").arg(files.size()));

  const auto &networks = m_session.networks();
  m_networkRow->setVisible(networks.size() > 1);
  QStringList titles, current;
  for (const auto &network : networks)
    titles.append(tr("%1，%2").arg(network.name, network.address));
  for (int index = 0; index < m_network->count(); ++index)
    current.append(m_network->itemText(index));
  if (titles != current) {
    m_network->clear();
    for (int index = 0; index < networks.size(); ++index)
      m_network->addItem(titles.at(index), networks.at(index).id);
  }
  m_network->setCurrentIndex(m_network->findData(m_session.network()));
}

void PhoneDialog::refreshLinked()
{
  m_saved->setText(m_session.away() ? tr("在手机上切回网页就能接着传。网页已经关掉的话，重新显示二维码再扫一次。")
                                    : tr("手机发来的文件会保存到「%1」。").arg(m_panel.receiveFolder()));
  m_rows->refresh();
  m_filesPanel->setVisible(!m_rows->isEmpty());
  if (m_rows->isEmpty())
    return;
  auto *content = m_scroll->widget();
  content->layout()->activate();
  const auto margins = layout()->contentsMargins();
  const int width = this->width() - margins.left() - margins.right() - 2;
  const int height = content->layout()->totalHeightForWidth(width);
  // A scroll bar makes the text wrap earlier, which would then keep the scroll bar although everything fits.
  m_scroll->setVerticalScrollBarPolicy(height > kListHeight ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
  m_scroll->setFixedHeight(qMin(kListHeight, height));
}

void PhoneDialog::showNote(const QString &message, bool brief)
{
  m_note->setText(message);
  m_note->setVisible(!message.isEmpty());
  if (brief)
    m_noteTimer->start(kNoteTime);
  else
    m_noteTimer->stop();
}
