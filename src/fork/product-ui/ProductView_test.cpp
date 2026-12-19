// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "common/Settings.h"
#include "common/VersionInfo.h"
#include "gui/ComputerSetupModel.h"
#include "gui/MainWindow.h"
#include "gui/dialogs/AboutDialog.h"
#include "gui/dialogs/FingerprintDialog.h"
#include "gui/product/ProductSettings.h"
#include "gui/product/ProductStartup.h"
#include "gui/product/ProductTheme.h"
#include "gui/product/ProductView.h"
#include "gui/product/PeerPanel.h"
#include "gui/widgets/ComputerSetupView.h"
#include "net/FingerprintDatabase.h"
#ifdef Q_OS_MACOS
namespace deskskim {
bool blackHoleOutputAvailable();
}
#endif

#include <QRegularExpression>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include "common/I18N.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QHelpEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QLocalServer>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QProcessEnvironment>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QStyleOptionViewItem>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QTimer>
#include <QToolTip>

#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

class ProductViewTests : public QObject
{
  Q_OBJECT

private:
  // What a user holds for the core's "Control" and "Control+Alt".
#ifdef Q_OS_MACOS
  static constexpr auto kControl = Qt::MetaModifier;
  static constexpr Qt::KeyboardModifiers kControlAlt = Qt::MetaModifier | Qt::ControlModifier;
#else
  static constexpr auto kControl = Qt::ControlModifier;
  static constexpr Qt::KeyboardModifiers kControlAlt = Qt::ControlModifier | Qt::AltModifier;
#endif

  static QPushButton *button(QWidget &parent, const QString &text, bool accessible = false)
  {
    for (auto *item : parent.findChildren<QPushButton *>())
      if ((accessible || item->text().isEmpty() ? item->accessibleName() : item->text()) == text && item->isVisible())
        return item;
    return nullptr;
  }

  static QCheckBox *toggle(QWidget &parent, const QString &name)
  {
    for (auto *item : parent.findChildren<QCheckBox *>())
      if (item->accessibleName() == name && item->isVisible())
        return item;
    return nullptr;
  }

  // Settings pages share one navigation entry, so open it first.
  static QPushButton *settingsSection(QWidget &parent, const QString &text)
  {
    if (auto *settings = button(parent, QStringLiteral("设置")))
      settings->click();
    return button(parent, text);
  }

  static void captureSettingsPage(MainWindow &window, const QString &file)
  {
    auto *scroll = qobject_cast<QScrollArea *>(window.m_product->m_pages->currentWidget());
    QVERIFY(scroll && scroll->isVisible());
    QCoreApplication::processEvents();
    QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    QVERIFY(!scroll->horizontalScrollBar()->isVisible());
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    if (!screenshots.isEmpty()) {
      const auto image = window.grab().toImage();
      QCOMPARE(image.size(), QSize(1120, 800));
      QVERIFY(image.save(QDir(screenshots).filePath(file)));
    }
  }

private Q_SLOTS:
  void fileDragTargetsDedicatedSharingCard()
  {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto path = folder.filePath(QStringLiteral("fixture.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("fixture"), 7);
    file.close();

    const QByteArray envName = "DESKSKIM_PEER_SOCKET";
    const auto original = qgetenv(envName);
    const auto restore = qScopeGuard([&] {
      if (original.isNull())
        qunsetenv(envName);
      else
        qputenv(envName, original);
    });
    const auto socket = QStringLiteral("ds-ut-") + deskskim::peer::uuid().first(12);
    qputenv(envName, socket.toUtf8());
    QLocalServer server;
    QVERIFY(server.listen(socket));
    QJsonObject send;
    QJsonObject receipt;
    QJsonObject transfer;
    QJsonObject response;
    int waiting = 0;
    int fileCaps = deskskim::peer::sendFiles | deskskim::peer::receiveFiles;
    connect(&server, &QLocalServer::newConnection, &server, [&] {
      auto *client = server.nextPendingConnection();
      connect(client, &QLocalSocket::readyRead, client, [&, client] {
        if (!client->canReadLine())
          return;
        const auto request = QJsonDocument::fromJson(client->readLine()).object();
        if (request["op"] == "send")
          send = request;
        else if (request["op"] == "respondFile")
          response = request;
        client->write(deskskim::peer::line(
          {{"devices", QJsonObject{{"mock-peer", QJsonObject{{"name","omarchy"}, {"caps",fileCaps}}},
                                  {"offline-peer", QJsonObject{{"name","MacBook"}, {"caps",fileCaps}, {"offline",true}}}}},
           {"self","host"}, {"fileReceipt", receipt}, {"transfer", transfer}}
        ));
        client->disconnectFromServer();
      });
    });

    QWidget window;
    window.setObjectName("product");
    window.setStyleSheet(ProductView::styleSheetForWindow());
    window.resize(860, 540);
    auto *layout = new QVBoxLayout(&window);
    auto *panel = new PeerPanel(&window, [&](int count) { waiting = count; });
    layout->addWidget(panel);
    window.show();
    QPushButton *choose = nullptr;
    QTRY_VERIFY((choose = button(*panel, QStringLiteral("选文件发送给 omarchy"), true)));
    auto *card = choose->parentWidget();
    QCOMPARE(card->objectName(), QStringLiteral("fileDeviceCard"));
    QVERIFY(card->width() < panel->width() / 2);
    // A device that can take files has a solid outline, an offline one a dashed one.
    auto *offline = button(*panel, QStringLiteral("选文件发送给 MacBook"), true);
    QVERIFY(offline && !offline->isEnabled());
    QVERIFY(card->property("receives").toBool());
    QVERIFY(!offline->parentWidget()->property("receives").toBool());
    // Cards keep one width, at most 320 px, and stand side by side from the left.
    QCOMPARE(offline->parentWidget()->width(), card->width());
    QVERIFY(card->width() <= 320 && card->width() >= 230);
    QCOMPARE(card->mapTo(panel, QPoint()).y(), offline->parentWidget()->mapTo(panel, QPoint()).y());
    window.resize(1400, 540);
    QTRY_COMPARE(card->width(), 320);
    QVERIFY(card->mapTo(panel, QPoint()).x() < 40);
    window.resize(560, 540);
    QTRY_VERIFY(card->mapTo(panel, QPoint()).y() != offline->parentWidget()->mapTo(panel, QPoint()).y());
    window.resize(860, 540);
    QTRY_VERIFY(card->width() <= 320);

    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(path)});
    const auto target = card->rect().center();
    QDragEnterEvent enter(target, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(card, &enter);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QVERIFY(enter.isAccepted());
    QVERIFY(card->property("dropReady").toBool());
    QDropEvent drop(target, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(card, &drop);
    QVERIFY(drop.isAccepted());
    QVERIFY(!card->property("dropReady").toBool());
    QTRY_COMPARE(send["to"].toString(), QStringLiteral("mock-peer"));
    QCOMPARE(send["path"].toString(), path);

    // A folder such as an app bundle goes as a .zip that keeps its contents.
    send = {};
    QVERIFY(QDir(folder.path()).mkpath(QStringLiteral("Sample.app/Contents")));
    QFile plist(folder.filePath(QStringLiteral("Sample.app/Contents/Info.plist")));
    QVERIFY(plist.open(QIODevice::WriteOnly) && plist.write("<plist/>") == 8);
    plist.close();
    QMimeData bundle;
    bundle.setUrls({QUrl::fromLocalFile(folder.filePath(QStringLiteral("Sample.app")))});
    QDragEnterEvent folderEnter(target, Qt::CopyAction, &bundle, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(card, &folderEnter);
    QVERIFY(folderEnter.isAccepted());
    QDropEvent folderDrop(target, Qt::CopyAction, &bundle, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(card, &folderDrop);
    QVERIFY(folderDrop.isAccepted());
    QTRY_VERIFY_WITH_TIMEOUT(!send.isEmpty(), 15000);
    const auto archive = send["path"].toString();
    QCOMPARE(QFileInfo(archive).fileName(), QStringLiteral("Sample.app.zip"));
    QVERIFY(QFileInfo(archive).size() > 0);
    QFile zip(archive);
    QVERIFY(zip.open(QIODevice::ReadOnly));
    const auto bytes = zip.readAll();
    QVERIFY(bytes.startsWith("PK"));
    QVERIFY(bytes.contains("Sample.app/Contents/Info.plist"));
    QDir(QFileInfo(archive).absolutePath()).removeRecursively();
#else
    QVERIFY(!card->acceptDrops());
#endif
    receipt = {{"id", "request"}, {"key", "request"}, {"name", "fixture.txt"}, {"peer", "omarchy"},
               {"directory", folder.path()}, {"stage", "waiting"}, {"bytes", 0}, {"total", 7}};
    // The question stays on the page; the transfer list follows the rest.
    auto *notice = window.findChild<QFrame *>("notice");
    QVERIFY(notice && !notice->isVisible());
    QTRY_VERIFY(notice->isVisible());
    QCOMPARE(waiting, 1);
    auto *receive = button(*notice, QStringLiteral("接收"));
    QVERIFY(receive);
    receive->click();
    QTRY_COMPARE(response["action"].toString(), QStringLiteral("receive"));
    QCOMPARE(response["id"].toString(), QStringLiteral("request"));
    receipt["stage"] = "receiving";
    QTRY_VERIFY(!notice->isVisible());
    QCOMPARE(waiting, 0);
    transfer = {{"name", "fixture.txt"}, {"peer", "omarchy"}, {"direction", "in"}, {"stage", "receiving"},
                {"bytes", 3}, {"total", 7}};
    auto *bar = panel->findChild<QProgressBar *>("fileTransferProgress");
    QTRY_VERIFY(bar->isVisible());
    QTRY_COMPARE(bar->value(), 428);
    transfer = {};
    receipt["stage"] = "saved";
    QTRY_VERIFY(!bar->isVisible());
    const auto fileAction = QStringLiteral("选文件发送给 omarchy");
    fileCaps = deskskim::peer::sendFiles;
    QTRY_VERIFY(button(*panel, fileAction, true) && !button(*panel, fileAction, true)->isEnabled());
    fileCaps |= deskskim::peer::receiveFiles;
    QTRY_VERIFY(button(*panel, fileAction, true) && button(*panel, fileAction, true)->isEnabled());
  }

  void initTestCase()
  {
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
  }

  void filesPageFollowsTheDesign()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    QLocalServer server;
    QVERIFY(server.listen(prefs::peerSocketName()));
    const int caps = deskskim::peer::sendFiles | deskskim::peer::receiveFiles;
    const QJsonObject devices{
      {"mac", QJsonObject{{"name", "MacBook"}, {"caps", caps}, {"fileMode", "confirm"}}},
      {"linux", QJsonObject{{"name", "omarchy"}, {"caps", caps}, {"fileMode", "confirm"}}}};
    QJsonObject transfer;
    connect(&server, &QLocalServer::newConnection, &server, [&] {
      auto *client = server.nextPendingConnection();
      connect(client, &QLocalSocket::readyRead, client, [&, client] {
        if (!client->canReadLine())
          return;
        client->readLine();
        client->write(deskskim::peer::line({{"self", "host"}, {"devices", devices}, {"transfer", transfer}}));
        client->disconnectFromServer();
      });
    });
    const QDir history(prefs::peerDataDirectory());
    const auto time = QDateTime::currentDateTime();
    QVERIFY(deskskim::peer::writeObject(history.filePath("history/received.json"),
      {{"name", "报价单-12月.pdf"}, {"peer", "MacBook"}, {"direction", "in"}, {"total", 1887437},
       {"time", time.toMSecsSinceEpoch()}, {"status", "已保存"}}));
    QVERIFY(deskskim::peer::writeObject(history.filePath("history/sent.json"),
      {{"name", "screenshot-0031.png"}, {"peer", "omarchy"}, {"direction", "out"}, {"total", 657408},
       {"time", time.addSecs(-1620).toMSecsSinceEpoch()}, {"status", "已送达"}}));

    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *navigation = button(window, QStringLiteral("文件"));
    QVERIFY(navigation);
    navigation->click();
    auto *panel = window.m_product->m_files;
    QVERIFY(panel && panel->isVisible());
    auto *title = panel->findChild<QLabel *>(QStringLiteral("pageTitle"));
    QVERIFY(title && title->isVisible());
    QCOMPARE(title->text(), QStringLiteral("发送文件"));
    const auto headings = panel->findChildren<QLabel *>(QStringLiteral("sectionTitle"));
    const auto transferHeading = std::ranges::find_if(headings, [](const QLabel *label) {
      return label->text() == QStringLiteral("正在传输");
    });
    QVERIFY(transferHeading != headings.end());
    QTRY_VERIFY(button(*panel, QStringLiteral("选文件发送给 MacBook"), true));
    QVERIFY(!(*transferHeading)->isVisible());
    QVERIFY(button(*panel, QStringLiteral("打开接收文件夹")));

    auto *scroll = panel->findChild<QScrollArea *>();
    QVERIFY(scroll);
    window.resize(window.minimumSize());
    QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    window.resize(1120, 800);
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    if (!screenshots.isEmpty()) {
      transfer = {{"name", "demo-recording.mov"}, {"peer", "MacBook"}, {"direction", "out"},
                  {"stage", "sending"}, {"bytes", 118000000}, {"total", 190000000}};
      QTRY_VERIFY((*transferHeading)->isVisible());
      QVERIFY(window.grab().save(QDir(screenshots).filePath("files-light.png")));
    }
  }

  void fileSharingOpensFromTrayAndUsesSavedShortcut()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    Settings::setValue(Settings::Gui::ShowVersionInTitle, true);

    const auto configured = QKeySequence(prefs::defaultFileSharingShortcut()[0].keyboardModifiers() | Qt::Key_J);
    {
      MainWindow window;
      QCOMPARE(window.windowTitle(), kAppName);
      auto *tray = window.findChild<QSystemTrayIcon *>();
      QVERIFY(tray && tray->contextMenu());
      const auto actions = tray->contextMenu()->actions();
      QVERIFY(std::none_of(actions.begin(), actions.end(), [](const QAction *action) {
        return action->text() == QStringLiteral("返回主控");
      }));
      auto *files = tray->contextMenu()->findChild<QAction *>(QStringLiteral("trayFileSharing"));
      QVERIFY(files && files->isEnabled());
      window.hide();
      files->trigger();
      QVERIFY(window.isVisible());
      auto *filesPage = button(window, QStringLiteral("文件"));
      QVERIFY(filesPage && filesPage->isChecked());

      auto *general = settingsSection(window, QStringLiteral("通用"));
      QVERIFY(general);
      general->click();
      auto *view = window.m_product;
      auto &field = view->m_shortcuts[ProductView::ClientFileShortcut];
      QVERIFY(field.edit->isVisible() && !field.recorder->isVisible());
      QCOMPARE(prefs::fileSharingShortcut(), prefs::defaultFileSharingShortcut());
      field.edit->click();
      QVERIFY(field.recorder->isVisible());
      QCOMPARE(field.edit->text(), QStringLiteral("取消"));
      // A key alone is refused and explained; Esc leaves everything as it was.
      QTest::keyClick(field.recorder, Qt::Key_J);
      QVERIFY(field.recorder->isVisible() && field.note->text() != field.description);
      QTest::keyClick(field.recorder, Qt::Key_Escape);
      QVERIFY(!field.recorder->isVisible());
      QCOMPARE(field.note->text(), field.description);
      QCOMPARE(prefs::fileSharingShortcut(), prefs::defaultFileSharingShortcut());
      field.edit->click();
      QTest::keyClick(field.recorder, configured[0].key(), configured[0].keyboardModifiers());
      QVERIFY(!field.recorder->isVisible());
      QCOMPARE(prefs::fileSharingShortcut(), configured);
    }

    MainWindow reopened;
    reopened.show();
    auto *devices = button(reopened, QStringLiteral("连接"));
    auto *filesPage = button(reopened, QStringLiteral("文件"));
    QVERIFY(devices && filesPage && !filesPage->isChecked());
    QTRY_VERIFY(reopened.isActiveWindow());
    QTest::keyClick(&reopened, configured[0].key(), configured[0].keyboardModifiers());
    QTRY_VERIFY(filesPage->isChecked());

    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    reopened.m_coreProcess.setMode(Settings::CoreMode::Server);
    auto *view = reopened.m_product;
    view->refresh();
    auto *shortcuts = button(reopened, QStringLiteral("快捷操作"));
    QVERIFY(shortcuts);
    shortcuts->click();
    auto &field = view->m_shortcuts[ProductView::FileShortcut];
    QVERIFY(field.edit->isVisible());
    const auto previous = prefs::defaultFileSharingShortcut();
    field.edit->click();
    QTest::keyClick(field.recorder, previous[0].key(), previous[0].keyboardModifiers());
    QCOMPARE(prefs::fileSharingShortcut(), previous);
    field.edit->click();
    QTest::keyClick(field.recorder, Qt::Key_Backspace);
    QVERIFY(prefs::fileSharingShortcut().isEmpty());
    QVERIFY(field.status->isVisible() && !field.recorder->isVisible());
    view->showSettings();
    QVERIFY(!view->m_shortcuts[ProductView::ClientFileShortcut].edit->isVisible());
  }

  void launchAtLoginCanBeEnabledAndDisabled()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    const auto previousConfig = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(profile.path()));
    const auto restoreConfig = qScopeGuard([&] {
      if (previousConfig.isNull())
        qunsetenv("XDG_CONFIG_HOME");
      else
        qputenv("XDG_CONFIG_HOME", previousConfig);
    });
#endif
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    const auto removeEntry = qScopeGuard([] { prefs::setLaunchAtLogin(false); });
    QVERIFY(!prefs::launchesAtLogin());
    QVERIFY(prefs::setLaunchAtLogin(true));
    QVERIFY(prefs::launchesAtLogin());
    QVERIFY(prefs::setLaunchAtLogin(false));
    QVERIFY(!prefs::launchesAtLogin());
  }

  void freshReceiverAndExplicitImePermissionUseTheSameStartupSetting()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("settings.ini"));
    QProcessEnvironment environment;
    const auto mode = Settings::CoreMode::Client;
    const auto variable = QStringLiteral("DESKSKIM_ENABLE_IME_TOGGLE");
#ifdef Q_OS_MAC
    QVERIFY(prefs::receiveIme(environment));
    QVERIFY(prefs::extensionPermission(mode));
#endif
    prefs::applyProcessEnvironment(environment, mode);
    QCOMPARE(environment.value(variable), prefs::receiveIme(QProcessEnvironment{}) ? QStringLiteral("1") : QStringLiteral("0"));
    Settings::setValue(prefs::kAllowIme, false);
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    prefs::applyProcessEnvironment(environment, mode);
    QCOMPARE(environment.value(variable), QStringLiteral("0"));
    QVERIFY(!prefs::extensionPermission(mode));
    Settings::setValue(prefs::kAllowIme, true);
    prefs::applyProcessEnvironment(environment, mode);
    QCOMPARE(environment.value(variable), QStringLiteral("1"));
  }

  void pairingDisplaysThePeerBeforeTheCodeIsAccepted()
  {
    const Fingerprint local{QCryptographicHash::Sha256, QByteArray(32, 'a')};
    const Fingerprint remote{QCryptographicHash::Sha256, QByteArray(32, 'b')};
    FingerprintDialog first(nullptr, local, FingerprintDialogMode::Server, remote, "omarchy");
    FingerprintDialog second(nullptr, local, FingerprintDialogMode::Server, remote, "MacBook");
    QVERIFY(first.findChild<QLabel *>("description")->text().contains(QStringLiteral("omarchy")));
    QVERIFY(second.findChild<QLabel *>("description")->text().contains(QStringLiteral("MacBook")));
    // The blocks show the whole code, and Return never accepts it.
    QStringList code;
    for (const auto *block : first.findChildren<QLabel *>("pairingBlock")) code.append(block->text());
    QCOMPARE(code.size(), 3);
    QCOMPARE(code.join(u'-'), Fingerprint::pairingCode(local, remote));
    for (const auto *option : first.findChildren<QPushButton *>())
      QCOMPARE(option->isDefault(), option->objectName() == QStringLiteral("danger"));
  }

  void unknownDevicesCannotOpenThePairingDialog()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("windows-office"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    MainWindow window;
    window.show();
    auto *product = window.findChild<ProductView *>();
    QVERIFY(product);
    auto *notice = product->findChild<QLabel *>("pairingNotice");
    QVERIFY(notice && !notice->isVisible());

    const auto stranger = QString(64, u'a') + QStringLiteral(" laptop");
    bool prompted = false;
    const auto expectDialog = [&prompted](auto action) {
      prompted = false;
      QTimer::singleShot(0, qApp, [&prompted] {
        if (auto *dialog = qobject_cast<FingerprintDialog *>(QApplication::activeModalWidget())) {
          prompted = true;
          dialog->reject();
        }
      });
      action();
      QCoreApplication::processEvents();
    };
    expectDialog([&] { window.handlePeerFingerprint(stranger); });
    QVERIFY(!prompted);
    QVERIFY(notice->isVisible());
    QVERIFY(notice->text().contains("laptop"));

    // Reviewing the notice shows the code. Rejecting it silences the device.
    auto *review = button(*product, QStringLiteral("核对配对码…"));
    QVERIFY(review);
    expectDialog([&] { review->click(); });
    QVERIFY(prompted);
    QVERIFY(!notice->isVisible());
    window.handlePeerFingerprint(stranger);
    QVERIFY(!notice->isVisible());

    const auto other = QString(64, u'b') + QStringLiteral(" tablet");
    window.handlePeerFingerprint(other);
    QVERIFY(notice->isVisible());
    auto *ignore = button(*product, QStringLiteral("忽略"));
    QVERIFY(ignore);
    ignore->click();
    window.handlePeerFingerprint(other);
    QVERIFY(!notice->isVisible());

    // While the user is adding a device, the code appears by itself.
    auto *add = button(*product, QStringLiteral("添加设备"));
    QVERIFY(add);
    bool paired = false;
    QTimer::singleShot(0, qApp, [&] {
      auto *adding = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      expectDialog([&] { window.handlePeerFingerprint(stranger); });
      paired = prompted;
      if (adding) adding->reject();
    });
    add->click();
    QVERIFY(paired);
    window.handlePeerFingerprint(QString(64, u'c') + QStringLiteral(" phone"));
    QVERIFY(notice->isVisible());
  }

  void emptyHostLayoutSurvivesRepeatedConnections()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("windows-office"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    MainWindow window;
    auto *product = window.findChild<ProductView *>();
    QVERIFY(product);
    QVERIFY(window.serverConfig().computerExists("windows-office"));
    auto *grid = product->findChild<ComputerSetupView *>("topology");
    QVERIFY(grid && grid->model());
    auto *model = grid->model();
    QCOMPARE(model->index(model->rowCount() / 2, model->columnCount() / 2).data().toString(),
             QStringLiteral("windows-office"));
    QCOMPARE(window.serverConfig().numComputers(), 1);
    for (int i = 0; i < 6; ++i) product->addScreen("omarchy");
    product->addScreen("Omarchy");
    product->addScreen("MacBook");
    QCOMPARE(window.serverConfig().numComputers(), 3);
    QVERIFY(window.serverConfig().allScreensReachable());
    const ServerConfig restored;
    QCOMPARE(restored.numComputers(), 3);
    QVERIFY(restored.allScreensReachable());
  }

  void legacyLayoutDraftAppliesWithADetachedScreen()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto path = profile.filePath("profile.ini");
    Settings::setSettingsFile(path);
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("controller"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    const auto draft = path + ".layout-draft.json";
    const auto client = QStringLiteral("omarchy");
    {
      MainWindow window;
      auto *product = window.findChild<ProductView *>();
      QVERIFY(product);
      product->addScreen(client);
      auto *grid = product->findChild<ComputerSetupView *>("topology");
      QVERIFY(grid && grid->model());
      auto *model = grid->model();
      const auto row = model->rowCount() / 2;
      const auto column = model->columnCount() / 2;
      const auto adjacent = model->index(row, column - 1);
      QCOMPARE(adjacent.data().toString(), client);
      const auto columns = model->columnCount();
      QJsonArray baseline;
      for (const auto &screen : std::as_const(window.serverConfig()).computers())
        baseline.append(screen.name());
      auto edited = baseline;
      edited.replace(row * columns + column - 1, QString{});
      edited.replace(row * columns + column - 2, client);
      QFile legacy(draft);
      QVERIFY(legacy.open(QIODevice::WriteOnly));
      QVERIFY(legacy.write(QJsonDocument(QJsonObject{{"columns", columns}, {"baseline", baseline}, {"positions", edited}})
                               .toJson(QJsonDocument::Compact)) > 0);
    }

    Settings::setSettingsFile(profile.filePath("other.ini"));
    Settings::setSettingsFile(path);
    MainWindow reopened;
    auto *grid = reopened.findChild<ComputerSetupView *>("topology");
    QVERIFY(grid && grid->model());
    auto *model = grid->model();
    const auto row = model->rowCount() / 2;
    const auto column = model->columnCount() / 2;
    const auto detached = model->index(row, column - 2);
    QCOMPARE(detached.data().toString(), client);
    QTRY_VERIFY(!QFile::exists(draft));
    const ServerConfig migrated;
    QVERIFY(!migrated.allScreensReachable());
    QCOMPARE(migrated.computers().at(row * model->columnCount() + column - 2).name(), client);
    const auto joined = model->moveComputer(detached, -1, 2);
    QCOMPARE(joined.data().toString(), client);
    QTRY_VERIFY(reopened.serverConfig().allScreensReachable());
    const ServerConfig saved;
    QVERIFY(saved.allScreensReachable());
    QCOMPARE(saved.computers().at((row - 1) * model->columnCount() + column).name(), client);
  }

  void layoutCardsShowTheReceivingDeviceAndGrayOfflineDevices()
  {
    ComputerList computers(3);
    computers.resize(3);
    computers[0] = Computer(QStringLiteral("Primary"));
    computers[1] = Computer(QStringLiteral("Desk"));
    computers[2] = Computer(QStringLiteral("Laptop"));
    ComputerSetupModel model(computers, 3, 1);
    deskskim::WorkbenchState state;
    ComputerSetupView grid(nullptr);
    grid.setModel(&model);
    grid.setProperty("primary", QStringLiteral("Primary"));
    grid.setProperty("localAddress", QStringLiteral("192.0.2.10"));
    grid.setProperty("running", true);
    grid.setProperty("known", QStringList{QStringLiteral("Desk"), QStringLiteral("Laptop")});
    ProductView::styleLayoutGrid(grid, &state);
    const auto updateState = [&state](bool receiving, const QString &mode) {
      return state.update({{"version", 1}, {"focus", "Desk"}, {"microphoneMode", mode},
                           {"devices", QJsonArray{
                             QJsonObject{{"name", "Primary"}, {"primary", true}, {"input", true}},
                             QJsonObject{{"name", "Desk"}, {"input", true}, {"receivingAudio", receiving}, {"address", "192.0.2.11"}},
                             QJsonObject{{"name", "Laptop"}, {"input", false}}}}});
    };
    const auto paint = [&](int column) {
      QImage image(160, 70, QImage::Format_RGB32);
      image.fill(Qt::white);
      QPainter painter(&image);
      QStyleOptionViewItem option;
      option.rect = image.rect();
      grid.itemDelegate()->paint(&painter, option, model.index(0, column));
      painter.end();
      return image;
    };
    QVERIFY(updateState(true, QStringLiteral("follow")));
    namespace prefs = deskskim::product;
    const auto count = [](const QImage &image, const QRect &area, const QColor &color) {
      int pixels = 0;
      for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x)
          pixels += image.pixelColor(x, y) == color;
      return pixels;
    };
    const QPoint fill(120, 14);
    const QRect microphone(132, 34, 18, 18);
    const auto live = prefs::themeColor(u"live");
    QCOMPARE(paint(0).pixelColor(fill), prefs::themeColor(u"panel"));
    QCOMPARE(paint(1).pixelColor(fill), prefs::themeColor(u"live-wash"));
    QCOMPARE(paint(2).pixelColor(fill), QColor(Qt::white)); // the desk shows through
    QVERIFY(count(paint(1), microphone, live) > 0);
    QCOMPARE(count(paint(0), microphone, live), 0);
    QVERIFY(updateState(true, QStringLiteral("off")));
    QCOMPARE(count(paint(1), microphone, live), 0);
    QVERIFY(updateState(false, QStringLiteral("follow")));
    QCOMPARE(count(paint(1), microphone, live), 0);

    // The shared edge is green only while both sides are online.
    const QRect leftEdge(0, 20, 2, 20);
    QVERIFY(count(paint(1), leftEdge, prefs::themeColor(u"live-fill")) > 0);
    QCOMPARE(count(paint(2), leftEdge, prefs::themeColor(u"live-fill")), 0);

    grid.show();
    for (const auto &item : {std::pair{0, QStringLiteral("192.0.2.10")},
                             std::pair{1, QStringLiteral("192.0.2.11")},
                             std::pair{2, QStringLiteral("IP 地址 · 未获取")}}) {
      const auto index = model.index(0, item.first);
      QStyleOptionViewItem option;
      option.rect = grid.visualRect(index);
      const auto cursor = option.rect.center();
      QHelpEvent help(QEvent::ToolTip, cursor, grid.viewport()->mapToGlobal(cursor));
      QVERIFY(grid.itemDelegate()->helpEvent(&help, &grid, option, index));
      QVERIFY(QToolTip::text().contains(item.second));
    }
    QToolTip::hideText();
  }

  void showsVersionInBothRolesAndPermissionsForTheSelectedScreen()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Security::TlsEnabled, false);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("controller"));

    for (const auto role : {Settings::CoreMode::Server, Settings::CoreMode::Client}) {
      Settings::setValue(Settings::Core::CoreMode, role);
      MainWindow window;
      window.show();
      auto *view = window.findChild<ProductView *>();
      QVERIFY(view);
      const auto *version = view->findChild<QLabel *>(QStringLiteral("productVersion"));
      view->selectPage(ProductView::Preferences);
      QVERIFY(version && version->isVisible());
      QCOMPARE(version->text(), QStringLiteral("DeskSkim ") + QString::fromLatin1(kDisplayVersion));
      const auto buttons = view->findChildren<QPushButton *>();
      for (const auto &title : {ProductView::tr("使用帮助"), ProductView::tr("关于 DeskSkim")}) {
        QVERIFY(std::any_of(buttons.cbegin(), buttons.cend(), [&title](const auto *button) {
          return button->isVisible() && button->text() == title;
        }));
      }
      view->selectPage(ProductView::Diagnostics);
      QVERIFY(!version->isVisible());
      for (const auto &title : {ProductView::tr("使用帮助"), ProductView::tr("关于 DeskSkim")}) {
        QVERIFY(std::none_of(buttons.cbegin(), buttons.cend(), [&title](const auto *button) {
          return button->isVisible() && button->text() == title;
        }));
      }
      AboutDialog about(&window);
      const auto *icon = about.findChild<QLabel *>(QStringLiteral("lblIcon"));
      QVERIFY(icon && !icon->pixmap().isNull());
      const auto expectedIcon = ProductView::applicationIcon().pixmap(icon->size()).toImage();
      QCOMPARE(icon->pixmap().toImage(), expectedIcon);
      QCOMPARE(about.windowIcon().pixmap(icon->size()).toImage(), expectedIcon);
      const auto *description = about.findChild<QLabel *>(QStringLiteral("lblDescription"));
      QVERIFY(description);
      QVERIFY(!description->wordWrap());
      QVERIFY(about.minimumWidth() >= 400);
      QCOMPARE(description->text(), AboutDialog::tr("跨设备键鼠共享与文件传输"));
      const auto *project = about.findChild<QLabel *>(QStringLiteral("linkProject"));
      QVERIFY(project && project->text().contains(QStringLiteral("https://github.com/jacksonlin-infra/deskskim")));
      QVERIFY(!about.findChild<QLabel *>(QStringLiteral("lblCopyright")));
      QVERIFY(!about.findChild<QLabel *>(QStringLiteral("lblImportantDevs")));
      auto *licenses = about.findChild<QPushButton *>(QStringLiteral("btnLicenses"));
      QVERIFY(licenses);
      QString noticeText;
      QTimer::singleShot(0, &about, [&] {
        auto *noticeDialog = about.findChild<QDialog *>(QStringLiteral("openSourceNotices"));
        if (noticeDialog) {
          const auto *notices = noticeDialog->findChild<QTextBrowser *>(QStringLiteral("licenseNotices"));
          if (notices) noticeText = notices->toPlainText();
          noticeDialog->accept();
        } else if (auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
          modal->reject();
        }
      });
      licenses->click();
      QVERIFY(noticeText.contains(QStringLiteral("GNU GPL v2")));
      QVERIFY(noticeText.contains(QStringLiteral("Chris Schoeneman")));
      QVERIFY(noticeText.contains(QStringLiteral("KDE Breeze")));
      view->selectPage(ProductView::Devices);

      if (role == Settings::CoreMode::Server) {
        view->addScreen("omarchy");
        auto *grid = view->findChild<ComputerSetupView *>(QStringLiteral("topology"));
        QVERIFY(grid && grid->model());
        grid->setCurrentIndex(grid->model()->index(grid->model()->rowCount() / 2, grid->model()->columnCount() / 2 - 1));
        QCOMPARE(view->m_deviceName->text(), QStringLiteral("omarchy"));
        QVERIFY(view->m_deviceName->isVisible());
        for (const auto &capability : view->m_capabilities) {
          QVERIFY(capability.detail->isVisible());
          QCOMPARE(capability.detail->text(), QStringLiteral("连接后可用"));
        }
        const auto comboBoxes = view->findChildren<QComboBox *>();
        QVERIFY(std::none_of(comboBoxes.cbegin(), comboBoxes.cend(), [](const auto *combo) {
          return combo->accessibleName() == QStringLiteral("正在查看的设备");
        }));
      }
    }
  }

  void devicePageExplainsWhatEachComputerCanDo()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Studio-PC"));
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    Settings::setValue(Settings::Security::ClipboardChannel, true);
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));

    MainWindow window;
    auto &core = window.m_coreProcess;
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    auto *view = window.m_product;
    view->addScreen(QStringLiteral("MacBook"));
    view->addScreen(QStringLiteral("omarchy"));
    window.resize(1120, 800);
    window.show();

    const auto share = [&](const QString &focus, bool omarchy) {
      window.m_workbenchSnapshot = QJsonObject{{"version", 1}, {"focus", focus}, {"microphoneMode", "follow"},
        {"devices", QJsonArray{
          QJsonObject{{"name", "Studio-PC"}, {"primary", true}, {"input", true}},
          QJsonObject{{"name", "MacBook"}, {"input", true}, {"clipboard", true}, {"capture", true}, {"microphone", true},
                      {"receivingAudio", focus == "MacBook"}, {"lock", true}, {"address", "192.0.2.11"}},
          QJsonObject{{"name", "omarchy"}, {"input", omarchy}, {"clipboard", omarchy}, {"address", "192.0.2.12"}}}}};
      view->refresh();
    };
    const auto select = [&](const QString &name) {
      const auto *model = view->m_layoutGrid->model();
      for (int row = 0; row < model->rowCount(); ++row)
        for (int column = 0; column < model->columnCount(); ++column)
          if (model->index(row, column).data().toString() == name)
            view->m_layoutGrid->setCurrentIndex(model->index(row, column));
    };
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    const auto capture = [&](const QString &file) {
      QCoreApplication::processEvents();
      if (!screenshots.isEmpty())
        QVERIFY(window.grab().save(QDir(screenshots).filePath(file)));
    };
    const auto detail = [&](ProductView::CapabilityId id) { return view->m_capabilities[id].detail->text(); };

    core.setProcessState(deskflow::core::ProcessState::Started);
    share(QStringLiteral("MacBook"), true);
    select(QStringLiteral("MacBook"));
    QCOMPARE(view->m_focusName->text(), QStringLiteral("MacBook"));
    QVERIFY(view->m_returnHome->isVisible());
    QCOMPARE(view->m_service->text(), QStringLiteral("共享中，2 台已连接"));
    QCOMPARE(view->m_microphoneState->text(), QStringLiteral("麦克风发送到 MacBook"));
    QCOMPARE(detail(ProductView::Pointer), QStringLiteral("已连接"));
    QCOMPARE(detail(ProductView::Microphone), QStringLiteral("可以接收"));
    QVERIFY(!view->m_offlineNotice->isVisible());
    capture(QStringLiteral("devices-light.png"));

    // A missing permission names the computer and the page where it is granted.
    select(QStringLiteral("omarchy"));
    QCOMPARE(detail(ProductView::Lock), QStringLiteral("未允许。在 omarchy 的「设置 → 权限」中开启。"));
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    view->refresh();
    QCOMPARE(detail(ProductView::Lock), QStringLiteral("本机未允许。在「设置 → 权限」中开启。"));
    Settings::setValue(Settings::Security::ExtensionChannel, true);

    share(QStringLiteral("Studio-PC"), false);
    QCOMPARE(view->m_focusName->text(), QStringLiteral("本机"));
    QVERIFY(!view->m_returnHome->isVisible());
    QVERIFY(view->m_offlineNotice->isVisible());
    QCOMPARE(view->m_offlineTitle->text(), QStringLiteral("omarchy 已断开"));
    QCOMPARE(detail(ProductView::Lock), QStringLiteral("连接后可用"));
    Settings::setValue(prefs::kAppearance, QStringLiteral("dark"));
    view->applyTheme();
    QVERIFY(window.styleSheet().contains(prefs::themeColor(u"ground").name()));
    QCOMPARE(prefs::themeColor(u"ground"), QColor("#171e25"));
    capture(QStringLiteral("devices-dark.png"));
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    view->applyTheme();

    share(QStringLiteral("omarchy"), true);
    QVERIFY(!view->m_offlineNotice->isVisible());
    window.resize(window.minimumSize());
    capture(QStringLiteral("devices-narrow.png"));
    QCOMPARE(window.size(), window.minimumSize());
    QVERIFY(!view->m_service->isVisible());

    core.setProcessState(deskflow::core::ProcessState::Stopped);
    window.resize(1120, 800);
    view->refresh();
    QVERIFY(!view->m_offlineNotice->isVisible());
    QVERIFY(!view->m_toggleMic->isVisible());
    QVERIFY(view->m_focus->isVisible() && !view->m_focusName->isVisible() && !view->m_service->isVisible());
    capture(QStringLiteral("devices-stopped.png"));
  }

  // Renders every page in every state of the interface design, to compare them side by side.
  void rendersEveryStateOfTheDesign()
  {
    const QDir output(qEnvironmentVariable("DESKSKIM_DESIGN_SCREENSHOTS"));
    if (qEnvironmentVariableIsEmpty("DESKSKIM_DESIGN_SCREENSHOTS"))
      QSKIP("Set DESKSKIM_DESIGN_SCREENSHOTS to a folder");
    namespace prefs = deskskim::product;
    using Started = deskflow::core::ProcessState;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    const int caps = deskskim::peer::sendFiles | deskskim::peer::receiveFiles;
    QJsonObject state;
    QLocalServer server;
    const auto listen = [&] {
      server.close();
      QVERIFY(server.listen(prefs::peerSocketName()));
    };
    connect(&server, &QLocalServer::newConnection, &server, [&] {
      auto *client = server.nextPendingConnection();
      connect(client, &QLocalSocket::readyRead, client, [&, client] {
        if (!client->canReadLine()) return;
        client->readLine();
        client->write(deskskim::peer::line(state));
        client->disconnectFromServer();
      });
    });
    const auto row = [&](const QString &name, const QString &os, bool online, const QString &mode) {
      return QJsonObject{{"name", name}, {"os", os}, {"caps", caps}, {"fileMode", mode}, {"links", online}, {"offline", !online}};
    };
    const auto prepare = [&](const QString &name, Settings::CoreMode mode, const QString &self) {
      Settings::setSettingsFile(profile.filePath(name + "/profile.ini"));
      Settings::setStateFile(profile.filePath(name + "/state.ini"));
      Settings::setValue(Settings::Core::CoreMode, mode);
      Settings::setValue(Settings::Core::ComputerName, self);
      Settings::setValue(Settings::Security::TlsEnabled, true);
      Settings::setValue(Settings::Security::ExtensionChannel, true);
      Settings::setValue(Settings::Security::ClipboardChannel, true);
      Settings::setValue(prefs::kAllowCapture, true);
      Settings::setValue(prefs::kFiles, true);
      Settings::setValue(prefs::kAllowLock, true);
      Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
      const auto now = QDateTime::currentDateTime();
      const QDir history(prefs::peerDataDirectory());
      int index = 0;
      const auto record = [&](const QString &file, const QString &peer, const char *direction, qint64 size, int age, const QString &status) {
        QVERIFY(deskskim::peer::writeObject(history.filePath(QStringLiteral("history/%1.json").arg(index++)),
          {{"name", file}, {"peer", peer}, {"direction", direction}, {"total", size},
           {"time", now.addSecs(-age).toMSecsSinceEpoch()}, {"status", status},
           {"path", direction == QByteArray("in") ? Settings::settingsFile() : QString{}}}));
      };
      QApplication::clipboard()->setText(QStringLiteral("https://example.com/"));
      const auto other = mode == Settings::CoreMode::Server ? QStringLiteral("MacBook") : QStringLiteral("Studio-PC");
      record(QStringLiteral("报价单-12月.pdf"), other, "in", 1887437, 600, QStringLiteral("已保存"));
      record(QStringLiteral("screenshot-0031.png"), QStringLiteral("omarchy"), "out", 657408, 2220, QStringLiteral("已送达"));
      record(QStringLiteral("build-log.txt"), QStringLiteral("omarchy"), "out", 73728, 90000, QStringLiteral("对方已离线"));
    };
    QPointer<MainWindow> shown;
    const auto shoot = [&](const QString &name, QWidget *widget = nullptr) {
      QTest::qWait(450);
#ifdef Q_OS_MACOS
      shown->m_product->m_accessibilityNotice->hide();
#endif
      shown->m_product->m_returnHome->setEnabled(true);
      shown->m_product->m_toggleMic->setEnabled(true);
      QTest::qWait(30);
      auto image = shown->grab();
      if (widget) {
        QPainter painter(&image);
        painter.fillRect(QRect(QPoint(), shown->size()), QColor(15, 25, 35, 90));
        painter.drawPixmap((shown->width() - widget->width()) / 2, (shown->height() - widget->height()) / 2, widget->grab());
      }
      QVERIFY(image.save(output.filePath(name + ".png")));
    };
    const auto shootDialog = [&](const QString &name, const std::function<void()> &open) {
      QTimer::singleShot(200, qApp, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        shoot(name, dialog);
        dialog->reject();
      });
      open();
    };

    prepare(QStringLiteral("roles"), Settings::CoreMode::None, QStringLiteral("Studio-PC"));
    {
      MainWindow window;
      shown = &window;
      window.resize(1080, 740);
      window.show();
      shoot(QStringLiteral("roles"));
    }

    const auto file = [](qint64 bytes) {
      return QJsonObject{{"name", "demo-recording.mov"}, {"peer", "MacBook"}, {"direction", "out"},
                         {"stage", "sending"}, {"bytes", bytes}, {"total", 190000000}};
    };
    // ---- controller
    {
      prepare(QStringLiteral("host"), Settings::CoreMode::Server, QStringLiteral("Studio-PC"));
      listen();
      const Fingerprint mac{QCryptographicHash::Sha256, QByteArray(32, 'm')}, linux{QCryptographicHash::Sha256, QByteArray(32, 'l')};
      const auto id = [](const Fingerprint &print) { return QString::fromLatin1(print.data.toHex()); };
      Settings::setValue("deskskimProduct/pairedClients", QVariantMap{{id(mac), "MacBook"}, {id(linux), "omarchy"}});
      state = {{"self", "pc"}, {"host", "pc"}, {"devices", QJsonObject{
        {"mac", row("MacBook", "macOS", true, "confirm")}, {"linux", row("omarchy", "Omarchy", true, "direct")}}}};
      MainWindow window;
      shown = &window;
      auto &core = window.m_coreProcess;
      const auto stop = qScopeGuard([&] { core.setProcessState(Started::Stopped); });
      auto *view = window.m_product;
      QVERIFY(FingerprintDatabase::updateTrusted(window.trustedFingerprintDatabase(), mac, true));
      QVERIFY(FingerprintDatabase::updateTrusted(window.trustedFingerprintDatabase(), linux, true));
      view->addScreen(QStringLiteral("MacBook"));
      view->addScreen(QStringLiteral("omarchy"));
      window.resize(1080, 740);
      window.show();
      view->m_lanAddress = QStringLiteral("192.168.1.20");
      const auto select = [&](const QString &name) {
        const auto *model = view->m_layoutGrid->model();
        for (int line = 0; line < model->rowCount(); ++line)
          for (int column = 0; column < model->columnCount(); ++column)
            if (model->index(line, column).data().toString() == name)
              view->m_layoutGrid->setCurrentIndex(model->index(line, column));
      };
      const auto share = [&](const QString &focus, bool omarchy) {
        window.m_workbenchSnapshot = QJsonObject{{"version", 1}, {"focus", focus}, {"microphoneMode", "follow"},
          {"devices", QJsonArray{
            QJsonObject{{"name", "Studio-PC"}, {"primary", true}, {"input", true}},
            QJsonObject{{"name", "MacBook"}, {"input", true}, {"clipboard", true}, {"capture", true}, {"microphone", true},
                        {"receivingAudio", focus == "MacBook"}, {"lock", true}, {"address", "192.168.1.21"}},
            QJsonObject{{"name", "omarchy"}, {"input", omarchy}, {"clipboard", omarchy}, {"capture", omarchy}, {"address", "192.168.1.22"}}}}};
        view->refresh();
      };
      Action next;
      next.setType(static_cast<int>(Action::Type::switchToNextComputer));
      KeySequence keys;
      keys.appendKey(Qt::Key_Control, Qt::ControlModifier);
      keys.appendKey(Qt::Key_N, Qt::ControlModifier);
      Hotkey rule;
      rule.setKeySequence(keys);
      rule.addAction(next);
      auto rules = std::as_const(window.m_serverConfig).hotkeys();
      rules.append(rule);
      view->saveHotkeys(rules);
      core.setProcessState(Started::Started);
      view->recordEvent("sharingStarted", {});
      view->recordEvent("connected", "omarchy");
      view->recordEvent("connected", "MacBook");
      view->recordEvent("focus", "MacBook", "Studio-PC");
      share(QStringLiteral("MacBook"), true);
      select(QStringLiteral("MacBook"));
      shoot(QStringLiteral("host-devices"));
      select(QStringLiteral("omarchy"));
      shoot(QStringLiteral("host-devices-omarchy"));
      select(QStringLiteral("Studio-PC"));
      shoot(QStringLiteral("host-devices-self"));
      Settings::setValue(prefs::kAppearance, QStringLiteral("dark"));
      view->applyTheme();
      select(QStringLiteral("MacBook"));
      shoot(QStringLiteral("host-dark"));
      Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
      view->applyTheme();
      shootDialog(QStringLiteral("dlg-add"), [&] { view->addDevice(); });
      shootDialog(QStringLiteral("dlg-more"), [&] { view->showDeviceOptions(); });
      shootDialog(QStringLiteral("dlg-role"), [&] { button(*view, QStringLiteral("更换角色"))->click(); });
      shootDialog(QStringLiteral("dlg-pair"), [&] {
        FingerprintDialog dialog(&window, {QCryptographicHash::Sha256, QByteArray(32, 'a')}, FingerprintDialogMode::Server,
                                 {QCryptographicHash::Sha256, QByteArray(32, 'b')}, "MacBook");
        dialog.exec();
      });
      shootDialog(QStringLiteral("dlg-paired"), [&] { view->managePairedDevices(); });

      view->selectPage(ProductView::Files);
      state["transfer"] = file(118000000);
      shoot(QStringLiteral("host-files"));
      state["fileReceipt"] = QJsonObject{{"id", "r"}, {"key", "r"}, {"name", "报价单-12月.pdf"}, {"peer", "MacBook"},
                                         {"stage", "waiting"}, {"total", 1887437}};
      shoot(QStringLiteral("host-files-in"));
      state.remove("transfer");
      state.remove("fileReceipt");
      view->selectPage(ProductView::Controller);
      shoot(QStringLiteral("host-keys"));
      shootDialog(QStringLiteral("dlg-rules"), [&] { view->editShortcutRules(); });
      view->m_shortcuts[ProductView::ImeShortcut].edit->click();
      shoot(QStringLiteral("host-keys-recording"));
      view->setRecording(ProductView::ImeShortcut, false);
      for (const auto &[page, name] : {std::pair{ProductView::Preferences, "general"}, {ProductView::Permissions, "perm"},
             {ProductView::Audio, "mic"}, {ProductView::ServerSettings, "edge"},
             {ProductView::Diagnostics, "log"}, {ProductView::Advanced, "adv"}}) {
        view->selectPage(page);
        shoot(QStringLiteral("host-") + name);
      }
      view->selectPage(ProductView::Permissions);
      view->m_shareClipboard->click();
      shoot(QStringLiteral("host-re"));
      view->m_shareClipboard->click();
      view->selectPage(ProductView::Devices);
      Settings::setValue(Settings::Server::EnableSwitchDelay, true);
      view->selectPage(ProductView::ServerSettings);
      shoot(QStringLiteral("host-edge-delay"));
      Settings::setValue(Settings::Server::EnableSwitchDelay, false);
      view->selectPage(ProductView::Devices);
      state["devices"] = QJsonObject{{"mac", row("MacBook", "macOS", true, "confirm")}, {"linux", row("omarchy", "", false, "direct")}};
      view->recordEvent("disconnected", "omarchy");
      share(QStringLiteral("Studio-PC"), false);
      select(QStringLiteral("omarchy"));
      shoot(QStringLiteral("host-down"));
      core.setProcessState(Started::Stopped);
      view->refresh();
      select(QStringLiteral("MacBook"));
      shoot(QStringLiteral("host-stopped"));
      core.setProcessState(Started::Started);
      window.resize(820, 740);
      share(QStringLiteral("MacBook"), true);
      shoot(QStringLiteral("host-narrow"));
      window.resize(window.minimumSize());
      view->selectPage(ProductView::Preferences);
      shoot(QStringLiteral("host-narrow-settings"));
    }

    // ---- controlled computer
    {
      prepare(QStringLiteral("client"), Settings::CoreMode::Client, QStringLiteral("MacBook"));
      listen();
      Settings::setValue(Settings::Client::RemoteHost, QStringLiteral("192.168.1.20"));
      Settings::setValue(deskskim::product::kAudioOutput, QStringLiteral("BlackHole2ch_UID"));
      state = {{"self", "mac"}, {"host", "pc"}, {"devices", QJsonObject{
        {"pc", row("Studio-PC", "Windows", true, "confirm")}, {"linux", row("omarchy", "Omarchy", true, "direct")}}}};
      MainWindow window;
      shown = &window;
      auto &core = window.m_coreProcess;
      const auto stop = qScopeGuard([&] { core.setProcessState(Started::Stopped); });
      auto *view = window.m_product;
      window.resize(1080, 740);
      window.show();
      core.setProcessState(Started::Started);
      core.setConnectionState(deskflow::core::ConnectionState::Connected);
      // The core touches this file while sound arrives.
      QTimer sound;
      connect(&sound, &QTimer::timeout, &window, [] {
        QFile pulse(Settings::settingsFile() + ".audio-active");
        if (pulse.open(QIODevice::WriteOnly)) pulse.write("1");
      });
      sound.start(200);
      QTest::qWait(1200);
      view->refresh();
      shoot(QStringLiteral("client-devices"));
      view->selectPage(ProductView::Files);
      shoot(QStringLiteral("client-files"));
      for (const auto &[page, name] : {std::pair{ProductView::Preferences, "general"}, {ProductView::Permissions, "perm"},
             {ProductView::Audio, "mic"}, {ProductView::Scrolling, "scroll"}, {ProductView::Diagnostics, "log"},
             {ProductView::Advanced, "adv"}}) {
        view->selectPage(page);
        shoot(QStringLiteral("client-") + name);
      }
      view->selectPage(ProductView::Devices);
      sound.stop();
      core.setConnectionState(deskflow::core::ConnectionState::Disconnected);
      view->refresh();
      shoot(QStringLiteral("client-down"));
      core.setProcessState(Started::Stopped);
      view->refresh();
      shoot(QStringLiteral("client-stopped"));
    }
  }

  void controllerDefaultsRespectSavedChoices()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    ServerConfig config;
    const auto &keys = std::as_const(config).hotkeys();
    QCOMPARE(keys.size(), 2);
    QCOMPARE(keys.at(0).keySequence().toString().toLower(), QStringLiteral("control+alt+l"));
    QCOMPARE(keys.at(0).actions().constFirst().type(), static_cast<int>(Action::Type::lockGroup));
    QCOMPARE(keys.at(1).keySequence().toString().toLower(), QStringLiteral("control+alt+s"));
    QCOMPARE(keys.at(1).actions().constFirst().type(), static_cast<int>(Action::Type::captureRegion));
    QProcessEnvironment environment;
    prefs::applyProcessEnvironment(environment, Settings::CoreMode::Server);
    QCOMPARE(environment.value("DESKSKIM_ENABLE_CAPS_GESTURE"), QStringLiteral("1"));
    QVERIFY(prefs::mouseShakeReturnEnabled());
    Settings::setValue(prefs::kHostGestures, false);
    Settings::setValue(prefs::kMouseShakeReturn, false);
    Settings::setValue(prefs::kStartSharingWithApp, true);
    Settings::removeUnknownComputers({});
    prefs::applyProcessEnvironment(environment, Settings::CoreMode::Server);
    QCOMPARE(environment.value("DESKSKIM_ENABLE_CAPS_GESTURE"), QStringLiteral("0"));
    QVERIFY(!prefs::mouseShakeReturnEnabled());
    QVERIFY(Settings::value(prefs::kStartSharingWithApp).toBool());
    config.replaceHotkeys({});
    config.commit();
    const ServerConfig reloaded;
    QVERIFY(reloaded.hotkeys().isEmpty());
  }

  void shortcutsPageShowsKeycapsAndLockScope()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    MainWindow window;
    window.serverConfig().addClient(QStringLiteral("MacBook"));
    window.serverConfig().addClient(QStringLiteral("omarchy"));
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    auto *navigation = button(*view, QStringLiteral("快捷操作"));
    QVERIFY(navigation);
    navigation->click();
    auto *lock = button(*view, QStringLiteral("更改锁定全部设备快捷键"), true);
    auto *capture = button(*view, QStringLiteral("更改区域截图快捷键"), true);
    auto *ime = button(*view, QStringLiteral("更改切换中英文快捷键"), true);
    QVERIFY(lock && capture && ime);
    QCOMPARE(lock->text(), QStringLiteral("更改"));
    QCOMPARE(capture->text(), QStringLiteral("更改"));
    QCOMPARE(ime->text(), QStringLiteral("设置"));
    const auto keycaps = lock->parentWidget()->findChildren<QLabel *>(QStringLiteral("keycap"));
    QCOMPARE(keycaps.size(), 3);
    QVERIFY(std::all_of(keycaps.begin(), keycaps.end(), [](const QLabel *key) {
      return key->isVisible() && !key->text().isEmpty();
    }));

    QCOMPARE(view->m_lockNames.mid(1), QStringList({QStringLiteral("MacBook"), QStringLiteral("omarchy")}));
    const auto included = [&] {
      QList<bool> states;
      for (const auto *control : view->m_lockSwitches) states.append(control->isChecked());
      return states;
    };
    QCOMPARE(included(), QList<bool>({true, true, true}));
    QVERIFY(!view->m_lockSwitches.at(0)->isEnabled() && view->m_lockSwitches.at(1)->isEnabled());
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    if (!screenshots.isEmpty()) {
      QCoreApplication::processEvents();
      QVERIFY(window.grab().save(QDir(screenshots).filePath("shortcuts-light.png")));
    }
    view->m_lockSwitches.at(1)->click();
    QCOMPARE(Settings::value(prefs::kLockExcluded).toStringList(), QStringList{QStringLiteral("MacBook")});
    window.serverConfig().replaceHotkeys({});
    view->refresh();
    QCOMPARE(included(), QList<bool>({true, false, true}));
    QCOMPARE(lock->text(), QStringLiteral("设置"));
    QCOMPARE(capture->text(), QStringLiteral("设置"));
    const auto remaining = lock->parentWidget()->findChildren<QLabel *>(QStringLiteral("keycap"));
    QVERIFY(std::none_of(remaining.begin(), remaining.end(), [](const QLabel *key) { return key->isVisible(); }));
  }

  void firstLaunchAsksForTheRole()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    QCOMPARE(window.coreMode(), Settings::CoreMode::None);
    QVERIFY(view->m_roles->isVisible() && !view->m_shell->isVisible());
    QCoreApplication::processEvents();
    if (const auto directory = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS"); !directory.isEmpty())
      QVERIFY(window.grab().save(QDir(directory).filePath("native-roles.png")));
    QPushButton *host = nullptr;
    for (auto *option : view->m_roles->findChildren<QPushButton *>())
      if (option->accessibleName() == QStringLiteral("这台电脑")) host = option;
    QVERIFY(host);
    QTest::mouseClick(host, Qt::LeftButton);
    QCOMPARE(window.coreMode(), Settings::CoreMode::Server);
    QVERIFY(!view->m_roles->isVisible() && view->m_shell->isVisible());

    const auto answer = [&](bool change) {
      QTimer::singleShot(0, &window, [change] {
        auto *prompt = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(prompt && prompt->objectName() == QStringLiteral("changeRole"));
        auto *cancel = button(*prompt, QStringLiteral("取消"));
        auto *accept = button(*prompt, QStringLiteral("改成被控"));
        QVERIFY(cancel && accept);
        (change ? accept : cancel)->click();
      });
      button(*view, QStringLiteral("更换角色"))->click();
    };
    answer(false);
    QCOMPARE(window.coreMode(), Settings::CoreMode::Server);
    answer(true);
    QCOMPARE(window.coreMode(), Settings::CoreMode::Client);
  }

  void microphonePageExplainsEachStep()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    QVERIFY(view->m_receiver->isVisible() && !view->m_sender->isVisible());
    QVERIFY(!view->m_receiverApp->isVisible() && !view->m_receiverCheck->isVisible());
    // An output saved by an older version does nothing while the channel is off, so it is not shown as chosen.
    const auto output = view->m_audioOutput->itemData(1).toString();
    Settings::setValue(prefs::kAudioOutput, output);
    view->refresh();
    QCOMPARE(view->m_audioOutput->currentIndex(), 0);
    QCOMPARE(Settings::value(prefs::kAudioOutput).toString(), output);
    const auto before = prefs::coreSettings();
    view->selectAudioOutput(view->m_audioOutput->itemData(1).toString());
    QVERIFY(prefs::coreSettings() != before);
    QVERIFY(view->coreSettingsChanged());
    QCOMPARE(view->m_audioOutput->currentIndex(), 1);
    // Receiving audio opens the channel and nothing else.
    QVERIFY(prefs::extensionPermission(Settings::CoreMode::Client));
    QVERIFY(!Settings::value(Settings::Security::ClipboardChannel).toBool());
    for (const auto &key : {prefs::kAllowCapture, prefs::kFiles, prefs::kAllowLock, prefs::kAllowIme, prefs::kAllowVoice})
      QVERIFY(!Settings::value(key).toBool());
    // Opening the channel for something else must not bring back a microphone chosen earlier.
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    QVERIFY(view->openExtensions());
    view->refresh();
    QCOMPARE(view->m_audioOutput->currentIndex(), 0);
    view->selectAudioOutput(output);
    for (auto *line : {view->m_receiverApp, view->m_receiverCheck}) line->show();
    captureSettingsPage(window, QStringLiteral("native-microphone-client.png"));

    window.setProductRole(Settings::CoreMode::Server);
    view->selectPage(ProductView::Audio);
    QVERIFY(view->m_sender->isVisible() && !view->m_receiver->isVisible());
#ifdef Q_OS_WIN
    QVERIFY(view->m_shareMicrophone->isVisible() && view->m_audioSource->isVisible());
#else
    QVERIFY(!view->m_shareMicrophone->isVisible() && !view->m_audioSource->isVisible());
#endif
    captureSettingsPage(window, QStringLiteral("native-microphone-host.png"));
  }

  void filesThatCannotBeSentSayWhy()
  {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto path = [&folder](const QString &name) { return folder.filePath(name); };
    QFile smallFile(path(QStringLiteral("notes.txt")));
    QVERIFY(smallFile.open(QIODevice::WriteOnly) && smallFile.write("hello") == 5);
    smallFile.close();
    QVERIFY(PeerPanel::unsendable({smallFile.fileName()}).isEmpty());
    QVERIFY(QDir(folder.path()).mkpath(QStringLiteral("DeskSkim.app/Contents/MacOS")));
    QCOMPARE(PeerPanel::unsendable({smallFile.fileName(), path(QStringLiteral("DeskSkim.app"))}),
             QStringLiteral("「DeskSkim.app」不是普通文件，不能发送。"));
    // Sparse, so the test does not write a gigabyte.
    QFile large(path(QStringLiteral("disk.img")));
    QVERIFY(large.open(QIODevice::WriteOnly) && large.resize(deskskim::peer::fileLimit + 1));
    large.close();
    QCOMPARE(PeerPanel::unsendable({large.fileName()}), QStringLiteral("「disk.img」有 1 GB，超过单个文件 1 GB 的上限。"));
    QVERIFY(large.resize(deskskim::peer::fileLimit));
    QVERIFY(PeerPanel::unsendable({large.fileName()}).isEmpty());
#ifdef Q_OS_WIN
    const auto shortcutName = QStringLiteral("shortcut.lnk");
#else
    const auto shortcutName = QStringLiteral("shortcut.txt");
#endif
    QVERIFY(QFile::link(smallFile.fileName(), path(shortcutName)));
    QVERIFY(QFileInfo(path(shortcutName)).isSymLink());
    QCOMPARE(PeerPanel::unsendable({path(shortcutName)}), QStringLiteral("「%1」不是普通文件，不能发送。").arg(shortcutName));
  }

  void receivingVolumeReachesTheReceiver()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    const auto published = [] {
      QFile file(prefs::audioVolumePath());
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    // The core passes the file on to the receiver, which reads it while it runs.
    QCOMPARE(prefs::audioVolume(), 100);
    QProcessEnvironment environment;
    prefs::applyProcessEnvironment(environment, Settings::CoreMode::Client);
    QCOMPARE(environment.value(QStringLiteral("DESKSKIM_AUDIO_VOLUME")), prefs::audioVolumePath());
    QCOMPARE(published(), QByteArray("100"));

    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    view->m_volume->setValue(150);
    QCOMPARE(prefs::audioVolume(), 150);
    QCOMPARE(published(), QByteArray("150"));
    QCOMPARE(view->m_volumeValue->text(), QStringLiteral("150%"));
    Settings::setValue(prefs::kAudioVolume, 900);
    QCOMPARE(prefs::audioVolume(), prefs::kMaxAudioVolume);
    Settings::setValue(prefs::kAudioVolume, QStringLiteral("loud"));
    QCOMPARE(prefs::audioVolume(), 100);
    Settings::setValue(prefs::kAudioVolume, 150);

    // Nothing counts as arriving while the core is not connected, however fresh the file is.
    QFile pulse(Settings::settingsFile() + ".audio-active");
    QVERIFY(pulse.open(QIODevice::WriteOnly) && pulse.write("70") == 2);
    pulse.close();
    QCOMPARE(view->receivedLevel(), -1);
    view->refresh();
    QCOMPARE(view->m_receiverMeter->level(), -1);
    QCOMPARE(view->m_receiverState->text(), QStringLiteral("还没有收到声音"));
    QVERIFY(!view->m_microphoneMeter->isVisible());

    auto *meter = view->m_receiverMeter;
    for (const auto &[given, shown] : {std::pair{-5, -1}, std::pair{0, 0}, std::pair{64, 64}, std::pair{500, 100}}) {
      meter->setLevel(given);
      QCOMPARE(meter->level(), shown);
    }

#ifdef Q_OS_MACOS
    if (deskskim::blackHoleOutputAvailable()) {
      view->selectAudioOutput(view->m_audioOutput->itemData(1).toString());
      view->refresh();
      QVERIFY(view->m_receiverCheck->isVisible() && view->m_receiverVolume->isVisible());
      QVERIFY(view->m_volume->isEnabled());
      QCOMPARE(view->m_volume->value(), 150);
      // Hold the picture still: the view would otherwise read the real activity file again.
      for (auto *timer : view->findChildren<QTimer *>(Qt::FindDirectChildrenOnly))
        if (timer->interval() == 100) timer->stop();
      meter->setLevel(72);
      view->m_receiverState->setText(QStringLiteral("正在收到声音"));
      QTest::qWait(300);
      captureSettingsPage(window, QStringLiteral("native-microphone-receiving.png"));
    }
#endif
  }

  void controlledComputerFollowsThePointer()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("MacSmith"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    QVERIFY(!view->m_pointerHere);
    Q_EMIT core.logLine(QStringLiteral("[2026-12-18T10:00:00] INFO: entering computer"));
    QVERIFY(view->m_pointerHere);
    Q_EMIT core.logLine(QStringLiteral("[2026-12-18T10:00:02] INFO: switching clipboard"));
    QVERIFY(view->m_pointerHere);
    Q_EMIT core.logLine(QStringLiteral("[2026-12-18T10:00:03] INFO: leaving computer"));
    QVERIFY(!view->m_pointerHere);
    // A dropped connection starts again with the pointer on the controller.
    Q_EMIT core.logLine(QStringLiteral("[2026-12-18T10:00:04] INFO: entering computer"));
    Q_EMIT core.connectionStateChanged(deskflow::core::ConnectionState::Disconnected);
    QVERIFY(!view->m_pointerHere);

    // The sidebar names this computer, then its role beside the button that changes it.
    QCOMPARE(view->m_selfName->text(), QStringLiteral("MacSmith"));
    QCOMPARE(view->m_role->text(), QStringLiteral("被控"));
    auto *change = view->findChild<QPushButton *>(QStringLiteral("changeRole"));
    QVERIFY(change && change->isVisible() && change->text() == QStringLiteral("更换角色"));
    const auto top = [](const QWidget *widget) { return widget->mapTo(widget->window(), QPoint()).y(); };
    QVERIFY(top(view->m_selfName) < top(view->m_role));
    QVERIFY(qAbs(top(view->m_role) + view->m_role->height() / 2 - top(change) - change->height() / 2) <= 2);
    QVERIFY(change->mapTo(view, QPoint()).x() > view->m_role->mapTo(view, QPoint()).x());
    QVERIFY(change->geometry().right() < view->m_sidebar->width());

    // A controller ignores the lines; it knows where the pointer is from its own layout.
    window.setProductRole(Settings::CoreMode::Server);
    view = window.m_product;
    Q_EMIT core.logLine(QStringLiteral("INFO: entering computer"));
    QVERIFY(!view->m_pointerHere);
    QCOMPARE(view->m_role->text(), QStringLiteral("主控"));
  }

  void sharingTheMicrophoneOpensTheChannelItNeeds()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::CheckPeers, true);
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    MainWindow window;
    auto *view = window.m_product;
    view->shareMicrophone();
    QVERIFY(prefs::extensionPermission(Settings::CoreMode::Server));
    // The restarted core has to be told again, but not for long.
    QVERIFY(!view->m_microphoneRequest.hasExpired());
    QVERIFY(!Settings::value(Settings::Security::ClipboardChannel).toBool());
    for (const auto &key : {prefs::kAllowCapture, prefs::kFiles, prefs::kAllowLock, prefs::kAllowIme, prefs::kAllowVoice})
      QVERIFY(!Settings::value(key).toBool());
    // With the channel open there is nothing to restart.
    view->m_microphoneRequest = {};
    view->shareMicrophone();
    QVERIFY(view->m_microphoneRequest.hasExpired());
    // Without encryption there is no channel to open.
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    view->shareMicrophone();
    QVERIFY(!Settings::value(Settings::Security::ExtensionChannel).toBool());
  }

  void microphoneChoiceSurvivesCoreRestarts()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    MainWindow window;
    auto *view = window.m_product;
    const auto startMode = [] {
      QProcessEnvironment environment;
      prefs::applyProcessEnvironment(environment, Settings::CoreMode::Server);
      return environment.value(QStringLiteral("DESKSKIM_MICROPHONE_START"));
    };
    QVERIFY(!Settings::value(prefs::kMicrophoneOn).toBool());
    Q_EMIT view->m_toggleMic->clicked(true);
    QVERIFY(Settings::value(prefs::kMicrophoneOn).toBool());
#ifdef Q_OS_WIN
    // A core started after this, for a reconnect or a changed setting, starts with the microphone on.
    QCOMPARE(startMode(), QStringLiteral("follow"));
#endif
    Q_EMIT view->m_toggleMic->clicked(false);
    QVERIFY(!Settings::value(prefs::kMicrophoneOn).toBool());
#ifdef Q_OS_WIN
    QCOMPARE(startMode(), QStringLiteral("off"));
#else
    QVERIFY(startMode().isEmpty());
#endif
  }

  void shortcutRulesAreEditedInOnePlace()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    const auto keys = [](Qt::Key key) {
      KeySequence sequence;
      sequence.appendKey(Qt::Key_Control, Qt::ControlModifier);
      sequence.appendKey(key, Qt::ControlModifier);
      return sequence;
    };
    const auto hotkey = [&](Qt::Key key, const QList<Action> &actions) {
      Hotkey entry;
      entry.setKeySequence(keys(key));
      for (const auto &action : actions) entry.addAction(action);
      return entry;
    };
    Action lock, next, press;
    lock.setType(static_cast<int>(Action::Type::lockGroup));
    next.setType(static_cast<int>(Action::Type::switchToNextComputer));
    next.setActiveOnRelease(true);
    // A rule the list cannot create, limited to one screen.
    press.setType(static_cast<int>(Action::Type::keyDown));
    press.setKeySequence(keys(Qt::Key_P));
    press.setHaveComputers(true);
    press.addComputer(QStringLiteral("omarchy"));
    const HotkeyList original{hotkey(Qt::Key_1, {lock, next}), hotkey(Qt::Key_2, {press})};
    window.m_serverConfig.replaceHotkeys(original);
    view->selectPage(ProductView::Controller);

    const auto list = [](QDialog *dialog, const QString &name) {
      for (auto *control : dialog->findChildren<QPushButton *>())
        if (control->text() == name || control->accessibleName() == name) return control;
      return static_cast<QPushButton *>(nullptr);
    };
    const auto save = [](QDialog *dialog) {
      return dialog->findChild<QPushButton *>(QStringLiteral("primary"));
    };
    const auto open = [&](const std::function<void(QDialog *)> &steps) {
      bool done = false;
      QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->objectName() == QStringLiteral("shortcutRules"));
        steps(dialog);
        done = true;
      });
      view->m_shortcutRules->click();
      QVERIFY(done);
    };
    const auto edit = [&](QDialog *rules, const QString &name, const std::function<void(QDialog *)> &steps) {
      QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->objectName() == QStringLiteral("shortcutRule"));
        steps(dialog);
      });
      auto *control = list(rules, name);
      QVERIFY(control);
      control->click();
      QCoreApplication::processEvents();
    };

    open([&](QDialog *rules) {
      QVERIFY(!list(rules, QStringLiteral("删除 锁定全部设备")));
      QVERIFY(list(rules, QStringLiteral("删除 切到下一块屏幕")));
      // Adding: a used combination is refused, a free one is accepted.
      edit(rules, QStringLiteral("添加规则"), [&](QDialog *rule) {
        QVERIFY(!save(rule)->isEnabled());
        auto *recorder = rule->findChild<QLineEdit *>(QStringLiteral("shortcutRecorder"));
        auto *choice = rule->findChild<QComboBox *>();
        choice->setCurrentIndex(choice->findText(QStringLiteral("切到左边的屏幕")));
        QTest::keyClick(recorder, Qt::Key_1, kControl);
        QVERIFY(!save(rule)->isEnabled());
        QTest::keyClick(recorder, Qt::Key_3, kControl);
        QVERIFY(save(rule)->isEnabled());
        save(rule)->click();
      });
      QVERIFY(list(rules, QStringLiteral("删除 切到左边的屏幕")));
      // Moving one action keeps the other one and its release trigger.
      edit(rules, QStringLiteral("更改切到下一块屏幕快捷键"), [&](QDialog *rule) {
        QTest::keyClick(rule->findChild<QLineEdit *>(QStringLiteral("shortcutRecorder")), Qt::Key_4, kControl);
        save(rule)->click();
      });
      if (const auto directory = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS"); !directory.isEmpty())
        QVERIFY(rules->grab().save(QDir(directory).filePath("native-shortcut-rules.png")));
      save(rules)->click();
    });
    Action left;
    left.setType(static_cast<int>(Action::Type::switchInDirection));
    const HotkeyList expected{hotkey(Qt::Key_1, {lock}), original.at(1), hotkey(Qt::Key_3, {left}),
                              hotkey(Qt::Key_4, {next})};
    QCOMPARE(std::as_const(window.m_serverConfig).hotkeys(), expected);

    // Looking at a rule the list cannot create leaves it untouched, and cancelling drops a removal.
    open([&](QDialog *rules) {
      for (auto *control : rules->findChildren<QPushButton *>())
        if (control->accessibleName().startsWith(QStringLiteral("更改按住"))) {
          QTimer::singleShot(0, &window, [&] { save(qobject_cast<QDialog *>(QApplication::activeModalWidget()))->click(); });
          control->click();
          break;
        }
      QCoreApplication::processEvents();
      list(rules, QStringLiteral("删除 切到左边的屏幕"))->click();
      QCoreApplication::processEvents();
      rules->reject();
    });
    QCOMPARE(std::as_const(window.m_serverConfig).hotkeys(), expected);

    Settings::setValue(Settings::Server::ExternalConfig, true);
    view->refresh();
    QVERIFY(!view->m_shortcutRules->isEnabled());
  }

  void menusHaveNoRiskyShortcuts()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    MainWindow window;
    for (const auto *action : window.findChildren<QAction *>())
      for (const auto &shortcut : action->shortcuts())
        QVERIFY(shortcut != QKeySequence(QStringLiteral("Ctrl+S")) && shortcut != QKeySequence(QStringLiteral("Ctrl+T")));
    auto *tray = window.findChild<QSystemTrayIcon *>();
    QVERIFY(tray && tray->contextMenu());
    Q_EMIT tray->contextMenu()->aboutToShow();
    QStringList names;
    for (const auto *action : tray->contextMenu()->actions()) names.append(action->text());
    for (const auto &name : {QStringLiteral("开始共享"), QStringLiteral("设备"), QStringLiteral("文件"),
                             QStringLiteral("权限"), QStringLiteral("诊断")})
      QVERIFY2(names.contains(name), qPrintable(name));
    const auto icon = window.windowIcon().pixmap(32, 32).toImage();
    QEvent palette(QEvent::PaletteChange);
    QCoreApplication::sendEvent(&window, &palette);
    QCOMPARE(window.windowIcon().pixmap(32, 32).toImage(), icon);
  }

  void startInTrayFollowsTheLoginEntry()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    const auto removeEntry = qScopeGuard([] { prefs::setLaunchAtLogin(false); });
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->showSettings();
    QVERIFY(!view->m_startInTray->isVisible());
    view->m_launchAtLogin->click();
    QVERIFY(prefs::launchesAtLogin());
    QVERIFY(view->m_startInTray->isVisible() && !view->m_startInTray->isChecked());
    view->m_startInTray->click();
    QVERIFY(Settings::value(Settings::Gui::Autohide).toBool());
#ifdef Q_OS_MACOS
    const QDir agents(QDir::home().filePath("Library/LaunchAgents"));
    const auto entries = agents.entryInfoList({"*.deskskim.*.plist"}, QDir::Files);
    QCOMPARE(entries.size(), 1);
    QFile entry(entries.first().absoluteFilePath());
    QVERIFY(entry.open(QIODevice::ReadOnly));
    QVERIFY(entry.readAll().contains("<string>--background</string>"));
#endif
    view->m_launchAtLogin->click();
    QVERIFY(!prefs::launchesAtLogin() && !view->m_startInTray->isVisible());
  }

  void advancedSettingsApplyImmediately()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    Settings::setValue(Settings::Core::Interface, QStringLiteral("203.0.113.7"));
    Settings::setValue(Settings::Core::ComputerExitCommand, QStringLiteral("old-exit"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Advanced);
    view->refresh();
    // An address that is gone stays selected and is labelled.
    QCOMPARE(view->m_network->currentData().toString(), QStringLiteral("203.0.113.7"));
    QVERIFY(view->m_network->currentText().contains(QStringLiteral("不可用")));
    QCOMPARE(Settings::value(Settings::Core::Interface).toString(), QStringLiteral("203.0.113.7"));
    Q_EMIT view->m_network->activated(0);
    QVERIFY(Settings::value(Settings::Core::Interface).toString().isEmpty());
    QCOMPARE(view->m_network->currentIndex(), 0);

    view->m_port->setValue(24999);
    Q_EMIT view->m_port->editingFinished();
    QCOMPARE(Settings::value(Settings::Core::Port).toInt(), 24999);
    view->m_clipboardLimit->setValue(32);
    Q_EMIT view->m_clipboardLimit->editingFinished();
    QCOMPARE(Settings::value(Settings::Server::ClipboardSize).toInt(), 32);
    Q_EMIT view->m_protocol->activated(1);
    QCOMPARE(Settings::networkProtocol(), NetworkProtocol::Synergy);
#ifndef Q_OS_WIN
    QVERIFY(!view->m_useService->isVisible());
#endif

    // Switching on runs only commands that exist.
    QVERIFY(!view->m_runCommands->isChecked() && !view->m_enterCommand->isVisible());
    view->m_runCommands->click();
    QVERIFY(view->m_enterCommand->isVisible());
    QVERIFY(!Settings::value(Settings::Core::EnableEnterCommand).toBool());
    QVERIFY(Settings::value(Settings::Core::EnableExitCommand).toBool());
    QCOMPARE(view->m_exitCommand->text(), QStringLiteral("old-exit"));
    view->m_enterCommand->setFocus();
    QTest::keyClicks(view->m_enterCommand, QStringLiteral("say hi"));
    QTest::keyClick(view->m_enterCommand, Qt::Key_Return);
    QVERIFY(Settings::value(Settings::Core::EnableEnterCommand).toBool());
    QCOMPARE(Settings::value(Settings::Core::ComputerEnterCommand).toString(), QStringLiteral("say hi"));
    captureSettingsPage(window, QStringLiteral("native-advanced.png"));
    view->m_runCommands->click();
    QVERIFY(!Settings::value(Settings::Core::EnableEnterCommand).toBool());
    QVERIFY(!Settings::value(Settings::Core::EnableExitCommand).toBool());
    QCOMPARE(Settings::value(Settings::Core::ComputerEnterCommand).toString(), QStringLiteral("say hi"));
    QVERIFY(!view->m_enterCommand->isVisible());

    // The old encryption switches are gone.
    for (const auto name : {"groupSecurity", "cbRequireClientCert", "SettingsDialog", "ServerConfigDialog"})
      QVERIFY(!view->findChild<QWidget *>(QString::fromLatin1(name)));

    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    window.m_coreProcess.setMode(Settings::CoreMode::Client);
    view->refresh();
    QVERIFY(view->m_port->isVisible() && !view->m_clipboardLimit->isVisible());
    QVERIFY(!view->m_protocol->isVisible() && !view->m_externalLayout->isVisible());
  }

  void resettingIdentityNeedsConfirmation()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    const auto certificate = profile.filePath("identity.pem");
    Settings::setValue(Settings::Security::Certificate, certificate);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Advanced);
    const auto read = [&] {
      QFile file(certificate);
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    const auto before = read();
    QVERIFY(!before.isEmpty());
    const auto respond = [&](QPushButton *action, QMessageBox::StandardButton choice) {
      bool prompted = false;
      QTimer::singleShot(0, &window, [&] {
        auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        QVERIFY(prompt);
        prompted = prompt->standardButton(prompt->defaultButton()) == QMessageBox::No;
        prompt->button(choice)->click();
      });
      action->click();
      QVERIFY(prompted);
    };
    respond(view->m_resetIdentity, QMessageBox::No);
    QCOMPARE(read(), before);
    respond(view->m_resetIdentity, QMessageBox::Yes);
    QVERIFY(!read().isEmpty() && read() != before);
    respond(view->m_clearSettings, QMessageBox::No);
    QVERIFY(QFile::exists(Settings::settingsFile()));
    QCOMPARE(Settings::value(Settings::Security::Certificate).toString(), certificate);
  }

  void capsLockAsksBeforeOpeningExtensions()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::CheckPeers, true);
    MainWindow window;
    auto *capsLock = window.m_product->m_capsLock;
    QVERIFY(capsLock->isEnabled());
    capsLock->setChecked(false);
    QVERIFY(!Settings::value(Settings::Security::ExtensionChannel).isValid());
    QVERIFY(!Settings::value(prefs::kHostGestures).isValid());

    const auto respond = [&](QMessageBox::StandardButton choice) {
      bool prompted = false;
      QTimer timer;
      timer.setSingleShot(true);
      connect(&timer, &QTimer::timeout, &window, [&] {
        auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!prompt)
          return;
        const auto close = qScopeGuard([&] {
          if (prompt->isVisible())
            prompt->reject();
        });
        QCOMPARE(prompt->standardButton(prompt->defaultButton()), QMessageBox::No);
        auto *choiceButton = prompt->button(choice);
        QVERIFY(choiceButton);
        prompted = true;
        choiceButton->click();
      });
      timer.start(0);
      capsLock->click();
      QVERIFY(prompted);
    };

    respond(QMessageBox::No);
    QVERIFY(!Settings::value(Settings::Security::ExtensionChannel).isValid());
    QVERIFY(!Settings::value(prefs::kHostGestures).isValid());
    QVERIFY(!capsLock->isChecked());

    respond(QMessageBox::Yes);
    QVERIFY(Settings::value(Settings::Security::ExtensionChannel).toBool());
    QVERIFY(Settings::value(prefs::kHostGestures).toBool());
    QVERIFY(capsLock->isChecked());
    QVERIFY(!window.m_product->coreSettingsChanged());
  }

  void permissionsDoNotReviveEachOther()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::CheckPeers, true);
    // An old profile: extensions were closed, but the choices behind them were still stored.
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    Settings::setValue(Settings::Security::ClipboardChannel, true);
    Settings::setValue(prefs::kAllowVoice, true);
    const auto policyPath = deskskim::peer::policyPath(prefs::peerDataDirectory());
    QVERIFY(deskskim::peer::writeObject(policyPath, {{"receiveFiles", true}, {"receiveLinks", true},
                                                     {"directReceive", true}, {"directory", profile.path()}}));
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->editDevicePermissions();
    QCOMPARE(view->currentPage(), int(ProductView::Permissions));
    for (auto *control : {view->m_shareClipboard, view->m_allowCapture, view->m_receiveLinks, view->m_allowLock,
                          view->m_allowIme, view->m_allowVoice})
      QVERIFY(!control->isChecked());
    QCOMPARE(view->m_receiveFiles->currentIndex(), 0);

    view->m_allowLock->click();
    QVERIFY(view->m_allowLock->isChecked());
    QVERIFY(prefs::extensionPermission(Settings::CoreMode::Client));
    QVERIFY(Settings::value(prefs::kAllowLock).toBool());
    for (auto *control : {view->m_shareClipboard, view->m_allowCapture, view->m_receiveLinks, view->m_allowIme,
                          view->m_allowVoice})
      QVERIFY(!control->isChecked());
    for (const auto &key : {Settings::Security::ClipboardChannel, prefs::kAllowCapture, prefs::kFiles,
                            prefs::kAllowIme, prefs::kAllowVoice})
      QVERIFY(Settings::value(key).isValid() && !Settings::value(key).toBool());
    auto policy = deskskim::peer::readObject(policyPath);
    QVERIFY(!policy["receiveFiles"].toBool(true) && !policy["receiveLinks"].toBool(true));
    QCOMPARE(policy["directory"].toString(), profile.path());

    QVERIFY(view->m_allowCapture->isHidden() || !view->m_allowCapture->isVisible());
    view->m_shareClipboard->click();
    QVERIFY(view->m_allowCapture->isVisible() && !view->m_allowCapture->isChecked());
    view->m_allowCapture->click();
    QVERIFY(prefs::capturePermission());

    Q_EMIT view->m_receiveFiles->activated(3);
    policy = deskskim::peer::readObject(policyPath);
    QVERIFY(policy["receiveFiles"].toBool() && policy["directReceive"].toBool() && policy["autoOpen"].toBool());
    QCOMPARE(view->m_receiveFiles->currentIndex(), 3);
    Q_EMIT view->m_receiveFiles->activated(1);
    policy = deskskim::peer::readObject(policyPath);
    QVERIFY(policy["receiveFiles"].toBool() && !policy["directReceive"].toBool() && !policy["autoOpen"].toBool());
  }

  void generalSettingsApplyImmediately()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->showSettings();
    captureSettingsPage(window, QStringLiteral("native-general.png"));

    auto &core = window.m_coreProcess;
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stopped = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    view->refresh();
    const bool closeToTray = !Settings::value(Settings::Gui::CloseToTray).toBool();
    button(*view->m_closeBehavior, closeToTray ? QStringLiteral("留在托盘") : QStringLiteral("退出"))->click();
    QCOMPARE(Settings::value(Settings::Gui::CloseToTray).toBool(), closeToTray);
    QCOMPARE(view->m_closeBehavior->currentData().toBool(), closeToTray);
    QVERIFY(!view->m_reconnect->isVisible());

    const bool preventSleep = !Settings::value(Settings::Core::PreventSleep).toBool();
    view->m_preventSleep->click();
    QCOMPARE(Settings::value(Settings::Core::PreventSleep).toBool(), preventSleep);
    QVERIFY(view->m_reconnect->isVisible());
    QCOMPARE(core.processState(), deskflow::core::ProcessState::Started);
  }

  void switchingChoicesKeepOldProfilesUntilChanged()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    Settings::setValue(Settings::Server::EnableSwitchDelay, true);
    Settings::setValue(Settings::Server::EnableSwitchDoubleTap, true);
    Settings::setValue(Settings::Server::SwitchDelay, 250);
    Settings::setValue(Settings::Server::SwitchDoubleTap, 12500);
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->showServerSettings();
    QCOMPARE(view->currentPage(), int(ProductView::ServerSettings));
    view->refresh();
    view->refresh();
    QCOMPARE(view->m_edgeSwitch->currentIndex(), 1);
    QVERIFY(view->m_switchDelay->isVisible() && !view->m_switchDoubleTap->isVisible());
    QVERIFY(Settings::value(Settings::Server::EnableSwitchDelay).toBool());
    QVERIFY(Settings::value(Settings::Server::EnableSwitchDoubleTap).toBool());
    captureSettingsPage(window, QStringLiteral("native-edge.png"));

    button(*view->m_edgeSwitch, QStringLiteral("连碰两次"))->click();
    QVERIFY(!Settings::value(Settings::Server::EnableSwitchDelay).toBool());
    QVERIFY(Settings::value(Settings::Server::EnableSwitchDoubleTap).toBool());
    QCOMPARE(Settings::value(Settings::Server::SwitchDelay).toInt(), 250);
    QCOMPARE(Settings::value(Settings::Server::SwitchDoubleTap).toInt(), 12500);
    QVERIFY(!view->m_switchDelay->isVisible() && view->m_switchDoubleTap->isVisible());
    QCOMPARE(view->m_switchDoubleTap->value(), 12500);
    view->m_switchDoubleTap->setFocus();
    QTRY_VERIFY(view->m_switchDoubleTap->hasFocus());
    view->m_switchDoubleTap->setValue(450);
    view->refresh();
    QCOMPARE(view->m_switchDoubleTap->value(), 450);
    QCOMPARE(Settings::value(Settings::Server::SwitchDoubleTap).toInt(), 12500);
    QTest::keyClick(view->m_switchDoubleTap, Qt::Key_Return);
    QCOMPARE(Settings::value(Settings::Server::SwitchDoubleTap).toInt(), 450);

    for (int index = 0; index < view->m_screenLock->count(); ++index) {
      Q_EMIT view->m_screenLock->activated(index);
      QCOMPARE(Settings::value(Settings::Server::DefaultLockToComputerState).toBool(), index == 1);
      QCOMPARE(Settings::value(Settings::Server::DisableLockToComputer).toBool(), index == 2);
      QCOMPARE(view->m_screenLock->currentIndex(), index);
    }
  }

  void scrollingSettingsBelongToTheControlledComputer()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    Settings::setValue(Settings::Client::YScrollScale, 1.7);
    Settings::setValue(Settings::Client::XScrollScale, 2.0);
    Settings::setValue(Settings::Client::InvertYScroll, false);
    Settings::setValue(Settings::Client::InvertXScroll, true);
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->showSettings();
    QVERIFY(!view->m_navigation[ProductView::Scrolling]->isVisible());
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    window.m_coreProcess.setMode(Settings::CoreMode::Client);
    view->refresh();
    auto *scrolling = view->m_navigation[ProductView::Scrolling];
    QVERIFY(scrolling->isVisible());
    scrolling->click();
    QVERIFY(!view->m_navigation[ProductView::ServerSettings]->isVisible());
    view->refresh();
    QCOMPARE(view->m_scrollSpeed->currentText(), QStringLiteral("1.7"));
    QCOMPARE(view->m_scrollSpeed->count(), 6);
    QCOMPARE(Settings::value(Settings::Client::YScrollScale).toDouble(), 1.7);
    QCOMPARE(Settings::value(Settings::Client::XScrollScale).toDouble(), 2.0);
    QVERIFY(!view->m_invertScroll->isChecked());
    captureSettingsPage(window, QStringLiteral("native-scrolling.png"));

    view->m_invertScroll->click();
    QVERIFY(Settings::value(Settings::Client::InvertYScroll).toBool());
    QVERIFY(Settings::value(Settings::Client::InvertXScroll).toBool());
    Q_EMIT view->m_scrollSpeed->activated(view->m_scrollSpeed->findData(1.5));
    QCOMPARE(Settings::value(Settings::Client::YScrollScale).toDouble(), 1.5);
    QCOMPARE(Settings::value(Settings::Client::XScrollScale).toDouble(), 1.5);
    QCOMPARE(view->m_scrollSpeed->count(), 5);
  }

  void automationSettingsRespectRoleAndPlatform()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ProcessMode, Settings::ProcessMode::Desktop);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->showSettings();
    auto *automation = view->m_navigation[ProductView::Automation];
    const bool available = window.productAutomationAvailable();
    QCOMPARE(automation->isVisible(), available);
    QCOMPARE(view->m_autoStart->isEnabled(), available);
    QCOMPARE(view->m_uuYield->isEnabled(), window.productUuAvailable());
    if (available) {
      automation->click();
      QCOMPARE(view->currentPage(), int(ProductView::Automation));
      captureSettingsPage(window, QStringLiteral("native-automation.png"));
    } else if (!qEnvironmentVariableIsEmpty("DESKSKIM_PRODUCT_SCREENSHOTS")) {
      // Capture the actual page with disabled controls on platforms where navigation hides it.
      view->m_navigation[ProductView::Preferences]->setChecked(false);
      automation->setChecked(true);
      automation->show();
      view->m_pages->setCurrentIndex(ProductView::Automation);
      captureSettingsPage(window, QStringLiteral("native-automation.png"));
    }
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    window.m_coreProcess.setMode(Settings::CoreMode::Client);
    view->refresh();
    QVERIFY(!automation->isVisible());
  }

  void detailedLoggingCoversOldLogSettings()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto path = profile.filePath("profile.ini");
    const auto logFile = profile.filePath("existing.log");
    Settings::setSettingsFile(path);
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
    Settings::setValue(Settings::Log::Level, QStringLiteral("info"));
    Settings::setValue(Settings::Log::ToFile, true);
    Settings::setValue(Settings::Log::File, logFile);
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    view->recordEvent("connected", "MacBook");
    view->recordEvent("focus", "MacBook", "Studio-PC");
    view->recordEvent("disconnected", "omarchy");
    view->showDiagnostics();
    view->refresh();
    QVERIFY(view->m_detailedLog->isChecked());
    QVERIFY(Settings::value(Settings::Log::ToFile).toBool());
    const QSettings stored(path, QSettings::IniFormat);
    QVERIFY(!stored.contains(Settings::Log::GuiDebug));
    QCOMPARE(stored.value(Settings::Log::Level).toString(), QStringLiteral("info"));
    captureSettingsPage(window, QStringLiteral("native-diagnostics.png"));
    // "View records" on a device narrows the list to it, and one click brings the rest back.
    QCOMPARE(view->m_eventsView->rowCount(), 3);
    view->showDeviceEvents(QStringLiteral("omarchy"));
    QCOMPARE(view->m_eventsView->rowCount(), 1);
    QVERIFY(view->eventText().count(u'\n') == 2);
    button(*view, QStringLiteral("显示全部"))->click();
    QCOMPARE(view->m_eventsView->rowCount(), 3);
    QVERIFY(!view->m_eventFilter->isVisible());

    auto *exportLog = button(*view, QStringLiteral("预览并导出"));
    QVERIFY(exportLog);
    bool inspected = false;
    QTimer::singleShot(0, &window, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      const auto close = qScopeGuard([&] { dialog->reject(); });
      auto *preview = dialog->findChild<QPlainTextEdit *>();
      QVERIFY(preview && preview->isReadOnly());
      const auto summary = QString::fromUtf8(QJsonDocument(view->m_state.diagnosticSummary()).toJson());
      QCOMPARE(preview->toPlainText(), summary + u'\n' + view->eventText());
      QVERIFY(!preview->toPlainText().contains(QStringLiteral("MacBook")));
      QVERIFY(!preview->toPlainText().contains(QStringLiteral("Studio-PC")));
      inspected = true;
    });
    exportLog->click();
    QVERIFY(inspected);

    view->m_detailedLog->click();
    QVERIFY(!view->m_detailedLog->isChecked());
    QCOMPARE(Settings::logLevelText(), QStringLiteral("INFO"));
    QVERIFY(!Settings::value(Settings::Log::ToFile).toBool());
    QVERIFY(!Settings::value(Settings::Log::GuiDebug).toBool());
    QCOMPARE(Settings::value(Settings::Log::File).toString(), logFile);
    view->m_detailedLog->click();
    QCOMPARE(Settings::logLevelText(), QStringLiteral("DEBUG"));
    QVERIFY(Settings::value(Settings::Log::ToFile).toBool());
    QVERIFY(Settings::value(Settings::Log::GuiDebug).toBool());
  }

  void hostClipboardSaysWhenOnlyTextIsShared()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->editDevicePermissions();
    QVERIFY(view->m_shareClipboard->isChecked());
    QVERIFY(view->m_shareImages->isVisible());
    view->m_shareImages->click();
    QVERIFY(Settings::value(Settings::Security::ClipboardChannel).toBool());
    QVERIFY(Settings::value(Settings::Server::EnableClipboard).toBool());
    QVERIFY(!view->m_shareImages->isVisible() && !view->m_allowCapture->isChecked());
    view->m_shareClipboard->click();
    QVERIFY(!Settings::value(Settings::Security::ClipboardChannel).toBool());
    QVERIFY(!Settings::value(Settings::Server::EnableClipboard).toBool());
  }

  void changesWaitForTheUserToReconnect()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    Settings::setValue(Settings::Security::ClipboardChannel, true);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    Settings::setValue(Settings::Server::EnableSwitchDelay, true);
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());

    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stopped = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
    Settings::setValue(Settings::Gui::CloseToTray, !Settings::value(Settings::Gui::CloseToTray).toBool());
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());

    Settings::setValue(Settings::Server::SwitchDelay, 400);
    view->refresh();
    QVERIFY(view->m_reconnect->isVisible());
    QVERIFY(!view->m_reconnectText->text().contains(QStringLiteral("仍然有效")));
    view->editDevicePermissions();
    view->m_shareClipboard->click();
    QVERIFY(view->m_reconnectText->text().contains(QStringLiteral("仍然有效")));
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    // Hiding the screenshot line must not leave a gap behind.
    auto *clipboardCard = view->m_shareClipboard->parentWidget()->parentWidget();
    QTRY_VERIFY(clipboardCard->height() < 80);
    if (!screenshots.isEmpty())
      QVERIFY(window.grab().save(QDir(screenshots).filePath("native-reconnect.png")));

    // Putting everything back leaves nothing to apply.
    Settings::setValue(Settings::Server::SwitchDelay, Settings::defaultValue(Settings::Server::SwitchDelay));
    Settings::setValue(Settings::Server::EnableClipboard, true);
    Settings::setValue(Settings::Security::ClipboardChannel, true);
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
  }

  void oldProfilesAreAskedToRestoreEncryption()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    QVERIFY(view->m_encryptionNotice->isVisible());
    QVERIFY(!Settings::value(Settings::Security::TlsEnabled).toBool());
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    if (!screenshots.isEmpty())
      QVERIFY(window.grab().save(QDir(screenshots).filePath("native-encryption-notice.png")));
    view->editDevicePermissions();
    QVERIFY(view->m_permissionNotice->isVisible());
    QVERIFY(!view->m_receiveFiles->isEnabled() && view->m_shareClipboard->isEnabled());

    view->showDevices();
    button(*view->m_encryptionNotice, QStringLiteral("暂不"))->click();
    QVERIFY(!view->m_encryptionNotice->isVisible());
    QVERIFY(!Settings::value(Settings::Security::TlsEnabled).toBool());

    view->editDevicePermissions();
    button(*view->m_permissionNotice, QStringLiteral("恢复加密"))->click();
    QVERIFY(Settings::value(Settings::Security::TlsEnabled).toBool());
    QVERIFY(Settings::value(Settings::Security::CheckPeers).toBool());
    QVERIFY(!Settings::value(Settings::Security::ExtensionChannel).toBool());
    QVERIFY(!view->m_permissionNotice->isVisible() && view->m_receiveFiles->isEnabled());
  }

  void savesLockBindingAndReceivesLocalAuthorization()
  {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(profile.path()));
    qputenv("XDG_STATE_HOME", QFile::encodeName(profile.path()));
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Windows-dev"));
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    Settings::setValue(Settings::Security::ClipboardChannel, false);
    MainWindow window;
    window.serverConfig().addClient(QStringLiteral("MacBook"));
    window.serverConfig().addClient(QStringLiteral("omarchy-desktop"));
    window.resize(1120, 800);
    window.show();
    QCoreApplication::processEvents();
    auto *view = window.findChild<QWidget *>(QStringLiteral("product"));
    QVERIFY(view);
    auto *microphone = view->findChild<QCheckBox *>(QStringLiteral("toggleMicrophone"));
    QVERIFY(microphone && !microphone->isEnabled());
    auto *devices = button(*view, QStringLiteral("设备"));
    QVERIFY(devices);
    devices->click();

    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    const auto captureWidget = [&](QWidget &widget, const QString &file) {
      if (!screenshots.isEmpty())
        QVERIFY(widget.grab().save(QDir(screenshots).filePath(file)));
    };
    const auto capture = [&](const QString &file) { captureWidget(window, file); };
    capture(QStringLiteral("native-devices.png"));
    window.resize(710, 510);
    QCoreApplication::processEvents();

    auto *permissions = settingsSection(*view, QStringLiteral("权限"));
    QVERIFY(permissions);
    permissions->click();
    QVERIFY(permissions->isChecked());
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(view->findChild<QWidget *>(QStringLiteral("page")));
    QVERIFY(toggle(*view, QStringLiteral("同步剪贴板")));
    QVERIFY(!toggle(*view, QStringLiteral("锁定这台电脑")));
    capture(QStringLiteral("native-host-permissions.png"));

    devices->click();
    auto *manage = button(*view, QStringLiteral("添加设备"));
    QVERIFY(manage);
    bool checkedAdd = false;
    QTimer::singleShot(0, &window, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      const auto close = qScopeGuard([&] { dialog->reject(); });
      QVERIFY(!dialog->findChild<ComputerSetupView *>());
      checkedAdd = true;
    });
    manage->click();
    QVERIFY(checkedAdd);

    auto *generalPage = settingsSection(*view, QStringLiteral("通用"));
    QVERIFY(generalPage);
    generalPage->click();
    auto *language = view->findChild<QComboBox *>(QStringLiteral("interfaceLanguage"));
    QVERIFY(language && language->isVisible());
    window.resize(1120, 800);

    auto *nav = button(*view, QStringLiteral("快捷操作"));
    QVERIFY(nav);
    nav->click();
    const auto switches = view->findChildren<QCheckBox *>();
    for (const auto &name : {QStringLiteral("单按 Caps Lock 切换输入法"), QStringLiteral("晃动鼠标回到主控")}) {
      const auto control = std::ranges::find_if(switches, [&name](const QCheckBox *option) {
        return option->accessibleName() == name && option->isVisible();
      });
      QVERIFY(control != switches.end() && (*control)->isEnabled());
      QVERIFY((*control)->property("settingsSwitch").toBool());
    }
#ifdef Q_OS_WIN
    auto *automationPage = settingsSection(*view, QStringLiteral("自动启停"));
    QVERIFY(automationPage);
    automationPage->click();
    const auto autoStart = std::ranges::find_if(switches, [](const QCheckBox *option) {
      return option->accessibleName() == QStringLiteral("在本机解锁后开始共享");
    });
    QVERIFY(autoStart != switches.end() && (*autoStart)->isVisible());
    nav->click();
#endif
    auto *lockEdit = button(*view, QStringLiteral("更改锁定全部设备快捷键"), true);
    QVERIFY(lockEdit);
    QVERIFY(lockEdit->isEnabled());

    auto &lockShortcut = qobject_cast<ProductView *>(view)->m_shortcuts[ProductView::LockShortcut];
    lockEdit->click();
    QVERIFY(lockShortcut.recorder->isVisible());
    capture(QStringLiteral("native-shortcut-editor.png"));
    QKeyEvent chord(QEvent::KeyPress, Qt::Key_K, kControlAlt);
    QApplication::sendEvent(lockShortcut.recorder, &chord);
    QVERIFY(!lockShortcut.recorder->isVisible());

    const auto loadedConfig = ServerConfig();
    const auto &hotkeys = loadedConfig.hotkeys();
    bool lockPresent = false;
    for (const auto &key : hotkeys) {
      for (const auto &action : key.actions()) {
        if (action.type() == static_cast<int>(Action::Type::lockGroup)) {
          QVERIFY(key.keySequence().valid());
          QVERIFY(key.keySequence().toString().compare(QStringLiteral("Control+Alt+k"), Qt::CaseInsensitive) == 0);
          QVERIFY(!action.activeOnRelease());
          lockPresent = true;
        }
      }
    }
    QVERIFY(lockPresent);

#ifdef Q_OS_WIN
    constexpr int occupiedId = 0x6d01;
    QVERIFY(RegisterHotKey(nullptr, occupiedId, MOD_CONTROL | MOD_ALT, VK_F19));
    const auto release = qScopeGuard([] { UnregisterHotKey(nullptr, occupiedId); });
    lockEdit->click();
    QKeyEvent occupied(QEvent::KeyPress, Qt::Key_F19, Qt::ControlModifier | Qt::AltModifier, 0, VK_F19, 0);
    QApplication::sendEvent(lockShortcut.recorder, &occupied);
    QVERIFY(lockShortcut.recorder->isVisible());
    QCOMPARE(lockShortcut.note->text(), QStringLiteral("这个组合键已被系统或其他应用占用，请换一个。"));
    QTest::keyClick(lockShortcut.recorder, Qt::Key_Escape);
    const ServerConfig afterConflict;
    QCOMPARE(afterConflict.hotkeys(), hotkeys);
#endif
    capture(QStringLiteral("native-shortcuts.png"));

    auto *role = button(*view, QStringLiteral("更换角色"));
    QVERIFY(role);
    QTimer::singleShot(0, &window, [&] {
      if (auto *dialog = QApplication::activeModalWidget()) {
        if (auto *client = button(*dialog, QStringLiteral("改成被控")))
          client->click();
        else
          qobject_cast<QDialog *>(dialog)->reject();
      }
    });
    role->click();
    QCOMPARE(window.coreMode(), Settings::CoreMode::Client);
    QVERIFY(devices->isChecked());
    QVERIFY(!button(*view, QStringLiteral("快捷操作")));
    QVERIFY(!button(*view, QStringLiteral("添加设备")));
    QVERIFY(!view->findChild<QLabel *>(QStringLiteral("microphoneBanner")));
    QVERIFY(!microphone->isVisible());
    QCoreApplication::processEvents();
    capture(QStringLiteral("native-client.png"));
    QVERIFY(settingsSection(*view, QStringLiteral("权限")));
    QVERIFY(!button(*view, QStringLiteral("切屏")));
    permissions = settingsSection(*view, QStringLiteral("权限"));
    permissions->click();
    QCoreApplication::processEvents();
    for (const auto *area : view->findChildren<QScrollArea *>())
      QVERIFY(!area->isVisible() || !area->horizontalScrollBar()->isVisible());
    capture(QStringLiteral("native-client-permissions.png"));
    auto *allowLock = toggle(*view, QStringLiteral("锁定这台电脑"));
    QVERIFY(allowLock && allowLock->isEnabled() && !allowLock->isChecked());
    allowLock->click();
    QVERIFY(Settings::value(deskskim::product::kAllowLock).toBool());
    const auto check = QSettings(Settings::settingsFile(), QSettings::IniFormat);
    QVERIFY(check.value(deskskim::product::kAllowLock).toBool());
    auto child = QProcessEnvironment{};
    deskskim::product::applyProcessEnvironment(child, Settings::CoreMode::Client);
    QCOMPARE(child.value(QStringLiteral("DESKSKIM_ENABLE_REMOTE_LOCK")), QStringLiteral("1"));
    auto *audio = button(*view, QStringLiteral("麦克风"));
    QVERIFY(audio);
    audio->click();
    QVERIFY(audio->isChecked());
    QVERIFY(!QApplication::activeModalWidget());
    capture(QStringLiteral("native-microphone.png"));
    window.hide();
  }

  void movesScreensAndSavesWithoutConfirmation()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto settingsFile = profile.filePath("profile.ini");
    QSettings initial(settingsFile, QSettings::IniFormat);
    initial.setValue(Settings::Server::GridWidth, 3);
    initial.setValue(Settings::Server::GridHeight, 3);
    initial.beginWriteArray("internalConfig/screens", 9);
    initial.setArrayIndex(4);
    initial.setValue("name", "Windows");
    initial.setArrayIndex(7);
    initial.setValue("name", "Omarchy");
    initial.setArrayIndex(0);
    initial.setValue("name", "offline");
    initial.endArray();
    initial.sync();
    Settings::setSettingsFile(settingsFile);
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Windows"));
    Settings::setValue(Settings::Security::TlsEnabled, false);

    MainWindow window;
    window.show();
    auto *view = window.findChild<QWidget *>(QStringLiteral("product"));
    QVERIFY(view);
    auto *grid = view->findChild<ComputerSetupView *>(QStringLiteral("topology"));
    QVERIFY(grid);
    QVERIFY(!button(*view, QStringLiteral("试切布局")));

    // Each move applies independently, including a diagonal position and an
    // unrelated parked screen that is already disconnected from the grid.
    grid->setCurrentIndex(grid->model()->index(2, 1));
    QTest::keyClick(grid, Qt::Key_Right);
    QTRY_VERIFY(QFile::exists(Settings::serverConfigFile()));
    QFile config(Settings::serverConfigFile());
    QVERIFY(config.open(QIODevice::ReadOnly));
    const auto intermediate = config.readAll();
    QVERIFY(intermediate.contains("offline:"));
    QVERIFY(!intermediate.contains("down = Omarchy"));
    config.close();
    QTest::keyClick(grid, Qt::Key_Up);
    QTRY_COMPARE(std::as_const(window.serverConfig()).computers().at(5).name(), QStringLiteral("Omarchy"));
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(config.open(QIODevice::ReadOnly));
    QVERIFY(config.readAll().contains("right = Omarchy"));
    const QSettings saved(settingsFile, QSettings::IniFormat);
    QCOMPARE(saved.value("internalConfig/screens/6/name").toString(), QStringLiteral("Omarchy"));
  }

  void switchLanguageWithoutChangingRole()
  {
    if (!I18N::detectedLanguages().contains(I18N::toNativeName("zh_CN")) || I18N::toNativeName("zh_CN").isEmpty())
      QSKIP("Run with the packaged English and Chinese catalogs");
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    I18N::setLanguage("zh_CN");
    MainWindow window;
    window.show();
    auto *settings = settingsSection(window, QStringLiteral("通用"));
    QVERIFY(settings);
    settings->click();
    auto *language = window.findChild<QComboBox *>("interfaceLanguage");
    QVERIFY(language);
    language->setCurrentIndex(language->findData("en"));
    Q_EMIT language->activated(language->currentIndex());
    QTRY_VERIFY(button(window, QStringLiteral("General")) && button(window, QStringLiteral("General"))->isChecked());
    QCOMPARE(window.coreMode(), Settings::CoreMode::Client);
    QVERIFY(!button(window, QStringLiteral("Shortcuts")));
    QVERIFY(button(window, QStringLiteral("Microphone")));
    // No page may fall back to Chinese or grow wider than the window.
    static const QRegularExpression chinese(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
    const auto directory = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    window.resize(1120, 800);
    QStringList untranslated;
    for (const auto role : {Settings::CoreMode::Server, Settings::CoreMode::Client}) {
      window.setProductRole(role);
      for (int page = 0; page < ProductView::PageCount; ++page) {
        window.m_product->selectPage(static_cast<ProductView::Page>(page));
        QCoreApplication::processEvents();
        for (auto *widget : window.m_product->m_pages->currentWidget()->findChildren<QWidget *>()) {
          QStringList texts{widget->accessibleName(), widget->toolTip()};
          if (const auto *label = qobject_cast<QLabel *>(widget)) texts.append(label->text());
          if (const auto *control = qobject_cast<QAbstractButton *>(widget)) texts.append(control->text());
          if (const auto *field = qobject_cast<QLineEdit *>(widget)) texts.append(field->placeholderText());
          if (const auto *choice = qobject_cast<QComboBox *>(widget); choice && choice->objectName() != "interfaceLanguage")
            for (int i = 0; i < choice->count(); ++i) texts.append(choice->itemText(i));
          for (const auto &text : texts)
            if (text.contains(chinese) && text != QStringLiteral("简体中文"))
              untranslated.append(QStringLiteral("%1: %2").arg(page).arg(text));
        }
        if (const auto *scroll = qobject_cast<QScrollArea *>(window.m_product->m_pages->currentWidget()))
          QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        if (!directory.isEmpty())
          QVERIFY(window.grab().save(QDir(directory).filePath(
              QStringLiteral("english-%1-%2.png").arg(role == Settings::CoreMode::Server ? "host" : "client").arg(page))));
      }
    }
    window.m_product->selectPage(ProductView::Preferences);
    untranslated.removeDuplicates();
    QVERIFY2(untranslated.isEmpty(), qPrintable(untranslated.join(u'\n')));
    language = window.findChild<QComboBox *>("interfaceLanguage");
    language->setCurrentIndex(language->findData("zh_CN"));
    Q_EMIT language->activated(language->currentIndex());
    QTRY_VERIFY(button(window, QStringLiteral("通用")) && button(window, QStringLiteral("通用"))->isChecked());
    QVERIFY(!button(window, QStringLiteral("快捷操作")));
  }

  void missingKeyboardLayoutsDoNotInterruptReconnections()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(profile.path()));
    qputenv("XDG_STATE_HOME", QFile::encodeName(profile.path()));
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Client::LanguageSync, false);
    MainWindow window;
    window.show();

    const auto notify = [&](const QString &layouts) {
      bool modalOpened = false;
      QTimer closeUnexpectedModal;
      closeUnexpectedModal.setSingleShot(true);
      connect(&closeUnexpectedModal, &QTimer::timeout, &window, [&] {
        if (auto *modal = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
          modalOpened = true;
          modal->reject();
        }
      });
      closeUnexpectedModal.start(0);
      QVERIFY(QMetaObject::invokeMethod(&window, "handleMissingKeyboardLayouts", layouts));
      QVERIFY(!modalOpened);
    };

    notify(QStringLiteral("zh"));
    QVERIFY(window.findChildren<QMessageBox *>().isEmpty());

    Settings::setValue(Settings::Client::LanguageSync, true);
    notify(QStringLiteral("zh, de"));
    auto *warning = window.findChild<QMessageBox *>();
    QVERIFY(warning && warning->isVisible());
    QCOMPARE(warning->windowModality(), Qt::NonModal);
    notify(QStringLiteral("zh, de"));
    QCOMPARE(window.findChildren<QMessageBox *>().size(), 1);
    warning->button(QMessageBox::Ok)->click();
    notify(QStringLiteral("de, zh, zh"));
    QVERIFY(!warning->isVisible());

    notify(QStringLiteral("fr"));
    QVERIFY(warning->isVisible());
    warning->checkBox()->setChecked(true);
    warning->button(QMessageBox::Ok)->click();
    const QSettings saved(Settings::settingsFile(), QSettings::IniFormat);
    QVERIFY(saved.value(Settings::Gui::IgnoreMissingKeyboardLayouts).toBool());
    notify(QStringLiteral("ru"));
    QVERIFY(!warning->isVisible());
  }
};

QTEST_MAIN(ProductViewTests)
#include "ProductView_test.moc"
