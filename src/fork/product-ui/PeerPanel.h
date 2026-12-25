#pragma once

#include "FileWidgets.h"
#include "PhoneDialog.h"
#include "PhoneSession.h"
#include "ProductSettings.h"
#include "peer_protocol.h"
#include "peer_store.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocalSocket>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#ifdef Q_OS_MACOS
#include "gui/OSXHelpers.h"
#endif

class PeerPanel : public QWidget
{
  Q_DECLARE_TR_FUNCTIONS(PeerPanel)
public:
  // Stands for the phone where a computer has its identity.
  static inline const QString phoneTarget = QStringLiteral("phone");

  // The indicator receives the number of requests waiting for an answer.
  explicit PeerPanel(QWidget *parent, std::function<void(int)> indicator = {})
      : QWidget(parent), phone(PhoneSession::of(parent)), updateIndicator(std::move(indicator))
  {
    namespace pref = deskskim::product;
    root = pref::peerDataDirectory();
    clearOldPackages();
    setObjectName("fileTransfer");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *surface = new QWidget(scroll);
    surface->setObjectName("page");
    auto *box = new QVBoxLayout(surface);
    box->setContentsMargins(20, 17, 20, 24);
    box->setSpacing(16);
    auto *heading = new QHBoxLayout;
    auto *titles = new QVBoxLayout;
    titles->setSpacing(0);
    titles->addWidget(label(tr("发送文件"), "pageTitle"));
    titles->addWidget(label(tr("把文件或文件夹拖到一台设备上，或点选文件。文件夹会先压缩成 .zip，单个文件最大 %1。")
                                .arg(deskskim::peer::fileSizeLabel(deskskim::peer::fileLimit)), "description"));
    heading->addLayout(titles, 1);
    auto *folder = new QPushButton(tr("打开接收文件夹"), surface);
    heading->addWidget(folder);
    box->addLayout(heading);
    connect(folder, &QPushButton::clicked, this, [this] {
      const auto directory = deskskim::peer::receiveDirectory(policy());
      if (!QDir().mkpath(directory) || !QDesktopServices::openUrl(QUrl::fromLocalFile(directory)))
        showStatus(tr("无法打开接收文件夹。"));
    });
    buildRequest(surface, box);

    cards = new QGridLayout;
    cards->setSpacing(12);
    box->addLayout(cards);
    emptyRoster = label(tr("开始共享或连接主控后，其他电脑也会显示在这里。"), "description");
    box->addWidget(emptyRoster);

    task = new QWidget(surface);
    auto *taskLayout = new QVBoxLayout(task);
    taskLayout->setContentsMargins(0, 0, 0, 0);
    taskLayout->setSpacing(16);
    taskLayout->addWidget(label(tr("正在传输"), "sectionTitle"));
    auto *taskPanel = new QFrame(task);
    taskPanel->setObjectName("panel");
    auto *taskRows = new QVBoxLayout(taskPanel);
    taskRows->setContentsMargins(0, 0, 0, 0);
    taskRows->setSpacing(0);
    // Computers exchange one file at a time. Every file of the phone has a row of its own below it.
    peerRow = new TransferRow(taskPanel);
    peerRow->progress()->setAccessibleName(tr("文件传输进度"));
    peerRow->progress()->setFixedWidth(190);
    auto *cancel = new QPushButton(tr("取消"), peerRow);
    cancel->setAccessibleName(tr("取消传输"));
    peerRow->actions()->addWidget(cancel);
    taskRows->addWidget(peerRow);
    peerRow->hide();
    phoneRows = new PhoneRows(*phone, taskRows, false);
    taskLayout->addWidget(taskPanel);
    box->addWidget(task);
    task->hide();
    connect(cancel, &QPushButton::clicked, this, [this] { request({{"op", "cancel"}}); });
    summary = label({}, "description");
    summary->hide();
    box->addWidget(summary);
    statusTimer = new QTimer(this);
    statusTimer->setSingleShot(true);
    connect(statusTimer, &QTimer::timeout, summary, &QWidget::hide);

    auto *historyHeading = new QHBoxLayout;
    historyHeading->addWidget(label(tr("最近的文件"), "sectionTitle"), 1);
    search = new QLineEdit(surface);
    search->setPlaceholderText(tr("搜索文件名"));
    search->setAccessibleName(tr("搜索文件名"));
    search->setFixedWidth(167);
    historyHeading->addWidget(search);
    box->addLayout(historyHeading);
    auto *historyPanel = new QFrame(surface);
    historyPanel->setObjectName("panel");
    history = new QVBoxLayout(historyPanel);
    history->setContentsMargins(0, 0, 0, 0);
    history->setSpacing(0);
    box->addWidget(historyPanel);
    box->addStretch();
    connect(search, &QLineEdit::textChanged, this, [this] { renderHistory(); });
    renderHistory();
    scroll->setWidget(surface);
    outer->addWidget(scroll, 1);
    cardViewport = scroll->viewport();
    cardViewport->installEventFilter(this);
    buildPhoneCard();
    deviceCards.append(phoneCard);
    connect(phone, &PhoneSession::changed, this, &PeerPanel::renderPhone);
    connect(phone, &PhoneSession::notice, this, &PeerPanel::showStatus);
    renderPhone();

    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
      if (isVisible())
        refreshClipboard();
    });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](auto state) {
      if (isVisible() && state == Qt::ApplicationActive)
        refreshClipboard();
    });
    auto *clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, [this] {
      poll();
      if (isVisible())
        loadHistory();
    });
    clock->start(350);
  }

  bool receivesFiles(const QString &device) const { return canReceive(find(device)); }

  QString fileMode(const QString &device) const { return devices.value(find(device)).toObject()["fileMode"].toString(); }

  // Empty until the computer has reported it.
  QString system(const QString &device) const { return devices.value(find(device)).toObject()["os"].toString(); }

  // The name the connected controller uses for itself.
  QString controller() const
  {
    return host == self ? QString{} : devices.value(host).toObject()["name"].toString();
  }

  std::function<void()> devicesChanged;

  QString receiveFolder() const { return receiveDirectoryLabel(policy()); }

  // Sends what the user picks. A picker can stay open for long, and what was meant for one phone must not reach the
  // next one.
  void pickFor(const QString &id, const std::function<QStringList()> &pick)
  {
    const int round = phone->round();
    const auto paths = pick();
    if (paths.isEmpty())
      return;
    if (id == phoneTarget && !(phone->active() && phone->round() == round))
      showStatus(tr("连接已经结束，文件没有发送。"));
    else
      send(id, paths);
  }

  // Lets a button pick files for a device.
  void offerChoice(QPushButton *choose, const QString &id)
  {
#ifdef Q_OS_MACOS
    // The native panel takes files and folders together.
    connect(choose, &QPushButton::clicked, this, [this, id] {
      pickFor(id, [] { return chooseFilesAndFolders(tr("选择要发送的文件或文件夹，文件夹会先压缩成 .zip。")); });
    });
#else
    // Windows and Linux pickers take either files or a folder, so the button offers both.
    auto *menu = new QMenu(choose);
    menu->addAction(tr("选择文件…"), this, [this, choose, id] {
      pickFor(id, [choose] { return QFileDialog::getOpenFileNames(choose->window(), tr("选择要发送的文件")); });
    });
    menu->addAction(tr("选择文件夹…"), this, [this, choose, id] {
      pickFor(id, [choose] {
        const auto folder = QFileDialog::getExistingDirectory(choose->window(), tr("选择要发送的文件夹"));
        return folder.isEmpty() ? QStringList{} : QStringList{folder};
      });
    });
    choose->setMenu(menu);
#endif
  }

  // Lets files be dropped on a widget that stands for a device.
  void acceptFiles(QWidget *target, const QString &id)
  {
    target->setProperty("peer", id);
    if (kFileDrops) {
      target->setAcceptDrops(takesFiles(id));
      target->installEventFilter(this);
    }
  }

  void showPhoneCode()
  {
    if (phone->linked())
      return;
    phone->begin();
    phoneDialog = new PhoneDialog(*this, *phone);
    phoneDialog->show();
  }

  static QString receiveDirectoryLabel(const QJsonObject &policy)
  {
    const auto directory = deskskim::peer::receiveDirectory(policy);
    const QDir downloads(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    const auto inside = downloads.relativeFilePath(directory);
    return inside.startsWith(u'.') || QDir::isAbsolutePath(inside)
               ? QDir::toNativeSeparators(directory)
               : tr("下载 / %1").arg(inside.split(u'/').join(QStringLiteral(" / ")));
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    refreshClipboard();
    loadHistory();
    poll();
  }

  bool eventFilter(QObject *object, QEvent *event) override
  {
    if (object == cardViewport) {
      if (event->type() == QEvent::Resize)
        arrangeCards();
      return QWidget::eventFilter(object, event);
    }
    if (event->type() == QEvent::DragLeave) {
      highlightCard(static_cast<QWidget *>(object), false);
      return QWidget::eventFilter(object, event);
    }
    if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove && event->type() != QEvent::Drop)
      return QWidget::eventFilter(object, event);
    auto *drop = static_cast<QDropEvent *>(event);
    const auto peer = object->property("peer").toString();
    const auto urls = drop->mimeData()->urls();
    // Folders and oversized files are still taken, so that dropping them can say why they were not sent.
    QStringList paths;
    for (const auto &url : urls) {
      if (!url.isLocalFile()) {
        paths.clear();
        break;
      }
      paths.append(QFileInfo(url.toLocalFile()).absoluteFilePath());
    }
    if (paths.isEmpty() || !(drop->possibleActions() & Qt::CopyAction) || !takesFiles(peer)) {
      highlightCard(static_cast<QWidget *>(object), false);
      drop->ignore();
      return true;
    }
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    const bool dropping = event->type() == QEvent::Drop;
    highlightCard(static_cast<QWidget *>(object), !dropping);
    if (dropping)
      send(peer, paths);
    return true;
  }

private:
  static constexpr int targetMinWidth = 230;
  static constexpr int targetMaxWidth = 320;

  // A file that needs an answer waits at the top of the page.
  void buildRequest(QWidget *surface, QVBoxLayout *box)
  {
    incoming = new QFrame(surface);
    incoming->setObjectName("notice");
    incoming->setAccessibleName(tr("文件接收"));
    auto *body = new QHBoxLayout(incoming);
    body->setContentsMargins(14, 11, 14, 11);
    body->setSpacing(12);
    auto *labels = new QVBoxLayout;
    labels->setSpacing(0);
    incomingTitle = label({}, "itemTitle");
    incomingDetails = label({}, "noticeText");
    labels->addWidget(incomingTitle);
    labels->addWidget(incomingDetails);
    body->addLayout(labels, 1);
    const auto answer = [this, body](const QString &text, const QString &action) {
      auto *control = new QPushButton(text, incoming);
      body->addWidget(control);
      connect(control, &QPushButton::clicked, this, [this, action] {
        request({{"op", "respondFile"}, {"id", fileRequest["id"]}, {"action", action}});
      });
      return control;
    };
    answer(tr("拒绝"), "reject");
    answer(tr("接收"), "receive")->setObjectName("primary");
    box->addWidget(incoming);
    incoming->hide();
  }

  void renderRequest(const QJsonObject &receipt)
  {
    const auto next = receipt["stage"] == "waiting" ? receipt : QJsonObject{};
    if (next == fileRequest)
      return;
    const bool arrived = !next.isEmpty() && next["key"] != fileRequest["key"];
    fileRequest = next;
    incoming->setVisible(!next.isEmpty());
    if (updateIndicator && (arrived || next.isEmpty()))
      updateIndicator(next.isEmpty() ? 0 : 1);
    if (next.isEmpty())
      return;
    const auto peer = next["peer"].toString();
    QStringList names;
    for (const auto &member : next["members"].toArray())
      names.append(member.toObject()["name"].toString());
    incomingTitle->setText(names.size() > 1 ? tr("%1 想发送 %2 个文件").arg(peer).arg(names.size())
                                            : tr("%1 想发送「%2」").arg(peer, next["name"].toString()));
    incomingTitle->setToolTip(names.join(u'\n'));
    const auto folder = next["directory"].toString();
    incomingDetails->setText(tr("%1，保存到「%2」").arg(deskskim::peer::fileSizeLabel(next["total"].toInteger()),
        receiveDirectoryLabel(folder.isEmpty() ? policy() : QJsonObject{{"directory", folder}})));
  }

  static void highlightCard(QWidget *card, bool highlighted)
  {
    if (card->property("dropReady").toBool() == highlighted)
      return;
    card->setProperty("dropReady", highlighted);
    repolish(card);
  }

  void arrangeCards()
  {
    int minimum = targetMinWidth;
    for (auto *card : deviceCards) {
      card->ensurePolished();
      minimum = qMax(minimum, card->minimumSizeHint().width());
    }
    const auto margins = cards->parentWidget()->layout()->contentsMargins();
    const int gap = cards->horizontalSpacing();
    const int available = cardViewport->width() - margins.left() - margins.right();
    // Up to three cards a row share the width, none wider than targetMaxWidth; the rest of the row stays empty.
    const int columns = qBound(1, (available + gap) / (minimum + gap), 3);
    const int width = qBound(minimum, (available - (columns - 1) * gap) / columns, qMax(minimum, targetMaxWidth));
    for (auto *card : deviceCards)
      card->setFixedWidth(width);
    if (columns == cardColumns)
      return;
    cardColumns = columns;
    for (auto *card : deviceCards)
      cards->removeWidget(card);
    for (int column = 0; column <= 3; ++column)
      cards->setColumnStretch(column, column == columns ? 1 : 0);
    for (int index = 0; index < deviceCards.size(); ++index)
      cards->addWidget(deviceCards.at(index), index / columns, index % columns, Qt::AlignLeft | Qt::AlignTop);
  }

  QLabel *label(const QString &text, const char *style)
  {
    auto *item = new QLabel(text, this);
    item->setTextFormat(Qt::PlainText);
    item->setWordWrap(true);
    item->setObjectName(QLatin1String(style));
    item->setProperty("class", QLatin1String(style));
    return item;
  }

  QJsonObject policy() const
  {
    return deskskim::peer::readObject(deskskim::peer::policyPath(root));
  }

  QString find(const QString &device) const
  {
    for (auto row = devices.begin(); row != devices.end(); ++row)
      if (row.value().toObject()["name"].toString().compare(device, Qt::CaseInsensitive) == 0)
        return row.key();
    return {};
  }

  bool canReceive(const QString &id) const
  {
    const auto row = devices.value(id).toObject();
    return !id.isEmpty() && id != self && !row["offline"].toBool() && (row["caps"].toInt() & deskskim::peer::receiveFiles);
  }

  bool takesFiles(const QString &id) const { return id == phoneTarget || canReceive(id); }

  QString availability(const QString &id, const QJsonObject &row) const
  {
    if (row["offline"].toBool())
      return tr("离线");
    if (!canReceive(id))
      return tr("在线，未允许接收文件");
    if (row["fileMode"] == "autoOpen")
      return tr("在线，收到后自动打开");
    if (row["fileMode"] == "direct")
      return tr("在线，直接保存");
    if (row["fileMode"] == "confirm")
      return tr("在线，由对方确认");
    return tr("在线，可以接收文件");
  }

public:
  // Why these paths cannot be sent, or nothing when they can.
  static QString unsendable(const QStringList &paths)
  {
    for (const auto &path : paths) {
      const QFileInfo file(path);
      const auto name = file.fileName();
      if (!file.isFile() || file.isSymLink())
        return tr("「%1」不是普通文件，不能发送。").arg(name);
      if (file.size() > deskskim::peer::fileLimit)
        return tr("「%1」有 %2，超过单个文件 %3 的上限。")
            .arg(name, deskskim::peer::fileSizeLabel(file.size()), deskskim::peer::fileSizeLabel(deskskim::peer::fileLimit));
    }
    return {};
  }

private:
  void send(const QString &id, const QStringList &paths)
  {
    if (!takesFiles(id) || paths.isEmpty()) {
      showStatus(tr("目标设备已离线或未允许接收文件。"));
      return;
    }
    if (packing) {
      showStatus(tr("正在压缩上一个文件夹，请稍候。"));
      return;
    }
    // Files dropped before a phone is connected open the QR code, which says what will be waiting.
    if (id == phoneTarget && !phone->linked() && !(phoneDialog && phoneDialog->isVisible()))
      showPhoneCode();
    if (std::ranges::any_of(paths, [](const QString &path) {
          const QFileInfo item(path);
          return item.isDir() && !item.isSymLink();
        })) {
      packingFor = phone->round();
      pack(id, paths, 0, {});
      return;
    }
    // The service answers for each file, so one that cannot be sent does not hold up the others.
    if (id == phoneTarget) {
      phone->add(paths);
      return;
    }
    if (const auto reason = unsendable(paths); !reason.isEmpty()) {
      showStatus(reason);
      return;
    }
    request({{"op", "send"}, {"to", id}, {"path", paths.first()}, {"paths", QJsonArray::fromStringList(paths)}});
  }

  // Folders go as one .zip each, so app bundles keep their links and permissions. The archives wait in
  // "outgoing" until the transfer has read them and are cleared after two days.
  QString outgoingDirectory() const
  {
    return root + "/outgoing";
  }

  void clearOldPackages()
  {
    const auto limit = QDateTime::currentDateTime().addDays(-2);
    const auto entries = QDir(outgoingDirectory()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto &entry : entries) {
      if (entry.lastModified() < limit)
        QDir(entry.absoluteFilePath()).removeRecursively();
    }
  }

  static bool packCommand(const QFileInfo &folder, const QString &archive, QString &program, QStringList &arguments)
  {
#if defined(Q_OS_MACOS)
    program = QStringLiteral("/usr/bin/ditto");
    arguments = {"-c", "-k", "--sequesterRsrc", "--keepParent", folder.absoluteFilePath(), archive};
#elif defined(Q_OS_WIN)
    program = QStandardPaths::findExecutable(QStringLiteral("tar"));
    arguments = {"-a", "-c", "-f", archive, "-C", folder.absolutePath(), folder.fileName()};
#else
    program = QStandardPaths::findExecutable(QStringLiteral("zip"));
    arguments = {"-r", "-y", "-q", archive, folder.fileName()};
#endif
    return !program.isEmpty();
  }

  void pack(const QString &id, QStringList paths, qsizetype index, QStringList packages)
  {
    while (index < paths.size() && !(QFileInfo(paths.at(index)).isDir() && !QFileInfo(paths.at(index)).isSymLink()))
      ++index;
    if (index == paths.size()) {
      packing = false;
      showProgress(id, {});
      // The phone may have left in the meantime, and another one may have come.
      const auto reason = id != phoneTarget ? unsendable(paths) :
                          phone->active() && phone->round() == packingFor ? QString{} : tr("连接已经结束，文件没有发送。");
      if (!reason.isEmpty()) {
        for (const auto &package : std::as_const(packages))
          QDir(QFileInfo(package).absolutePath()).removeRecursively();
        showStatus(reason);
        return;
      }
      send(id, paths);
      return;
    }
    const QFileInfo folder(paths.at(index));
    const auto directory = outgoingDirectory() + "/" + deskskim::peer::uuid().first(12);
    const auto archive = directory + "/" + folder.fileName() + ".zip";
    QString program;
    QStringList arguments;
    if (!QDir().mkpath(directory) || !packCommand(folder, archive, program, arguments)) {
      showProgress(id, tr("「%1」压缩失败，没有发送。").arg(folder.fileName()), true);
      return;
    }
    packing = true;
    showProgress(id, tr("正在压缩「%1」…").arg(folder.fileName()));
    auto *process = new QProcess(this);
    process->setWorkingDirectory(folder.absolutePath());
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::finished, this,
            [this, process, id, paths, index, packages, archive, directory, name = folder.fileName()](
                int code, QProcess::ExitStatus status) mutable {
              process->deleteLater();
              if (status != QProcess::NormalExit || code != 0 || !QFileInfo(archive).isFile()) {
                packing = false;
                QDir(directory).removeRecursively();
                for (const auto &package : std::as_const(packages))
                  QDir(QFileInfo(package).absolutePath()).removeRecursively();
                showProgress(id, tr("「%1」压缩失败，没有发送。").arg(name), true);
                return;
              }
              paths[index] = archive;
              packages.append(archive);
              pack(id, paths, index + 1, packages);
            });
    connect(process, &QProcess::errorOccurred, this, [process](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart)
        Q_EMIT process->finished(-1, QProcess::CrashExit);
    });
    process->start(program, arguments);
  }

  // Results stay for a moment; the file list keeps the lasting record.
  void showStatus(const QString &text)
  {
    summary->setText(text);
    summary->setVisible(!text.isEmpty());
    statusTimer->start(8000);
  }

  // Stays until it is replaced, unless it is final. The QR window covers this page, so it repeats what concerns the phone.
  void showProgress(const QString &id, const QString &text, bool final = false)
  {
    showStatus(text);
    if (!final)
      statusTimer->stop();
    if (id == phoneTarget && phoneDialog)
      phoneDialog->showNote(text, final);
  }

  void poll()
  {
    if (!pending)
      request({{"op", "state"}});
  }

  void request(QJsonObject command)
  {
    auto *socket = new QLocalSocket(this);
    const bool polling = command["op"] == "state";
    if (polling)
      pending = true;
    connect(socket, &QLocalSocket::connected, socket, [socket, command] {
      socket->write(deskskim::peer::line(command));
    });
    connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
      if (socket->canReadLine())
        render(QJsonDocument::fromJson(socket->readLine(deskskim::peer::maxFrame)).object());
    });
    connect(socket, &QLocalSocket::disconnected, this, [this, socket, polling] {
      if (polling)
        pending = false;
      socket->deleteLater();
    });
    connect(socket, &QLocalSocket::errorOccurred, this, [this, socket, polling, command](auto error) {
      if (error == QLocalSocket::PeerClosedError)
        return;
      if (polling) {
        pending = false;
        render({});
      } else if (command["op"] == "openLink") {
        if (command["id"] == linkRequest) {
          linkResult = "unavailable";
          showLinkStatus(tr("目标设备不可用"));
          refreshClipboard();
        }
      } else {
        showStatus(tr("文件服务暂时不可用，请确认共享仍在运行。"));
      }
      socket->deleteLater();
    });
    QTimer::singleShot(1500, socket, [this, socket, polling] {
      if (polling)
        pending = false;
      socket->abort();
      socket->deleteLater();
    });
    socket->connectToServer(deskskim::product::peerSocketName());
  }

  void refreshClipboard()
  {
    const auto text = QApplication::clipboard()->text().trimmed();
    const auto next = deskskim::peer::website(text).isEmpty() ? QString() : text;
    if (next != clipboardUrl) {
      clipboardUrl = next;
      linkResult.clear();
    }
    for (auto it = linkButtons.begin(); it != linkButtons.end(); ++it)
      it.value()->setEnabled(!clipboardUrl.isEmpty() && devices.value(it.key()).toObject()["links"].toBool() &&
                             linkResult != "waiting");
    for (auto *link : std::as_const(linkButtons))
      link->setToolTip(clipboardUrl.isEmpty() ? tr("先在这台电脑上复制一个网页链接。") : clipboardUrl);
  }

  // Opening a link has no page of its own, so the answer appears on the card that was used.
  void showLinkStatus(const QString &text, bool final = true)
  {
    const auto show = [this](const QString &device, const QString &value) {
      if (auto *status = statusLabels.value(device))
        status->setText(value);
    };
    show(linkDevice, text);
    if (final)
      QTimer::singleShot(4500, this, [this, show, device = linkDevice, id = linkRequest] {
        if (!linkRequest.isEmpty() && linkRequest != id)
          return;
        linkRequest.clear();
        show(device, availability(device, devices.value(device).toObject()));
        refreshClipboard();
      });
  }

  void openLink(const QString &target)
  {
    const auto displayed = clipboardUrl;
    refreshClipboard();
    if (clipboardUrl.isEmpty() || clipboardUrl != displayed || !devices.value(target).toObject()["links"].toBool())
      return;
    linkRequest = deskskim::peer::uuid();
    linkTarget = devices.value(target).toObject()["name"].toString();
    linkResult = "waiting";
    linkDevice = target;
    showLinkStatus(tr("等待 %1 响应").arg(linkTarget), false);
    refreshClipboard();
    request({{"op", "openLink"}, {"id", linkRequest}, {"to", target}, {"url", clipboardUrl}});
  }

  void buildPhoneCard()
  {
    phoneCard = new FileDeviceCard(this);
    phoneCard->setObjectName("fileDeviceCard");
    phoneCard->setProperty("receives", true);
    auto *body = new QVBoxLayout(phoneCard);
    body->setContentsMargins(14, 14, 14, 14);
    body->setSpacing(1);
    auto *titles = new QHBoxLayout;
    titles->setSpacing(5);
    auto *title = label(tr("手机"), "itemTitle");
    title->setWordWrap(false);
    titles->addWidget(title);
    phoneType = label({}, "description");
    phoneType->setWordWrap(false);
    titles->addWidget(phoneType);
    titles->addStretch();
    body->addLayout(titles);
    auto *status = new QHBoxLayout;
    status->setSpacing(7);
    phoneDot = new QLabel(phoneCard);
    phoneDot->setObjectName("dot");
    phoneDot->setFixedSize(8, 8);
    status->addWidget(phoneDot);
    phoneState = label({}, "pill");
    status->addWidget(phoneState, 1);
    body->addLayout(status);
    body->addSpacing(10);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(6);
    phoneShow = new QPushButton(tr("显示二维码"), phoneCard);
    connect(phoneShow, &QPushButton::clicked, this, [this] { showPhoneCode(); });
    actions->addWidget(phoneShow);
    phoneChoose = new QPushButton(tr("选择文件"), phoneCard);
    phoneChoose->setAccessibleName(tr("选文件发给手机"));
    offerChoice(phoneChoose, phoneTarget);
    actions->addWidget(phoneChoose);
    phoneLeave = new QPushButton(tr("断开"), phoneCard);
    phoneLeave->setObjectName("link");
    phoneLeave->setAccessibleName(tr("断开手机"));
    connect(phoneLeave, &QPushButton::clicked, phone, &PhoneSession::disconnectPhone);
    actions->addWidget(phoneLeave);
    actions->addStretch();
    body->addLayout(actions);
    acceptFiles(phoneCard, phoneTarget);
  }

  void renderPhone()
  {
    const bool linked = phone->linked();
    const bool away = phone->away();
    const bool ended = phone->state() == PhoneSession::State::Ended;
    const auto ending = ended ? phone->ending() : PhoneSession::Ending{};
    const int moving = phone->running();
    phoneType->setText(linked ? phone->phone() : tr("iPhone 或安卓"));
    phoneState->setText(!linked ? ended ? ending.title : tr("未连接，扫码就能互传文件") :
                        away ? tr("手机不在网页上") :
                        moving > 0 ? tr("已连接，正在传输 %1 个文件").arg(moving) : tr("已连接"));
    const QString tone = away ? "" : linked ? "live" : ending.problem ? "warn" : "";
    if (phoneDot->property("tone").toString() != tone) {
      phoneDot->setProperty("tone", tone);
      repolish(phoneDot);
    }
    // The same buttons while the phone is away. Another one would move every card whenever the phone leaves the page.
    phoneShow->setVisible(!linked);
    phoneChoose->setVisible(linked);
    phoneLeave->setVisible(linked);
    // Otherwise the width still counts the buttons that were just hidden.
    phoneCard->layout()->activate();
    arrangeCards();
    renderTasks();
  }

  void renderTasks()
  {
    const bool peer = !peerRow->isHidden();
    phoneRows->refresh(peer ? 1 : 0);
    task->setVisible(peer || !phoneRows->isEmpty());
  }

  void renderCards()
  {
    linkButtons.clear();
    statusLabels.clear();
    deviceCards.removeOne(phoneCard);
    for (auto *card : deviceCards) {
      cards->removeWidget(card);
      card->hide();
      card->deleteLater();
    }
    deviceCards.clear();
    auto order = devices.keys();
    std::ranges::sort(order, {}, [this](const QString &id) {
      const auto row = devices.value(id).toObject();
      return std::pair{row["offline"].toBool(), row["name"].toString()};
    });
    for (const auto &id : std::as_const(order)) {
      const auto row = devices[id].toObject();
      if (id == self || !(row["caps"].toInt() & deskskim::peer::sendFiles))
        continue;
      auto *card = new FileDeviceCard(this);
      card->setObjectName("fileDeviceCard");
      card->setProperty("receives", canReceive(id));
      const bool offline = row["offline"].toBool();
      auto *body = new QVBoxLayout(card);
      body->setContentsMargins(14, 14, 14, 14);
      body->setSpacing(1);
      const auto name = row["name"].toString();
      auto *title = label(name, "itemTitle");
      title->setWordWrap(false);
      title->setToolTip(name);
      auto *system = label(row["os"].toString(), "description");
      system->setWordWrap(false);
      auto *titles = new QHBoxLayout;
      titles->setSpacing(5);
      titles->addWidget(title);
      titles->addWidget(system);
      titles->addStretch();
      body->addLayout(titles);
      auto *status = new QHBoxLayout;
      status->setSpacing(7);
      auto *dot = new QLabel(card);
      dot->setObjectName("dot");
      dot->setProperty("tone", offline ? "" : canReceive(id) ? "live" : "warn");
      dot->setFixedSize(8, 8);
      status->addWidget(dot);
      auto *state = label(availability(id, row), "pill");
      statusLabels.insert(id, state);
      status->addWidget(state, 1);
      body->addLayout(status);
      body->addSpacing(10);
      auto *actions = new QHBoxLayout;
      actions->setSpacing(6);
      auto *choose = new QPushButton(tr("选择文件"), card);
      choose->setAccessibleName(tr("选文件发送给 %1").arg(name));
      choose->setEnabled(canReceive(id));
      actions->addWidget(choose);
      offerChoice(choose, id);
      auto *link = new QPushButton(tr("打开剪贴板里的链接"), card);
      link->setObjectName("link");
      link->setAccessibleName(tr("在 %1 打开链接").arg(name));
      linkButtons.insert(id, link);
      connect(link, &QPushButton::clicked, this, [this, id] { openLink(id); });
      actions->addWidget(link);
      actions->addStretch();
      body->addLayout(actions);
      acceptFiles(card, id);
      deviceCards.append(card);
    }
    emptyRoster->setVisible(deviceCards.isEmpty());
    deviceCards.append(phoneCard);
    cardColumns = -1;
    arrangeCards();
    refreshClipboard();
  }

  void render(const QJsonObject &state)
  {
    auto next = state["devices"].toObject();
    host = state["host"].toString();
    const auto current = state["self"].toString();
    if (next != devices || current != self) {
      devices = next;
      self = current;
      renderCards();
      if (devicesChanged)
        devicesChanged();
    }
    emptyRoster->setText(current.isEmpty() || current == "connecting" ?
      tr("开始共享或连接主控后，其他电脑也会显示在这里。") :
      tr("还没有连接可以传文件的电脑。"));
    if (!state.isEmpty())
      renderRequest(state["fileReceipt"].toObject());
    const auto item = state["transfer"].toObject();
    const auto stage = item["stage"].toString();
    const auto inbound = item["direction"] == "in";
    const bool waiting = inbound && stage == "waiting"; // answered in the notice
    peerRow->setVisible(!item.isEmpty() && !waiting);
    if (!item.isEmpty()) {
      const auto peer = item["peer"].toString();
      const auto direction = inbound ? tr("来自 %1").arg(peer) : tr("发到 %1").arg(peer);
      const auto total = item["total"].toInteger();
      const auto bytes = item["bytes"].toInteger();
      peerRow->setProgress(stage != "waiting",
                           total > 0 ? int(std::clamp(double(bytes) / double(total), 0.0, 1.0) * 1000) :
                           stage == "verifying" ? 1000 : 0);
      peerRow->setFile(item["name"].toString(), stage == "waiting" ? tr("%1，%2").arg(direction, state["status"].toString()) :
                       tr("%1，%2，共 %3").arg(direction, deskskim::peer::fileSizeLabel(bytes),
                                              deskskim::peer::fileSizeLabel(total)));
    }
    renderTasks();
    if (!state.isEmpty()) {
      const auto text = item.isEmpty() ? state["status"].toString() : QString();
      // What happened before this window opened is in the list already.
      if (text != lastStatus && statusKnown)
        showStatus(text);
      lastStatus = text;
      statusKnown = true;
    }
    const auto result = state["linkResult"].toObject();
    if (!linkRequest.isEmpty() && result["id"] == linkRequest && result["result"] != linkResult) {
      linkResult = result["result"].toString();
      if (linkResult == "waiting")
        return;
      const auto status = linkResult == "opened" ? tr("已请求在 %1 打开浏览器").arg(linkTarget) :
                          linkResult == "refused" ? tr("对方拒绝打开链接") :
                          linkResult == "timeout" ? tr("等待目标设备响应超时") : tr("目标设备未能打开链接");
      showLinkStatus(status);
      refreshClipboard();
    }
  }

  void loadHistory()
  {
    const QDir folder(QDir(root).filePath("history"));
    const auto entries = folder.entryInfoList({"*.json"}, QDir::Files, QDir::Name);
    QStringList stamp;
    for (const auto &file : entries)
      stamp.append(file.fileName() + ":" + QString::number(file.lastModified().toMSecsSinceEpoch()));
    if (stamp == loadedFiles)
      return;
    loadedFiles = stamp;
    records.clear();
    for (const auto &file : entries) {
      const auto row = deskskim::peer::readObject(file.absoluteFilePath());
      if (!row.isEmpty())
        records.append(row);
    }
    std::sort(records.begin(), records.end(), [](const auto &first, const auto &second) {
      return first["time"].toInteger() > second["time"].toInteger();
    });
    renderHistory();
  }

  void renderHistory()
  {
    while (auto *entry = history->takeAt(0)) {
      entry->widget()->hide();
      entry->widget()->deleteLater();
      delete entry;
    }
    const auto today = QDate::currentDate();
    for (const auto &row : std::as_const(records)) {
      const auto name = row["name"].toString();
      const auto time = QDateTime::fromMSecsSinceEpoch(row["time"].toInteger());
      if (!time.isValid() || !name.contains(search->text().trimmed(), Qt::CaseInsensitive))
        continue;
      const auto peer = row["peer"].toString();
      const bool inbound = row["direction"] == "in";
      const auto path = row["path"].toString();
      const auto when = time.date() == today ? time.toString("HH:mm") :
                        time.date() == today.addDays(-1) ? tr("昨天") : time.toString("MM-dd");
      auto *entry = new QFrame;
      entry->setObjectName("settingsLine");
      entry->setProperty("divided", history->count() > 0);
      auto *line = new QHBoxLayout(entry);
      line->setContentsMargins(16, 12, 16, 12);
      line->setSpacing(10);
      auto *file = new QVBoxLayout;
      file->setSpacing(1);
      auto *fileName = new FileNameLabel(name, entry, "itemTitle");
      fileName->setToolTip(path.isEmpty() ? name : path);
      file->addWidget(fileName);
      auto *details = label(tr("%1，%2，%3").arg(inbound ? tr("来自 %1").arg(peer) : tr("发到 %1").arg(peer),
                                               deskskim::peer::fileSizeLabel(row["total"].toInteger()), when), "description");
      details->setToolTip(time.toString("yyyy-MM-dd HH:mm:ss"));
      file->addWidget(details);
      line->addLayout(file, 1);
      if (inbound && QFileInfo(path).isFile()) {
        auto *open = new QPushButton(tr("打开"), entry);
        open->setAccessibleName(tr("打开 %1").arg(name));
        connect(open, &QPushButton::clicked, this, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
        auto *show = new QPushButton(tr("在文件夹中显示"), entry);
        show->setObjectName("link");
        connect(show, &QPushButton::clicked, this, [path] {
          QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
        });
        line->addWidget(open);
        line->addWidget(show);
      } else {
        auto *status = label(inbound && !path.isEmpty() ? tr("文件已移动或删除") : row["status"].toString(), "description");
        status->setWordWrap(false);
        line->addWidget(status);
      }
      history->addWidget(entry);
    }
    if (!history->count()) {
      auto *empty = label(records.isEmpty() ? tr("还没有收发过文件。") : tr("没有匹配的文件。"), "description");
      empty->setContentsMargins(16, 14, 16, 14);
      history->addWidget(empty);
    }
  }

  QString root, self, host, clipboardUrl, linkRequest, linkTarget, linkDevice, linkResult, lastStatus;
  QJsonObject devices;
  QStringList loadedFiles;
  QList<QJsonObject> records;
  QGridLayout *cards;
  QWidget *cardViewport = nullptr;
  QFrame *incoming;
  QLabel *incomingTitle, *incomingDetails;
  QJsonObject fileRequest;
  QList<FileDeviceCard *> deviceCards;
  int cardColumns = 0;
  PhoneSession *phone;
  QPointer<PhoneDialog> phoneDialog;
  FileDeviceCard *phoneCard = nullptr;
  QLabel *phoneType, *phoneState, *phoneDot;
  QPushButton *phoneShow, *phoneChoose, *phoneLeave;
  QLabel *emptyRoster, *summary;
  QTimer *statusTimer;
  QWidget *task;
  TransferRow *peerRow;
  PhoneRows *phoneRows;
  QLineEdit *search;
  QVBoxLayout *history;
  QHash<QString, QPushButton *> linkButtons;
  QHash<QString, QLabel *> statusLabels;
  std::function<void(int)> updateIndicator;
  bool pending = false;
  bool packing = false;
  int packingFor = 0; // the round of the phone session
  bool statusKnown = false;
};
