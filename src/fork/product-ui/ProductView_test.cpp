// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "common/Settings.h"
#include "common/Constants.h"
#include "common/VersionInfo.h"
#include "discovery/controller_address.h"
#include "discovery/protocol.h"
#include "gui/ComputerSetupModel.h"
#include "gui/MainWindow.h"
#include "gui/dialogs/AboutDialog.h"
#include "gui/dialogs/FingerprintDialog.h"
#include "gui/dialogs/HelpDialog.h"
#include "gui/ipc/CoreIpcClient.h"
#include "gui/product/ProductSettings.h"
#include "gui/product/ProductStartup.h"
#include "gui/product/ProductTheme.h"
#include "gui/product/ProductView.h"
#include "gui/product/PeerPanel.h"
#include "gui/widgets/ComputerSetupView.h"
#include "net/FingerprintDatabase.h"
#include "peer_store.h"
#include "phone_protocol.h"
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
#include <QElapsedTimer>
#include <QFile>
#include <QHelpEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLibraryInfo>
#include <QLineEdit>
#include <QLocalServer>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStackedWidget>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QStyleOptionViewItem>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTcpSocket>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimer>
#include <QToolTip>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#ifndef Q_OS_WIN
#include <signal.h>
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// Stands in for `deskskim-phone`. The window starts this test program in its place, which passes the commands on to
// the test and prints the events the test sends back.
class PhoneService
{
public:
  static inline const QString option = QStringLiteral("--phone-service");

  static int run(int argc, char *argv[])
  {
    QCoreApplication app(argc, argv);
    QLocalSocket test;
    test.connectToServer(QString::fromLocal8Bit(argv[2]));
    if (!test.waitForConnected(5000))
      return 2;
    std::thread([&] {
      for (std::string line; std::getline(std::cin, line);)
        QMetaObject::invokeMethod(&test, [&test, line] { test.write(QByteArray::fromStdString(line) + '\n'); });
      QMetaObject::invokeMethod(&test, [] { std::_Exit(0); });
    }).detach();
    // Without "ended" before it, this is a crash.
    QObject::connect(&test, &QLocalSocket::disconnected, &test, [] { std::_Exit(3); });
    QObject::connect(&test, &QLocalSocket::readyRead, &test, [&test] {
      while (test.canReadLine()) {
        const auto line = test.readLine();
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fflush(stdout);
      }
    });
    return app.exec();
  }

  PhoneService()
  {
    const auto name = QStringLiteral("ds-ph-") + deskskim::peer::uuid().first(12);
    listening = server.listen(name);
    PhoneSession::program = QCoreApplication::applicationFilePath();
    PhoneSession::arguments = {option, name};
    QObject::connect(&server, &QLocalServer::newConnection, &server, [this] {
      client = server.nextPendingConnection();
      ++starts;
      commands.clear();
      QObject::connect(client, &QLocalSocket::readyRead, &server, [this, from = client.data()] {
        while (from->canReadLine()) {
          const auto command = QJsonDocument::fromJson(from->readLine()).object();
          if (from == client)
            commands.append(command);
          // The real one closes its port and leaves.
          if (command["op"] == "disconnect")
            from->disconnectFromServer();
        }
      });
    });
  }

  ~PhoneService()
  {
    PhoneSession::program.clear();
    PhoneSession::arguments.clear();
  }

  void send(const QJsonObject &event)
  {
    client->write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
  }

  void networks(int count = 1, const QString &selected = QStringLiteral("en0"))
  {
    const QJsonArray all{QJsonObject{{"id", "en0"}, {"name", "Wi-Fi"}, {"address", "192.168.1.20"}},
                         QJsonObject{{"id", "en7"}, {"name", "以太网"}, {"address", "10.0.0.8"}}};
    QJsonArray shown;
    for (int index = 0; index < count; ++index)
      shown.append(all.at(index));
    send({{"op", "networks"}, {"selected", selected}, {"networks", shown}});
  }

  void code(bool encrypted = false, const QString &address = QStringLiteral("192.168.1.20"))
  {
    // A real code for http://192.168.1.20:24882/#k7qm2x is version 3, so 29 modules wide.
    QJsonArray rows;
    for (int y = 0; y < 29; ++y) {
      QString row;
      for (int x = 0; x < 29; ++x) {
        const auto finder = [&](int left, int top) {
          const int dx = x - left, dy = y - top;
          if (dx < 0 || dy < 0 || dx > 6 || dy > 6)
            return -1;
          return int(dx == 0 || dy == 0 || dx == 6 || dy == 6 || (dx > 1 && dx < 5 && dy > 1 && dy < 5));
        };
        const int corner = std::max({finder(0, 0), finder(22, 0), finder(0, 22)});
        row += (corner < 0 ? (x * 7 + y * 11 + x * y) % 3 == 0 : corner == 1) ? u'1' : u'0';
      }
      rows.append(row);
    }
    send({{"op", "qr"}, {"url", QStringLiteral("%1://%2:24883/#k7qm2x").arg(encrypted ? "https" : "http", address)},
          {"address", address}, {"port", 24883}, {"encrypted", encrypted}, {"size", 29}, {"rows", rows}});
  }

  void phone(const QString &name = QStringLiteral("iPhone"))
  {
    send({{"op", "phone"}, {"type", name.toLower()}, {"name", name}});
  }

  void added(const QString &id, const QString &path, qint64 size)
  {
    send({{"op", "added"}, {"file", QJsonObject{{"id", id}, {"name", QFileInfo(path).fileName()}, {"size", size}, {"path", path}}}});
  }

  void transfer(const QString &id, const QString &file, const QString &name, qint64 bytes, qint64 total,
                const char *state = "running", const char *error = "", const QString &path = {})
  {
    send({{"op", "transfer"}, {"id", id}, {"direction", file.isEmpty() ? "in" : "out"}, {"file", file}, {"name", name},
          {"bytes", bytes}, {"total", total}, {"state", state}, {"path", path}, {"error", error}});
  }

  void end(const char *reason)
  {
    send({{"op", "ended"}, {"reason", reason}});
  }

  void crash()
  {
    client->abort();
  }

  QJsonObject last(const char *op) const
  {
    for (auto command = commands.crbegin(); command != commands.crend(); ++command)
      if ((*command)["op"] == op)
        return *command;
    return {};
  }

  bool listening = false;
  int starts = 0;
  QList<QJsonObject> commands; // to the process that started last
  QPointer<QLocalSocket> client;

private:
  QLocalServer server;
};
} // namespace

class ProductViewTests : public QObject
{
  Q_OBJECT

public:
  // Stands in for `deskskim-audio-sender --check`, which would ask the user of this computer for a permission.
  class SoundCheck
  {
  public:
    static inline const QString option = QStringLiteral("--check");
    static constexpr char variable[] = "DESKSKIM_TEST_SOUND_CHECK";

    static int run()
    {
      const auto path = qEnvironmentVariable(deskskim::returnStateVariable);
      const auto write = [](const QString &file, const QByteArray &content) {
        QFile target(file);
        return target.open(QIODevice::WriteOnly | QIODevice::Append) && target.write(content) == content.size();
      };
      if (path.isEmpty() || !write(path + ".checks", QByteArray::number(QCoreApplication::applicationPid()) + '\n'))
        return 9;
      const auto answer = qgetenv(variable);
      if (answer == "wait")
        std::this_thread::sleep_for(std::chrono::seconds(60));
      if (answer == "crash")
        std::_Exit(99);
      QFile::remove(path);
      if (answer == "standby")
        write(deskskim::returnAllowedPath(path), "this version");
      write(path, answer);
      return answer == "standby" ? 0 : answer == "unsupported" ? 7 : 1;
    }

    explicit SoundCheck(const QByteArray &answer)
    {
      qputenv(variable, answer);
      ProductView::returnProgram = QCoreApplication::applicationFilePath();
    }

    ~SoundCheck()
    {
      qunsetenv(variable);
      neverReal();
    }

    static void neverReal() { ProductView::returnProgram = QStringLiteral("/nowhere/deskskim-audio-sender"); }

    // One process ID for every check so far.
    static QList<QByteArray> started()
    {
      QFile file(deskskim::returnStatePath(Settings::settingsFile()) + ".checks");
      return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed().split('\n') : QList<QByteArray>{};
    }
  };

private:
  // The Files page in a window of its own, with nobody sharing.
  struct FilesPage
  {
    FilesPage()
    {
      Settings::setSettingsFile(profile.filePath(QStringLiteral("profile.ini")));
      Settings::setStateFile(profile.filePath(QStringLiteral("state.ini")));
      Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Studio-PC"));
      window.setObjectName("product");
      window.setStyleSheet(ProductView::styleSheetForWindow());
      window.resize(860, 640);
      panel = new PeerPanel(&window);
      (new QVBoxLayout(&window))->addWidget(panel);
      window.show();
      session = PhoneSession::of(panel);
    }

    PhoneDialog *dialog() const
    {
      for (auto *widget : QApplication::topLevelWidgets())
        if (auto *found = qobject_cast<PhoneDialog *>(widget); found && found->isVisible())
          return found;
      return nullptr;
    }

    QString file(const QString &name, const QByteArray &content = "content") const
    {
      const auto path = QDir(profile.path()).canonicalPath() + u'/' + name;
      QFile target(path);
      return target.open(QIODevice::WriteOnly) && target.write(content) == content.size() ? path : QString{};
    }

    QTemporaryDir profile;
    QWidget window;
    PeerPanel *panel;
    PhoneSession *session;
  };

  // Controllers that answer on this computer only. A Responder would make Windows ask about the firewall.
  struct FakeControllers
  {
    explicit FakeControllers(int interval)
    {
      using namespace deskskim::discovery;
      ready = socket.bind(QHostAddress::LocalHost, 0);
      ProductView::finderSetup = Finder::Setup{[] {
        const QHostAddress local(QHostAddress::LocalHost);
        return QList<Network>{{local, 8, 0, local}};
      }, socket.localPort(), interval};
      connect(&socket, &QUdpSocket::readyRead, &socket, [this] {
        while (socket.hasPendingDatagrams()) {
          const auto query = socket.receiveDatagram();
          const auto token = parseQuery(query.data());
          if (!token)
            continue;
          ++queries;
          for (auto answer : std::as_const(answers)) {
            answer.token = *token;
            socket.writeDatagram(query.makeReply(answerPacket(answer)));
          }
        }
      });
    }

    ~FakeControllers()
    {
      nobodyAnswers();
    }

    // No test may ask the real network.
    static void nobodyAnswers(int interval = 1000)
    {
      ProductView::finderSetup = deskskim::discovery::Finder::Setup{
          [] { return QList<deskskim::discovery::Network>{}; }, 1, interval};
    }

    bool ready = false;
    int queries = 0;
    QList<deskskim::discovery::Answer> answers;
    QUdpSocket socket;
  };

  // Profiles of the sound tests: encrypted, with the extension channel as given.
  static void prepareSound(const QTemporaryDir &profile, Settings::CoreMode mode, bool extensions = true)
  {
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, mode);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Security::CheckPeers, true);
    Settings::setValue(Settings::Security::ExtensionChannel, extensions);
    Settings::setValue(deskskim::product::kAppearance, QStringLiteral("light"));
  }

  static bool writeFile(const QString &path, const QByteArray &content)
  {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
  }

  static QJsonObject playingSnapshot(const QString &output, const QString &device = {})
  {
    return {{"version", 1}, {"focus", device.isEmpty() ? QStringLiteral("Studio-PC") : device},
            {"microphoneMode", "off"}, {"returnOutput", output}, {"returnDevice", device},
            {"devices", QJsonArray{QJsonObject{{"name", "Studio-PC"}, {"primary", true}, {"input", true}},
                                   QJsonObject{{"name", "MacBook"}, {"input", true}}}}};
  }

  static bool shows(QWidget *parent, const QString &text)
  {
    return parent && std::ranges::any_of(parent->findChildren<QLabel *>(), [&](const QLabel *label) {
             return label->isVisible() && label->text() == text;
           });
  }

  // The row of a file, on the page or in the QR window.
  static TransferRow *fileRow(QWidget *parent, const QString &name)
  {
    for (auto *label : parent->findChildren<QLabel *>())
      if (label->isVisible() && label->text() == name)
        if (auto *row = dynamic_cast<TransferRow *>(label->parentWidget()))
          return row;
    return nullptr;
  }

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
      QTest::qWait(300); // the layout settles in steps
      const auto image = window.grab().toImage();
      QCOMPARE(image.deviceIndependentSize().toSize(), QSize(1120, 800));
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
    FakeControllers::nobodyAnswers();
    SoundCheck::neverReal();
  }

  void listsTheControllersOnTheNetwork()
  {
    using deskflow::core::ConnectionState;
    using deskflow::core::ProcessState;
    const auto identity = [](char digit) { return QString(64, digit); };
    const deskskim::discovery::Answer office{{}, identity('1'), "Windows", "office-pc", 24800};
    const deskskim::discovery::Answer home{{}, identity('2'), "", "home-pc", 24900};
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("MacBook"));
    Settings::setValue(Settings::Core::Port, 24800);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    FakeControllers network(100);
    QVERIFY(network.ready);
    MainWindow window;
    window.resize(1080, 740);
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    const auto stop = qScopeGuard([&] { core.setProcessState(ProcessState::Stopped); });
    int starts = 0;
    view->m_switchAddress = [&] {
      ++starts;
      core.setProcessState(ProcessState::Stopped);
      core.setProcessState(ProcessState::Started);
      core.setConnectionState(ConnectionState::Connecting);
    };
    const auto row = [&](int index) { return view->m_found.at(index); };
    const auto whole = [](const QPushButton *item) { return item->isVisible() && item->width() >= item->sizeHint().width(); };

    // Nothing is asked before the page is on screen.
    QVERIFY(!view->m_finder->isSearching());
    window.show();
    QTRY_VERIFY(view->m_finder->isSearching());
    QVERIFY(!view->m_connection->isVisible());
    QVERIFY(shows(view, QStringLiteral("正在找主控…")));
    QVERIFY(shows(view, QStringLiteral("请确认主控正在共享，并且两台电脑在同一个网络。")));
    QVERIFY(shows(view, QStringLiteral("列表里没有时，填主控「添加设备」里显示的地址。")));
    QVERIFY(!view->m_searchAgain->isVisible());

    // Five questions, then the user decides.
    QTRY_VERIFY(!view->m_finder->isSearching());
    QCOMPARE(network.queries, 5);
    QVERIFY(shows(view, QStringLiteral("没有找到主控")));
    QVERIFY(shows(view, QStringLiteral("再找一次，或者直接填地址。")));
    QVERIFY(whole(view->m_searchAgain) && view->m_searchAgain->isEnabled());

    network.answers = {office, home};
    view->m_searchAgain->click();
    QTRY_COMPARE(view->m_found.size(), 2);
    QVERIFY(view->m_finder->isSearching() && !view->m_searchAgain->isEnabled());
    QVERIFY(!view->m_noneFound->isVisible());
    QVERIFY(shows(view, QStringLiteral("选一台主控，再核对两台电脑上的配对码。")));
    QTRY_VERIFY(shows(view, QStringLiteral("office-pc")) && shows(view, QStringLiteral("Windows，127.0.0.1")));
    // The port is part of the address when it is not the usual one, and a system may be unknown.
    QVERIFY(shows(view, QStringLiteral("home-pc")) && shows(view, QStringLiteral("127.0.0.1:24900")));
    for (int index : {0, 1}) {
      QTRY_VERIFY(whole(row(index).connect));
      QVERIFY(row(index).connect->isEnabled() && row(index).connect->objectName().isEmpty());
    }
    QVERIFY(!row(0).line->property("divided").toBool() && row(1).line->property("divided").toBool());
    QCOMPARE(view->m_searchAgain->nextInFocusChain(), row(0).connect);
    QCOMPARE(row(0).connect->nextInFocusChain(), row(1).connect);

    // Searching again keeps the rows in place, and drops the one that does not answer any more at the end.
    QTRY_VERIFY(!view->m_finder->isSearching());
    network.answers = {home};
    view->m_searchAgain->click();
    QCOMPARE(view->m_found.size(), 2);
    QTRY_COMPARE(view->m_found.size(), 1);
    QCOMPARE(row(0).identity, home.identity);
    QCOMPARE(row(0).connect->objectName(), QStringLiteral("primary"));
    QVERIFY(!row(0).line->property("divided").toBool());

    // Leaving the page, hiding the window and being connected all end the search.
    const auto quiet = [&] {
      QTest::qWait(50); // questions already on their way
      const auto before = network.queries;
      QTest::qWait(250);
      return !view->m_finder->isSearching() && network.queries == before;
    };
    view->m_searchAgain->click();
    QVERIFY(view->m_finder->isSearching());
    view->selectPage(ProductView::Files);
    QVERIFY(quiet());
    view->selectPage(ProductView::Devices);
    QVERIFY(view->m_finder->isSearching() && view->m_found.isEmpty());
    // MainWindow has a hide() of its own, which hides the app on macOS.
    static_cast<QWidget &>(window).hide();
    QVERIFY(quiet());
    window.show();
    QTRY_VERIFY(view->m_finder->isSearching());
    if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
      window.hide();
      QVERIFY(quiet());
      window.showAndActivate();
      QTRY_VERIFY(view->m_finder->isSearching());
    }
    core.setProcessState(ProcessState::Started);
    core.setConnectionState(ConnectionState::Connected);
    view->refresh();
    QVERIFY(quiet());
    QVERIFY(view->m_connection->isVisible() && !view->m_foundPanel->isVisible());
    QVERIFY(shows(view, QStringLiteral("更换地址后，需要在两台电脑上重新核对配对码。")));
    core.setConnectionState(ConnectionState::Disconnected);
    core.setProcessState(ProcessState::Stopped);
    network.answers = {office, home};
    view->refresh();
    QVERIFY(!view->m_connection->isVisible());
    QTRY_COMPARE(view->m_found.size(), 2);

    // What the network says is only text, however long. The narrowest window still shows it.
    auto strange = office;
    strange.name = QStringLiteral("<b>") + QString(80, u'W');
    network.answers = {strange, home};
    QTRY_VERIFY(!view->m_finder->isSearching());
    view->m_searchAgain->click();
    QTRY_COMPARE(row(0).name->text(), strange.name);
    window.resize(window.minimumSize());
    QCoreApplication::processEvents();
    const auto *scroll = qobject_cast<QScrollArea *>(view->m_pages->currentWidget());
    QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    QVERIFY(whole(row(0).connect) && row(0).connect->mapTo(view, QPoint(row(0).connect->width(), 0)).x() <= view->width());
    window.resize(1080, 740);

    // The way on is the usual one: the address, then the code of an unknown controller.
    row(1).connect->click();
    QCOMPARE(starts, 1);
    QCOMPARE(Settings::value(Settings::Client::RemoteHost).toString(), QStringLiteral("127.0.0.1:24900"));
    QCOMPARE(view->m_address->text(), QStringLiteral("127.0.0.1:24900"));
    QCOMPARE(row(1).connect->text(), QStringLiteral("正在连接"));
    QVERIFY(!row(1).connect->isEnabled());
    QTRY_VERIFY(whole(row(1).connect));
    QCOMPARE(row(0).connect->text(), QStringLiteral("连接"));
    QVERIFY(row(0).connect->isEnabled());
    // This is the first attempt, so nothing was lost.
    QCOMPARE(view->m_homeTitle->text(), QStringLiteral("正在连接 127.0.0.1:24900"));
    // The user can still change to the other one.
    row(0).connect->click();
    QCOMPARE(starts, 2);
    QCOMPARE(Settings::value(Settings::Client::RemoteHost).toString(), QStringLiteral("127.0.0.1"));
    QVERIFY(row(1).connect->isEnabled() && !row(0).connect->isEnabled());
    bool asked = false;
    QTimer::singleShot(0, &window, [&] {
      auto *dialog = qobject_cast<FingerprintDialog *>(QApplication::activeModalWidget());
      asked = dialog;
      if (dialog)
        dialog->reject();
    });
    core.onCoreIpcMessageReceived(QStringLiteral("peerFingerprint"), identity('1'));
    QVERIFY(asked);
    FingerprintDatabase trusted;
    trusted.read(window.trustedFingerprintDatabase());
    QVERIFY(!trusted.isTrusted({QCryptographicHash::Sha256, QByteArray::fromHex(identity('1').toLatin1())}));
  }

  // The list and the automatic recovery look at the same time, and neither ends the other.
  void listAndRecoverySearchSideBySide()
  {
    using deskflow::core::ConnectionState;
    using deskflow::core::ProcessState;
    const QByteArray certificate(32, 'p');
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Core::Port, 24800);
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Client::RemoteHost, QStringLiteral("192.0.2.7"));
    Settings::setValue(QStringLiteral("deskskimProduct/pairedHosts"),
                       QVariantMap{{QString::fromLatin1(certificate.toHex()), "192.0.2.7"}});
    FakeControllers network(100);
    QVERIFY(network.ready);
    MainWindow window;
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    const auto stop = qScopeGuard([&] { core.setProcessState(ProcessState::Stopped); });
    QVERIFY(QDir().mkpath(QFileInfo(window.trustedFingerprintDatabase()).path()));
    QVERIFY(FingerprintDatabase::updateTrusted(window.trustedFingerprintDatabase(),
                                               {QCryptographicHash::Sha256, certificate}, true));
    delete view->m_recovery;
    view->m_recovery = new deskskim::discovery::Recovery(*ProductView::finderSetup, {{150}, 60'000}, view);
    view->followRecovery();
    int restarts = 0;
    view->m_switchAddress = [&restarts] { ++restarts; };
    core.setProcessState(ProcessState::Started);
    core.setConnectionState(ConnectionState::Connecting);
    window.show();
    QTRY_VERIFY(view->m_finder->isSearching());
    QTest::qWait(250);
    QVERIFY(view->m_finder->isSearching());
    network.answers = {{{}, deskskim::peer::desktopIdentity(certificate), "Windows", "office-pc", 24800}};
    QTRY_COMPARE(restarts, 1);
    QCOMPARE(deskskim::discovery::foundAddress().address, QStringLiteral("127.0.0.1"));
    QTRY_COMPARE(view->m_found.size(), 1);
    QVERIFY(view->m_recovery->isTrying());
    // The end of one search leaves the attempt of the other alone.
    QTRY_VERIFY(!view->m_finder->isSearching());
    view->selectPage(ProductView::Files);
    QVERIFY(view->m_recovery->isTrying());
    QCOMPARE(restarts, 1);
    QCOMPARE(Settings::value(Settings::Client::RemoteHost).toString(), QStringLiteral("192.0.2.7"));
  }

  void rendersTheConnectPage()
  {
    if (qEnvironmentVariableIsEmpty("DESKSKIM_DESIGN_SCREENSHOTS"))
      QSKIP("Set DESKSKIM_DESIGN_SCREENSHOTS to a folder");
    namespace prefs = deskskim::product;
    using deskflow::core::ConnectionState;
    using deskflow::core::ProcessState;
    const QDir output(qEnvironmentVariable("DESKSKIM_DESIGN_SCREENSHOTS"));
    const bool english = qEnvironmentVariable("DESKSKIM_DESIGN_LANGUAGE") == "en";
    const auto quiet = qScopeGuard([] {
      FakeControllers::nobodyAnswers();
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    const deskskim::discovery::Controller office{"office-pc", "Windows", "1", {"192.168.1.20"}, 24800};
    const deskskim::discovery::Controller home{"home-pc", "Windows", "2", {"192.168.1.35"}, 24800};
    for (const auto &theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
      const auto suffix = (theme == "dark" ? QStringLiteral("--dark") : QString{}) + (english ? QStringLiteral("--en") : QString{});
      const auto shoot = [&](MainWindow &window, const QString &name) {
        window.m_product->refresh();
        QTest::qWait(250);
#ifdef Q_OS_MACOS
        window.m_product->m_accessibilityNotice->hide();
#endif
        QTest::qWait(30);
        const auto cut = [&] {
          for (const auto *item : window.m_product->m_pages->currentWidget()->findChildren<QPushButton *>())
            if (item->isVisible() && item->width() < item->sizeHint().width())
              return item->text();
          return QString{};
        }();
        QVERIFY2(cut.isEmpty(), qPrintable(cut));
        QVERIFY(window.grab().save(output.filePath(name + suffix + ".png")));
      };
      const auto prepare = [&](const QString &name, Settings::CoreMode mode, const QString &self, QTemporaryDir &profile) {
        Settings::setSettingsFile(profile.filePath(name + ".ini"));
        Settings::setStateFile(profile.filePath(name + "-state.ini"));
        Settings::setValue(Settings::Core::CoreMode, mode);
        Settings::setValue(Settings::Core::ComputerName, self);
        Settings::setValue(Settings::Core::Port, 24800);
        Settings::setValue(Settings::Security::TlsEnabled, true);
        Settings::setValue(Settings::Security::ExtensionChannel, true);
        Settings::setValue(Settings::Security::ClipboardChannel, true);
        Settings::setValue(prefs::kAllowCapture, true);
        Settings::setValue(prefs::kFiles, true);
        Settings::setValue(prefs::kAllowLock, true);
        Settings::setValue(prefs::kAppearance, theme);
        if (english)
          I18N::setLanguage("en");
      };
      QTemporaryDir profile;
      QVERIFY(profile.isValid());
      {
        prepare(QStringLiteral("client"), Settings::CoreMode::Client, QStringLiteral("MacBook"), profile);
        FakeControllers::nobodyAnswers(100'000);
        MainWindow window;
        auto *view = window.m_product;
        auto &core = window.m_coreProcess;
        const auto stop = qScopeGuard([&] { core.setProcessState(ProcessState::Stopped); });
        window.resize(1080, 740);
        window.show();
        shoot(window, QStringLiteral("desktop-connect--searching"));
        view->showFoundController(office);
        shoot(window, QStringLiteral("desktop-connect--one-searching"));
        view->keepFoundControllers({});
        view->m_finder->stop();
        shoot(window, QStringLiteral("desktop-connect--none"));
        view->showFoundController(office);
        shoot(window, QStringLiteral("desktop-connect--one"));
        view->showFoundController(home);
        shoot(window, QStringLiteral("desktop-connect"));
        window.resize(window.minimumSize());
        shoot(window, QStringLiteral("desktop-connect--narrow"));
        window.resize(1080, 740);
        window.setProductAddress(QStringLiteral("192.168.1.20"));
        core.setProcessState(ProcessState::Started);
        core.setConnectionState(ConnectionState::Connecting);
        shoot(window, QStringLiteral("desktop-connect--connecting"));
        Settings::setValue(QStringLiteral("deskskimProduct/knownHost"),
                           QVariantMap{{"address", "192.168.1.20"}, {"name", "office-pc"}, {"system", "Windows"}});
        core.setConnectionState(ConnectionState::Connected);
        shoot(window, QStringLiteral("desktop-connect--connected"));
        core.setConnectionState(ConnectionState::Disconnected);
        shoot(window, QStringLiteral("desktop-connect--lost"));
      }
      {
        prepare(QStringLiteral("host"), Settings::CoreMode::Server, QStringLiteral("office-pc"), profile);
        MainWindow window;
        auto *view = window.m_product;
        window.serverConfig().addClient(QStringLiteral("MacBook"));
        window.serverConfig().addClient(QStringLiteral("omarchy"));
        window.resize(1080, 740);
        window.show();
        view->selectPage(ProductView::Controller);
        shoot(window, QStringLiteral("desktop-keys"));
        view->m_shortcuts[ProductView::LightShortcut].edit->click();
        shoot(window, QStringLiteral("desktop-keys--recording"));
        const QKeyEvent used(QEvent::KeyPress, Qt::Key_K, kControlAlt);
        view->recordShortcut(ProductView::LightShortcut, used);
        view->setRecording(ProductView::LockShortcut, true);
        view->recordShortcut(ProductView::LockShortcut, used);
        shoot(window, QStringLiteral("desktop-keys--conflict"));
        view->setRecording(ProductView::LockShortcut, false);
        window.resize(window.minimumSize());
        shoot(window, QStringLiteral("desktop-keys--narrow"));
      }
    }
  }

  void followsThePairedControllerToANewAddress_data()
  {
    QTest::addColumn<QString>("host");
    QTest::newRow("address") << QStringLiteral("192.0.2.7");
    QTest::newRow("name") << QStringLiteral("studio.invalid");
    // The port in the address counts, not the one in the settings.
    QTest::newRow("address and port") << QStringLiteral("192.0.2.7:24900");
    QTest::newRow("name and port") << QStringLiteral("studio.invalid:24900");
    QTest::newRow("several addresses") << QStringLiteral("192.0.2.7:24900,studio.invalid");
  }

  // A controller got another address. Everything here happens without the user.
  void followsThePairedControllerToANewAddress()
  {
    using namespace deskskim::discovery;
    using deskflow::core::ConnectionState;
    using deskflow::core::ProcessState;
    QFETCH(QString, host);
    const auto chosen = host.split(u',');
    const auto port24900 = host.contains(QStringLiteral(":24900"));
    const auto hostName = endpoint(chosen.first()).host;
    const auto with = [&chosen](const QString &found, bool first) {
      return first ? QStringList(found) + chosen : chosen + QStringList(found);
    };
    const auto local = QStringLiteral("127.0.0.1");
    const auto here = port24900 ? local + QStringLiteral(":24900") : local;
    const auto pairedHosts = QStringLiteral("deskskimProduct/pairedHosts");
    const QString paired(64, 'a'), alsoPaired(64, 'c'), stranger(64, 'b');
    const auto sha256 = [](const QString &id) {
      return Fingerprint{QCryptographicHash::Sha256, QByteArray::fromHex(id.toLatin1())};
    };
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("MacBook"));
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Client::RemoteHost, host);
    Settings::setValue(pairedHosts, QVariantMap{{paired, host}, {alsoPaired, "192.0.2.8"}});
    Settings::setValue(QStringLiteral("deskskimProduct/knownHost"), QVariantMap{{"address", host}, {"name", "Studio"}});

    MainWindow window;
    auto &core = window.m_coreProcess;
    auto *view = window.m_product;
    const auto stop = qScopeGuard([&] { core.setProcessState(ProcessState::Stopped); });
    QVERIFY(QDir().mkpath(QFileInfo(window.trustedFingerprintDatabase()).path()));
    for (const auto &id : {paired, alsoPaired})
      QVERIFY(FingerprintDatabase::updateTrusted(window.trustedFingerprintDatabase(), sha256(id), true));
    // A question to the user would wait for an answer.
    bool asked = false;
    QTimer watch;
    connect(&watch, &QTimer::timeout, &watch, [&asked] {
      if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        asked = true;
        dialog->reject();
      }
    });
    watch.start(50);

    QUdpSocket free;
    QVERIFY(free.bind(QHostAddress::LocalHost, 0));
    const auto port = free.localPort();
    free.close();
    const auto networks = [] {
      const QHostAddress local(QHostAddress::LocalHost);
      return QList<Network>{{local, 8, 0, local}};
    };
    delete view->m_recovery;
    view->m_recovery = new Recovery({networks, port, 20}, {{40}, 60'000}, view);
    view->followRecovery();
    int restarts = 0;
    view->m_switchAddress = [&] {
      ++restarts;
      core.setProcessState(ProcessState::Stopped);
      core.setProcessState(ProcessState::Started);
    };
    const auto tried = [&core](const QString &address) {
      core.onCoreIpcMessageReceived(QStringLiteral("tryingController"), address);
    };
    const auto reached = [&](const QString &id, const QString &address) {
      tried(address);
      core.onCoreIpcMessageReceived(QStringLiteral("verifiedController"), id + u' ' + address);
    };
    const auto refused = [&](const QString &id, const QString &address) {
      tried(address);
      core.onCoreIpcMessageReceived(QStringLiteral("peerFingerprint"), id);
    };
    const auto untouched = [&] {
      return Settings::value(Settings::Client::RemoteHost).toString() == host && serverAddresses() == chosen &&
             Settings::value(pairedHosts).toMap().value(paired).toString() == host;
    };
    // Listens on this computer only. A Responder would make Windows ask about the firewall.
    QUdpSocket controller;
    QVERIFY(controller.bind(QHostAddress::LocalHost, port));
    QString answering;
    connect(&controller, &QUdpSocket::readyRead, &controller, [&] {
      while (controller.hasPendingDatagrams()) {
        const auto query = controller.receiveDatagram();
        if (const auto token = parseQuery(query.data()))
          controller.writeDatagram(query.makeReply(answerPacket({*token, answering, "macOS", "Studio", quint16(port24900 ? 24900 : 24800)})));
      }
    });
    const auto identity = [&](const QString &id) { return deskskim::peer::desktopIdentity(sha256(id).data); };
    Settings::setValue(Settings::Core::Port, 24800);

    // Another controller, paired or not, is not a replacement.
    core.setProcessState(ProcessState::Started);
    core.setConnectionState(ConnectionState::Connecting);
    for (const auto &id : {stranger, alsoPaired}) {
      answering = identity(id);
      view->refresh();
      QTest::qWait(300);
      QCOMPARE(restarts, 0);
      QVERIFY(untouched());
    }

    answering = identity(paired);
    // Not while the user has it stopped, and not while it is connected.
    core.setProcessState(ProcessState::Stopped);
    view->refresh();
    QTest::qWait(300);
    QCOMPARE(restarts, 0);
    core.setProcessState(ProcessState::Started);
    core.setConnectionState(ConnectionState::Connected);
    view->refresh();
    QTest::qWait(300);
    QCOMPARE(restarts, 0);
    QVERIFY(untouched());

    // It only claims to be the paired one: back to the address in the settings, without a question.
    core.setConnectionState(ConnectionState::Connecting);
    view->refresh();
    QTRY_COMPARE(restarts, 1);
    QCOMPARE(Settings::value(Settings::Client::RemoteHost).toString(), host);
    QCOMPARE(serverAddresses(), with(here, true));
    // The chosen address belongs to a stranger meanwhile. That says nothing about the found one.
    refused(stranger, hostName);
    QCOMPARE(restarts, 1);
    QCOMPARE(serverAddresses(), with(here, true));
    refused(stranger, local);
    QCOMPARE(restarts, 2);
    QVERIFY(untouched());
    QTRY_COMPARE(restarts, 3);
    reached(alsoPaired, local);
    QCOMPARE(restarts, 4);
    QVERIFY(untouched());

    // It is reachable, but has a reason to refuse the session. Looking elsewhere would not help.
    QTRY_COMPARE(restarts, 5);
    reached(paired, hostName);
    QVERIFY(untouched());
    view->refresh();
    QTest::qWait(300);
    QCOMPARE(restarts, 5);
    // The name or address leads to another paired controller. The chosen one is still the one to look for.
    view->m_answered.setInterval(10);
    reached(alsoPaired, hostName);
    QCOMPARE(view->pairedController(), paired);

    // The paired controller itself.
    QTRY_COMPARE(restarts, 6);
    reached(paired, local);
    core.setConnectionState(ConnectionState::Connected);
    view->refresh();
    QCOMPARE(restarts, 6);
    const bool isName = host.contains(QStringLiteral("studio"));
    QCOMPARE(Settings::value(Settings::Client::RemoteHost).toString(), isName ? host : here);
    QCOMPARE(serverAddresses(), isName ? with(here, false) : QStringList(here));
    QCOMPARE(view->m_address->text(), isName ? host : here);
    QCOMPARE(Settings::value(pairedHosts).toMap().value(paired).toString(), isName ? host : here);
    QCOMPARE(Settings::value(pairedHosts).toMap().value(alsoPaired).toString(), QStringLiteral("192.0.2.8"));
    QCOMPARE(view->pairedController(), paired);
    QVERIFY(!asked);
    if (isName) {
      // A stranger behind the name: the found address has its turn before the user is asked.
      core.setConnectionState(ConnectionState::Connecting);
      refused(stranger, hostName);
      QVERIFY(!asked);
      QCOMPARE(serverAddresses(), with(here, false));
      // The name leads to a controller that was once paired under it. It is used for now, and the chosen one is kept.
      const auto hosts = Settings::value(pairedHosts).toMap();
      Settings::setValue(pairedHosts, QVariantMap{{paired, host}, {alsoPaired, host}});
      reached(alsoPaired, hostName);
      QCOMPARE(view->pairedController(), paired);
      QCOMPARE(serverAddresses(), with(here, false));
      // Pairing at this address is what changes the choice.
      const auto found = foundAddress();
      view->choseController(alsoPaired);
      QCOMPARE(view->pairedController(), alsoPaired);
      QCOMPARE(serverAddresses(), chosen);
      view->choseController(paired);
      setFoundAddress(found);
      Settings::setValue(pairedHosts, hosts);
      // Another paired controller has the found address now.
      reached(alsoPaired, local);
      QCOMPARE(restarts, 7);
      QVERIFY(untouched());
      QCOMPARE(view->pairedController(), paired);
    }
    // The user stops it during an attempt, which leaves nothing behind.
    setFoundAddress({local, paired, false});
    core.setProcessState(ProcessState::Stopped);
    view->refresh();
    QCOMPARE(foundAddress().address, QString());

    // An address typed by the user belongs to nobody yet, and an unpaired controller is not looked for.
    window.setProductAddress(QStringLiteral("192.0.2.9"));
    QCOMPARE(view->pairedController(), QString());
    QCOMPARE(serverAddresses(), QStringList("192.0.2.9"));
    window.setProductAddress(isName ? host : here);
    QCOMPARE(view->pairedController(), paired);
    QVERIFY(window.removeTrust(sha256(paired)));
    QCOMPARE(view->pairedController(), QString());
  }

  void readsPointerSpeedsByDevice()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    const auto before = prefs::coreSettings();
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("Mac")), 1.0);
    Settings::setValue(prefs::kPointerSpeeds, QVariantMap{
        {"Mac", 1.25}, {"Windows", 3.0}, {"Linux", 0.25}, {"invalid", "slow"}, {"boolean", false}
    });
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("Mac")), 1.25);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("Windows")), 2.0);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("Linux")), 0.5);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("invalid")), 1.0);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("boolean")), 1.0);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("unknown")), 1.0);
    QCOMPARE(prefs::coreSettings(), before);
  }

  void pointerSpeedActionRoundTripsAndValidatesInput()
  {
    namespace prefs = deskskim::product;
    const auto device = QStringLiteral("设备=A:B");
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    const auto restoreLocale = qScopeGuard([] { QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China)); });
    const auto action = prefs::pointerSpeedAction(device, 1.25);
    QVERIFY(action.startsWith(QStringLiteral("pointerSpeed:1.25:")));
    QVERIFY(!action.contains(u'='));
    const auto parsed = prefs::parsePointerSpeedAction(action);
    QVERIFY(parsed);
    QCOMPARE(parsed->first, device);
    QCOMPARE(parsed->second, 1.25);

    const auto nameLimit = QString(170, u'中') + QStringLiteral("ab");
    const auto minimum = prefs::parsePointerSpeedAction(prefs::pointerSpeedAction(nameLimit, 0.5));
    QVERIFY(minimum);
    QCOMPARE(minimum->first, nameLimit);
    QCOMPARE(minimum->second, 0.5);
    const auto maximum = prefs::parsePointerSpeedAction(prefs::pointerSpeedAction(device, 2.0));
    QVERIFY(maximum);
    QCOMPARE(maximum->second, 2.0);

    const auto withZeros = [](int zeros) {
      return QStringLiteral("pointerSpeed:1.%1:eA").arg(QString(zeros, u'0'));
    };
    QCOMPARE(withZeros(1006).size(), 1024);
    QVERIFY(prefs::parsePointerSpeedAction(withZeros(1006)));
    QVERIFY(!prefs::parsePointerSpeedAction(withZeros(1007)));

    for (const auto invalid : {"pointerSpeed:1", "pointerSpeed:1:YQ:extra", "other:1:YQ", "pointerSpeed::YQ",
                               "pointerSpeed:slow:YQ", "pointerSpeed:1,25:YQ", "pointerSpeed:nan:YQ",
                               "pointerSpeed:inf:YQ", "pointerSpeed:0.49:YQ", "pointerSpeed:2.01:YQ",
                               "pointerSpeed:1:", "pointerSpeed:1:YQ==", "pointerSpeed:1:Y!", "pointerSpeed:1:Y",
                               "pointerSpeed:1:YR", "pointerSpeed:1:YQ\n", "pointerSpeed:1:YQBi", "pointerSpeed:1:wIA"})
      QVERIFY2(!prefs::parsePointerSpeedAction(QString::fromLatin1(invalid)), invalid);
    QVERIFY(!prefs::parsePointerSpeedAction(prefs::pointerSpeedAction(QString(171, u'中'), 1.0)));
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

  void phoneCardOpensTheQrWindow()
  {
    PhoneService service;
    QVERIFY(service.listening);
    FilesPage page;
    // The card needs neither sharing nor another computer.
    QVERIFY(shows(page.panel, QStringLiteral("手机")) && shows(page.panel, QStringLiteral("未连接，扫码就能互传文件")));
    QVERIFY(!button(*page.panel, QStringLiteral("断开手机"), true));
    QCOMPARE(service.starts, 0);
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    auto *dialog = page.dialog();
    QVERIFY(dialog && dialog->isModal());
    QVERIFY(shows(dialog, QStringLiteral("用手机扫码传文件")) && shows(dialog, QStringLiteral("正在准备二维码")));
    QTRY_VERIFY(!service.last("start").isEmpty());
    const auto start = service.last("start");
    QVERIFY(start["encrypted"].isBool() && !start["encrypted"].toBool());
    QCOMPARE(start["computer"].toString(), QStringLiteral("Studio-PC"));

    service.networks();
    service.code();
    QTRY_VERIFY(shows(dialog, QStringLiteral("正在等手机扫码")));
    QVERIFY(shows(dialog, QStringLiteral("192.168.1.20:24883/#k7qm2x")));
    QVERIFY(shows(dialog, QStringLiteral("传输没有加密，只在信得过的 Wi-Fi 里使用。可以在「设置 → 权限」里打开加密。")));
    QVERIFY(!shows(dialog, QStringLiteral("手机会先提示连接不安全，照下面的步骤继续。")));
    QVERIFY(!dialog->findChild<QComboBox *>()->isVisible());
    const auto advice = QStringLiteral("手机先关掉 VPN。");
    QVERIFY(!shows(dialog, advice));
    button(*dialog, QStringLiteral("手机打不开？"))->click();
    QVERIFY(shows(dialog, advice));
#ifdef Q_OS_WIN
    constexpr bool windows = true;
#else
    constexpr bool windows = false;
#endif
    const auto labels = dialog->findChildren<QLabel *>();
    QCOMPARE(std::ranges::any_of(labels, [](const QLabel *label) {
      return label->isVisible() && label->text().contains(QStringLiteral("改成「专用网络」"));
    }), windows);

    // Closing the window without a phone ends the code.
    button(*dialog, QStringLiteral("关闭"))->click();
    QTRY_VERIFY(!service.last("window").isEmpty());
    QVERIFY(!service.last("window")["open"].toBool(true));
    service.end("closed");
    QTRY_COMPARE(page.session->state(), PhoneSession::State::Idle);
    QVERIFY(shows(page.panel, QStringLiteral("未连接，扫码就能互传文件")));

    // The next window has a new process and a new code. With a phone, closing the window changes nothing.
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QTRY_COMPARE(service.starts, 2);
    service.code();
    service.phone();
    QTRY_VERIFY(page.session->linked());
    dialog = page.dialog();
    QVERIFY(shows(dialog, QStringLiteral("iPhone 已连接")) && !shows(dialog, QStringLiteral("正在等手机扫码")));
    QVERIFY(button(*dialog, QStringLiteral("断开")) && button(*dialog, QStringLiteral("选文件发给手机"), true));
    button(*dialog, QStringLiteral("关闭"))->click();
    QTRY_VERIFY(!service.last("window").isEmpty());
    QVERIFY(!page.dialog() && page.session->linked());
    QVERIFY(shows(page.panel, QStringLiteral("iPhone")) && shows(page.panel, QStringLiteral("已连接")));
    QVERIFY(!button(*page.panel, QStringLiteral("显示二维码")));
    button(*page.panel, QStringLiteral("断开手机"), true)->click();
    QCOMPARE(page.session->state(), PhoneSession::State::Idle);
    QTRY_VERIFY(!service.last("disconnect").isEmpty());
    QTRY_VERIFY(page.session->findChildren<QProcess *>().isEmpty());
    QVERIFY(button(*page.panel, QStringLiteral("显示二维码")));
  }

  // The help inside the app explains, in both languages, how to find a controller, what turning on the screens does
  // not do, how to use a phone, and what encryption does not do.
  void helpExplainsTheFeatures()
  {
    // Packages take these files. The build folder has a copy, which can be older.
    const auto help = QFileInfo(QStringLiteral(__FILE__)).dir().filePath(QStringLiteral("../../../docs/HelpMain.md"));
    QVERIFY2(QFile::exists(help), qPrintable(help));
    HelpDialog dialog(nullptr, QUrl::fromLocalFile(help));
    dialog.setStyleSheet(ProductView::styleSheetForWindow()); // as it looks below the main window
    auto *browser = dialog.findChild<QTextBrowser *>();
    QVERIFY(browser);
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    const auto explains = [&](const QString &heading, const QStringList &words, const QString &screenshot) {
      // From the heading to the next one.
      QString section;
      bool inside = false;
      for (auto block = browser->document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel() > 0) {
          if (inside)
            break;
          inside = block.text().contains(heading);
        }
        if (inside)
          section += block.text() + QLatin1Char('\n');
      }
      if (section.isEmpty()) {
        qWarning().noquote() << "The help has no section" << heading;
        return false;
      }
      for (const auto &word : words) {
        if (!section.contains(word)) {
          qWarning().noquote() << "The help does not mention" << word;
          return false;
        }
      }
      if (screenshots.isEmpty())
        return true;
      dialog.resize(860, 720);
      dialog.show();
      browser->moveCursor(QTextCursor::Start);
      browser->find(heading);
      auto *bar = browser->verticalScrollBar();
      bar->setValue(bar->value() + browser->cursorRect().top() - 16);
      return dialog.grab().save(QDir(screenshots).filePath(screenshot));
    };
    QVERIFY(explains(QStringLiteral("开始使用"),
                     {QStringLiteral("「开始共享」"), QStringLiteral("点列表里主控旁边的「连接」"), QStringLiteral("「添加设备」"),
                      QStringLiteral("一定要核对"), QStringLiteral("自己重新连接"), QStringLiteral("点「核对配对码…」"),
                      QStringLiteral("「设置 → 高级 → 已配对的设备」")},
                     QStringLiteral("help-connect.png")));
    QVERIFY(explains(QStringLiteral("常见问题"),
                     {QStringLiteral("列表里没有主控"), QStringLiteral("放行 UDP 24881"), QStringLiteral("「手机打不开？」")},
                     QStringLiteral("help-questions.png")));
    QVERIFY(explains(QStringLiteral("点亮全部屏幕"),
                     {QStringLiteral("「快捷操作」"), QStringLiteral("锁着的不会解锁，睡眠的叫不醒"), QStringLiteral("主控和那台设备都要打开扩展功能"),
                      QStringLiteral("0.2.1 及更早版本的设备和 Ubuntu 的屏幕点不亮")},
                     QStringLiteral("help-screens.png")));
    QVERIFY(explains(QStringLiteral("Getting started"),
                     {QStringLiteral("“Start sharing”"), QStringLiteral("“Connect” next to the controller in the list"),
                      QStringLiteral("“Add device”"), QStringLiteral("always compare"), QStringLiteral("reconnects by itself"),
                      QStringLiteral("click “Compare pairing code…”"), QStringLiteral("Settings → Advanced → Paired devices")},
                     QStringLiteral("help-connect-en.png")));
    QVERIFY(explains(QStringLiteral("Common questions"),
                     {QStringLiteral("The controller is not in the list"), QStringLiteral("must allow UDP 24881"),
                      QStringLiteral("“Phone cannot open it?”")},
                     QStringLiteral("help-questions-en.png")));
    QVERIFY(explains(QStringLiteral("Turn on all screens"),
                     {QStringLiteral("Locked computers stay locked"), QStringLiteral("asleep do not wake up"),
                      QStringLiteral("both the controller and the device need extended features"),
                      QStringLiteral("0.2.1 or earlier, or of a computer with Ubuntu")},
                     QStringLiteral("help-screens-en.png")));
    QVERIFY(explains(QStringLiteral("在主控听被控电脑的声音"),
                     {QStringLiteral("「在主控播放这台电脑的声音」"), QStringLiteral("「允许播放」"), QStringLiteral("主控窗口底部出现「现在重连」时点它"),
                      QStringLiteral("还没开始共享就点「开始共享」"), QStringLiteral("还没连接就点「连接」"), QStringLiteral("只点一边不够"),
                      QStringLiteral("主控要用 Windows"),
                      QStringLiteral("macOS 14.2 以上、Ubuntu 或 Omarchy"), QStringLiteral("口型不一定对得上"), QStringLiteral("建议戴耳机"),
                      QStringLiteral("更新 DeskSkim 后可能要重新授权"), QStringLiteral("「系统设置 → 隐私与安全性 → 录屏与系统录音」"),
                      QStringLiteral("认不出来"), QStringLiteral("名为 DeskSkim 的输出，这是正常的"), QStringLiteral("自己指定了输出设备的程序")},
                     QStringLiteral("help-sound.png")));
    QVERIFY(explains(QStringLiteral("Hear controlled computers on the controller"),
                     {QStringLiteral("“Play this computer's sound on the controller”"), QStringLiteral("“Allow”"),
                      QStringLiteral("If “Reconnect now” appears at the bottom of that window"),
                      QStringLiteral("If sharing has not started yet, click “Start sharing”"), QStringLiteral("If it is not connected yet, click “Connect”"), QStringLiteral("one of them is not enough"),
                      QStringLiteral("The controller must run Windows"), QStringLiteral("macOS 14.2 or later, Ubuntu or Omarchy"),
                      QStringLiteral("lips may not match"), QStringLiteral("Use headphones"), QStringLiteral("may need permission again"),
                      QStringLiteral("System Settings → Privacy & Security → Screen & System Audio Recording"),
                      QStringLiteral("cannot tell when you withdraw the permission"),
                      QStringLiteral("an output called DeskSkim, which is normal"), QStringLiteral("an output device of their own choice")},
                     QStringLiteral("help-sound-en.png")));
    // The names of the buttons, as the app and the phone's page show them.
    QVERIFY(explains(QStringLiteral("和手机互传文件"),
                     {QStringLiteral("「显示二维码」"), QStringLiteral("「选择照片或文件」"),
                      QStringLiteral("默认保存到电脑的「下载 / DeskSkim」，可以在「设置 → 权限」里更改"), QStringLiteral("「选择文件」"),
                      QStringLiteral("「断开」"), QStringLiteral("「手机不在网页上」"), QStringLiteral("默认不加密")},
                     QStringLiteral("help-phone.png")));
    QVERIFY(explains(QStringLiteral("Exchange files with a phone"),
                     {QStringLiteral("“Show QR code”"), QStringLiteral("“Choose photos or files”"),
                      QStringLiteral("by default. You can change the folder under Settings → Permissions"), QStringLiteral("“Choose files”"),
                      QStringLiteral("“Disconnect”"), QStringLiteral("“The phone left the page”"),
                      QStringLiteral("not encrypted by default")},
                     QStringLiteral("help-phone-en.png")));
    browser->setSource(QUrl(QStringLiteral("Security.md")));
    QVERIFY(explains(QStringLiteral("自动找到主控"),
                     {QStringLiteral("不加密"), QStringLiteral("一定要核对配对码"), QStringLiteral("只有证书和配对时一样才会使用"),
                      QStringLiteral("This is not encrypted"), QStringLiteral("always compare the pairing code"),
                      QStringLiteral("only if the certificate there is the one it was paired with")},
                     QStringLiteral("help-security-finding.png")));
    QVERIFY(explains(QStringLiteral("和手机互传文件"),
                     {QStringLiteral("默认不加密"), QStringLiteral("「加密手机传输」"), QStringLiteral("加密防不了有人主动冒充这台电脑"),
                      QStringLiteral("not encrypted by default"), QStringLiteral("“Encrypt phone transfers”"),
                      QStringLiteral("does not stop someone who actively pretends to be this computer")},
                     QStringLiteral("help-security.png")));
  }

  void aPhoneThatLeftThePageIsNotShownAsConnected()
  {
    PhoneService service;
    FilesPage page;
    const auto away = QStringLiteral("手机不在网页上"), renew = QStringLiteral("重新显示二维码");
    const auto comeBack = QStringLiteral("在手机上切回网页就能接着传。网页已经关掉的话，重新显示二维码再扫一次。");
    const auto presence = [&](bool present) { service.send({{"op", "presence"}, {"present", present}}); };
    auto *card = button(*page.panel, QStringLiteral("显示二维码"))->parentWidget();
    const auto *light = card->findChild<QLabel *>(QStringLiteral("dot"));
    page.panel->showPhoneCode();
    QTRY_COMPARE(service.starts, 1);
    service.code();
    service.phone();
    QTRY_VERIFY(page.session->linked());
    auto *dialog = page.dialog();
    QVERIFY(!page.session->away() && !button(*dialog, renew));
    QCoreApplication::processEvents();
    const auto place = card->geometry();
    QCOMPARE(light->property("tone").toString(), QStringLiteral("live"));

    presence(false);
    QTRY_VERIFY(shows(dialog, away));
    QVERIFY(shows(dialog, comeBack) && !shows(dialog, QStringLiteral("iPhone 已连接")));
    QVERIFY(shows(page.panel, away) && !shows(page.panel, QStringLiteral("已连接")));
    QCOMPARE(light->property("tone").toString(), QString());
    QVERIFY(button(*dialog, renew) && button(*dialog, QStringLiteral("断开")));
    // The card keeps its buttons, so the cards stay where they are.
    QVERIFY(button(*card, QStringLiteral("选择文件")) && button(*card, QStringLiteral("断开")) && !button(*card, QStringLiteral("显示二维码")));
    QCoreApplication::processEvents();
    QCOMPARE(card->geometry(), place);
    QVERIFY(button(*dialog, renew)->objectName().isEmpty());
    // Files can still be added. They wait for the phone to come back.
    const auto file = page.file(QStringLiteral("later.pdf"));
    QVERIFY(page.session->add({file}));
    QTRY_COMPARE(service.last("add")["paths"].toArray(), QJsonArray{file});
    service.added(QStringLiteral("1"), file, 7);
    QTRY_VERIFY(fileRow(dialog, QStringLiteral("later.pdf")));

    presence(true);
    QTRY_VERIFY(shows(dialog, QStringLiteral("iPhone 已连接")));
    QVERIFY(!shows(dialog, comeBack) && !button(*dialog, renew));
    QVERIFY(shows(page.panel, QStringLiteral("已连接")) && fileRow(dialog, QStringLiteral("later.pdf")));
    QCOMPARE(light->property("tone").toString(), QStringLiteral("live"));

    // A closed page ends the connection while the phone is away.
    presence(false);
    QTRY_VERIFY(shows(dialog, away));
    service.end("phone");
    QTRY_VERIFY(shows(dialog, QStringLiteral("iPhone 已断开")) && shows(page.panel, QStringLiteral("iPhone 已断开")));
    QVERIFY(!shows(dialog, away) && !page.session->away());
    QCOMPARE(button(*dialog, renew)->objectName(), QStringLiteral("primary"));

    // A new code ends the old connection, and its files do not reach the next phone.
    button(*dialog, renew)->click();
    QTRY_COMPARE(service.starts, 2);
    service.code();
    service.phone();
    service.added(QStringLiteral("1"), file, 7);
    presence(false);
    QTRY_VERIFY(page.session->away() && page.session->items().size() == 1);
    const QPointer<QLocalSocket> old = service.client;
    button(*page.dialog(), renew)->click();
    QTRY_COMPARE(service.starts, 3);
    QTRY_VERIFY(!old || old->state() == QLocalSocket::UnconnectedState);
    QVERIFY(!page.session->away() && !shows(page.panel, away) && !shows(page.dialog(), away));
    service.code();
    QTRY_COMPARE(page.session->state(), PhoneSession::State::Waiting);
    QVERIFY(service.last("add").isEmpty() && page.session->items().isEmpty());
  }

  void filesForThePhoneWaitForTheScan()
  {
    PhoneService service;
    FilesPage page;
    const auto first = page.file(QStringLiteral("report.pdf")), second = page.file(QStringLiteral("notes.txt"));
    auto *card = button(*page.panel, QStringLiteral("显示二维码"))->parentWidget();
    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(first)});
    const auto dropOn = [&](QWidget *target) {
      QDragEnterEvent enter(target->rect().center(), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(target, &enter);
      QVERIFY(enter.isAccepted() && target->property("dropReady").toBool());
      QDropEvent drop(target->rect().center(), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(target, &drop);
      QVERIFY(drop.isAccepted() && !target->property("dropReady").toBool());
    };
    if (kFileDrops) {
      dropOn(card);
    } else {
      QVERIFY(!card->acceptDrops());
      button(*page.panel, QStringLiteral("显示二维码"))->click();
      QVERIFY(page.session->add({first}));
    }
    auto *dialog = page.dialog();
    QVERIFY(dialog);
    QTRY_COMPARE(service.last("add")["paths"].toArray(), QJsonArray{first});
    service.code();
    service.added(QStringLiteral("1"), first, 7);
    QTRY_VERIFY(shows(dialog, QStringLiteral("扫码后就能下载 report.pdf")));
    QVERIFY(!shows(page.panel, QStringLiteral("正在传输")));
    QVERIFY(page.session->add({second}));
    service.added(QStringLiteral("2"), second, 7);
    QTRY_VERIFY(shows(dialog, QStringLiteral("扫码后就能下载 2 个文件")));

    // The files are still wanted when the code ran out before anyone scanned it.
    service.end("idle");
    QTRY_VERIFY(shows(dialog, QStringLiteral("10 分钟没有手机连接，二维码已失效")));
    button(*dialog, QStringLiteral("重新显示二维码"))->click();
    QTRY_COMPARE(service.last("add")["paths"].toArray(), (QJsonArray{first, second}));
    QCOMPARE(service.starts, 2);
    service.code();
    service.added(QStringLiteral("1"), first, 7);
    service.added(QStringLiteral("2"), second, 7);
    service.phone(QStringLiteral("Android"));
    QTRY_VERIFY(fileRow(dialog, QStringLiteral("notes.txt")));
    QVERIFY(shows(dialog, QStringLiteral("发到 Android，7 B，等手机下载")));
    QVERIFY(fileRow(page.panel, QStringLiteral("report.pdf")));

    // Dropping on the window of a connected phone adds more, and a folder goes as one .zip.
    if (kFileDrops) {
      QVERIFY(QDir(page.profile.path()).mkpath(QStringLiteral("Photos")));
      page.file(QStringLiteral("Photos/a.jpg"));
      data.setUrls({QUrl::fromLocalFile(page.profile.filePath(QStringLiteral("Photos")))});
      service.commands.clear();
      dropOn(dialog->findChild<QFrame *>(QStringLiteral("phoneDrop")));
      QTRY_VERIFY_WITH_TIMEOUT(!service.last("add").isEmpty(), 15000);
      QVERIFY(service.last("add")["paths"].toArray().first().toString().endsWith(QStringLiteral("/Photos.zip")));
    }

    // A phone that left takes its list along.
    service.end("phone");
    QTRY_VERIFY(shows(dialog, QStringLiteral("Android 已断开")));
    button(*dialog, QStringLiteral("重新显示二维码"))->click();
    QTRY_COMPARE(service.starts, 3);
    service.code();
    QTRY_COMPARE(page.session->state(), PhoneSession::State::Waiting);
    QVERIFY(service.last("add").isEmpty());

    // The same goes for a folder that is still being packed.
    if (kFileDrops) {
      const auto packages = [] {
        return QDir(deskskim::product::peerDataDirectory() + "/outgoing").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size();
      };
      const auto before = packages();
      service.phone();
      QTRY_VERIFY(page.session->linked());
      dropOn(card);
      page.session->disconnectPhone();
      button(*page.panel, QStringLiteral("显示二维码"))->click();
      QTRY_VERIFY_WITH_TIMEOUT(shows(page.panel, QStringLiteral("连接已经结束，文件没有发送。")), 15000);
      QTRY_COMPARE(service.starts, 4);
      service.code();
      service.phone(QStringLiteral("Android"));
      QTRY_VERIFY(page.session->linked());
      QVERIFY(service.last("add").isEmpty());
      QCOMPARE(packages(), before);

      // A new code for the same wait still gets it.
      page.session->disconnectPhone();
      button(*page.panel, QStringLiteral("显示二维码"))->click();
      QTRY_COMPARE(service.starts, 5);
      dropOn(card);
      page.session->begin();
      QTRY_COMPARE(service.starts, 6);
      QTRY_VERIFY_WITH_TIMEOUT(!service.last("add").isEmpty(), 15000);
    }
  }

  void whatWasPickedForOnePhoneStaysFromTheNext()
  {
    PhoneService service;
    FilesPage page;
    const auto file = page.file(QStringLiteral("report.pdf"));
    QVERIFY(QDir(page.profile.path()).mkpath(QStringLiteral("Photos")));
    page.file(QStringLiteral("Photos/a.jpg"));
    const auto folder = page.profile.filePath(QStringLiteral("Photos"));
    const auto ended = QStringLiteral("连接已经结束，文件没有发送。");
    const auto connectPhone = [&](int start) {
      button(*page.panel, QStringLiteral("显示二维码"))->click();
      QTRY_COMPARE(service.starts, start);
      service.code();
      service.phone();
      QTRY_VERIFY(page.session->linked());
      button(*page.dialog(), QStringLiteral("关闭"))->click();
    };
    int start = 0;
    for (const auto &picked : {file, folder}) {
      connectPhone(++start);
      page.panel->pickFor(PeerPanel::phoneTarget, [&] { return QStringList{picked}; });
      QTRY_VERIFY_WITH_TIMEOUT(!service.last("add").isEmpty(), 15000);

      // The phone leaves while the picker is open. No new code shows up for the files.
      service.commands.clear();
      page.panel->pickFor(PeerPanel::phoneTarget, [&] {
        service.end("phone");
        [&] { QTRY_VERIFY(!page.session->active()); }();
        return QStringList{picked};
      });
      QVERIFY(shows(page.panel, ended));
      QVERIFY(!page.dialog() && !page.session->active());

      // Another phone has taken its place by the time the user confirms.
      connectPhone(++start);
      page.panel->pickFor(PeerPanel::phoneTarget, [&] {
        page.session->disconnectPhone();
        connectPhone(++start);
        return QStringList{picked};
      });
      QVERIFY(page.session->linked() && shows(page.panel, ended));
      QTest::qWait(300);
      QVERIFY(service.last("add").isEmpty());
      page.session->disconnectPhone();
    }
  }

  void theUserPicksTheNetworkOfThePhone()
  {
    PhoneService service;
    FilesPage page;
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QTRY_COMPARE(service.starts, 1);
    service.networks(2);
    service.code();
    auto *choice = page.dialog()->findChild<QComboBox *>();
    QTRY_VERIFY(choice->isVisible());
    QCOMPARE(choice->count(), 2);
    QCOMPARE(choice->currentText(), QStringLiteral("Wi-Fi，192.168.1.20"));
    choice->setCurrentIndex(1);
    Q_EMIT choice->activated(1);
    QTRY_COMPARE(service.last("network")["id"].toString(), QStringLiteral("en7"));
    service.networks(2, QStringLiteral("en7"));
    service.code(false, QStringLiteral("10.0.0.8"));
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("10.0.0.8:24883/#k7qm2x")));
    QCOMPARE(choice->currentText(), QStringLiteral("以太网，10.0.0.8"));
    // One network needs no question.
    service.networks(1);
    QTRY_VERIFY(!choice->isVisible());
    // The next window starts with the network that was picked.
    button(*page.dialog(), QStringLiteral("关闭"))->click();
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QTRY_COMPARE(service.starts, 2);
    QTRY_COMPARE(service.last("start")["network"].toString(), QStringLiteral("en7"));
  }

  void severalFilesMoveAtOnceAndStopOneByOne()
  {
    PhoneService service;
    FilesPage page;
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QTRY_COMPARE(service.starts, 1);
    service.code();
    service.phone();
    const auto report = page.file(QStringLiteral("report.pdf")), movie = page.file(QStringLiteral("movie.mov"));
    service.added(QStringLiteral("1"), report, 1000);
    service.added(QStringLiteral("2"), movie, 4000);
    service.transfer(QStringLiteral("in-1"), {}, QStringLiteral("IMG_1.jpg"), 250, 1000);
    service.transfer(QStringLiteral("in-2"), {}, QStringLiteral("IMG_2.jpg"), 500, 1000);
    service.transfer(QStringLiteral("out-1"), QStringLiteral("2"), QStringLiteral("movie.mov"), 1000, 4000);
    QTRY_COMPARE(page.session->running(), 3);
    auto *dialog = page.dialog();
    for (QWidget *place : {static_cast<QWidget *>(page.panel), static_cast<QWidget *>(dialog)}) {
      QCOMPARE(fileRow(place, QStringLiteral("IMG_1.jpg"))->progress()->value(), 250);
      QCOMPARE(fileRow(place, QStringLiteral("IMG_2.jpg"))->progress()->value(), 500);
      QCOMPARE(fileRow(place, QStringLiteral("movie.mov"))->progress()->value(), 250);
      QVERIFY(!fileRow(place, QStringLiteral("report.pdf"))->progress()->isVisible());
    }
    QVERIFY(shows(page.panel, QStringLiteral("正在传输")));
    QVERIFY(shows(page.panel, QStringLiteral("已连接，正在传输 3 个文件")));

    // Each file has its own way to stop. Nothing else is told to.
    button(*dialog, QStringLiteral("取消 IMG_1.jpg"), true)->click();
    QTRY_COMPARE(service.last("cancel")["id"].toString(), QStringLiteral("in-1"));
    service.transfer(QStringLiteral("in-1"), {}, QStringLiteral("IMG_1.jpg"), 250, 1000, "cancelled");
    QTRY_VERIFY(!fileRow(dialog, QStringLiteral("IMG_1.jpg")));
    button(*dialog, QStringLiteral("关闭"))->click();
    button(*page.panel, QStringLiteral("取消 movie.mov"), true)->click();
    QTRY_COMPARE(service.last("remove")["id"].toString(), QStringLiteral("2"));
    QCOMPARE(std::ranges::count(service.commands, QJsonValue("cancel"), [](const auto &row) { return row["op"]; }), 1);
    service.transfer(QStringLiteral("out-1"), QStringLiteral("2"), QStringLiteral("movie.mov"), 1000, 4000, "cancelled");
    service.send({{"op", "removed"}, {"id", "2"}});
    QTRY_COMPARE(page.session->running(), 1);
    QVERIFY(!fileRow(page.panel, QStringLiteral("movie.mov")));
    QVERIFY(fileRow(page.panel, QStringLiteral("report.pdf")) && fileRow(page.panel, QStringLiteral("IMG_2.jpg")));

    // The saved file is in the list of recent files, no longer among the moving ones.
    const auto saved = page.file(QStringLiteral("IMG_2 (2).jpg"));
    QVERIFY(deskskim::peer::writeObject(QDir(deskskim::product::peerDataDirectory()).filePath("history/phone.json"),
      {{"name", "IMG_2 (2).jpg"}, {"peer", "iPhone"}, {"direction", "in"}, {"total", 1000}, {"path", saved},
       {"time", QDateTime::currentMSecsSinceEpoch()}, {"status", "已保存"}}));
    service.transfer(QStringLiteral("in-2"), {}, QStringLiteral("IMG_2.jpg"), 1000, 1000, "done", "", saved);
    QTRY_VERIFY(button(*page.panel, QStringLiteral("打开 IMG_2 (2).jpg"), true));
    QVERIFY(!fileRow(page.panel, QStringLiteral("IMG_2.jpg")) && !fileRow(page.panel, QStringLiteral("IMG_2 (2).jpg")));
    QVERIFY(shows(page.panel, QStringLiteral("已连接")));

    // Two downloads of one file are two rows, and stopping one leaves the other and the offer alone.
    const auto rows = [&] {
      QStringList found;
      for (const auto &item : page.session->items())
        if (item.name == "report.pdf")
          found.append(item.transfer);
      return found;
    };
    service.commands.clear();
    service.transfer(QStringLiteral("out-5"), QStringLiteral("1"), QStringLiteral("report.pdf"), 300, 1000);
    service.transfer(QStringLiteral("out-6"), QStringLiteral("1"), QStringLiteral("report.pdf"), 100, 1000);
    QTRY_COMPARE(rows(), (QStringList{"out-5", "out-6"}));
    QTRY_VERIFY(shows(page.panel, QStringLiteral("已连接，正在传输 2 个文件")));
    button(*page.panel, QStringLiteral("取消 report.pdf"), true)->click();
    QTRY_COMPARE(service.last("cancel")["id"].toString(), QStringLiteral("out-5"));
    QVERIFY(service.last("remove").isEmpty());
    service.transfer(QStringLiteral("out-5"), QStringLiteral("1"), QStringLiteral("report.pdf"), 300, 1000, "cancelled");
    QTRY_COMPARE(rows(), QStringList{"out-6"});
    QCOMPARE(fileRow(page.panel, QStringLiteral("report.pdf"))->progress()->value(), 100);
    service.transfer(QStringLiteral("out-6"), QStringLiteral("1"), QStringLiteral("report.pdf"), 1000, 1000, "done");
    QTRY_COMPARE(page.session->running(), 0);

    // A download that broke off can start again. The file waits once both have ended.
    service.transfer(QStringLiteral("out-2"), QStringLiteral("1"), QStringLiteral("report.pdf"), 500, 1000);
    service.transfer(QStringLiteral("out-3"), QStringLiteral("1"), QStringLiteral("report.pdf"), 100, 1000);
    QTRY_COMPARE(page.session->running(), 2);
    service.transfer(QStringLiteral("out-3"), QStringLiteral("1"), QStringLiteral("report.pdf"), 100, 1000, "cancelled");
    service.transfer(QStringLiteral("out-2"), QStringLiteral("1"), QStringLiteral("report.pdf"), 500, 1000, "failed", "connection");
    QTRY_VERIFY(shows(page.panel, QStringLiteral("发到 iPhone，1000 B，没有传完，等手机重新下载")));

    // Stopping it on the phone is not a broken connection.
    service.transfer(QStringLiteral("out-7"), QStringLiteral("1"), QStringLiteral("report.pdf"), 200, 1000);
    service.transfer(QStringLiteral("out-7"), QStringLiteral("1"), QStringLiteral("report.pdf"), 200, 1000, "cancelled");
    QTRY_VERIFY(shows(page.panel, QStringLiteral("发到 iPhone，1000 B，已取消，手机可以重新下载")));
    QVERIFY(button(*page.panel, QStringLiteral("取消 report.pdf"), true));

    // The offered file is not the one that was added.
    service.transfer(QStringLiteral("out-4"), QStringLiteral("1"), QStringLiteral("report.pdf"), 0, 1000);
    service.transfer(QStringLiteral("out-4"), QStringLiteral("1"), QStringLiteral("report.pdf"), 0, 1000, "failed", "source");
    QTRY_VERIFY(shows(page.panel, QStringLiteral("文件改过了，请重新添加")));
    button(*page.panel, QStringLiteral("重新添加 report.pdf"), true)->click();
    QTRY_COMPARE(service.last("add")["paths"].toArray(), QJsonArray{report});
    QCOMPARE(service.last("remove")["id"].toString(), QStringLiteral("1"));
    service.send({{"op", "removed"}, {"id", "1"}});
    service.added(QStringLiteral("3"), report, 1200);
    QTRY_COMPARE(page.session->items().size(), 2);
    QTRY_VERIFY(!shows(page.panel, QStringLiteral("文件改过了，请重新添加")));
    service.transfer(QStringLiteral("in-3"), {}, QStringLiteral("IMG_3.jpg"), 10, 1000);
    service.transfer(QStringLiteral("in-3"), {}, QStringLiteral("IMG_3.jpg"), 10, 1000, "failed", "disk");
    QTRY_VERIFY(shows(page.panel, QStringLiteral("「IMG_3.jpg」没有保存，请检查接收文件夹和磁盘空间。")));
  }

  void computersAndThePhoneShareTheTransferList()
  {
    PhoneService service;
    const QByteArray envName = "DESKSKIM_PEER_SOCKET";
    const auto original = qgetenv(envName);
    const auto restore = qScopeGuard([&] { original.isNull() ? qunsetenv(envName) : qputenv(envName, original); });
    const auto socket = QStringLiteral("ds-ut-") + deskskim::peer::uuid().first(12);
    qputenv(envName, socket.toUtf8());
    QLocalServer server;
    QVERIFY(server.listen(socket));
    QStringList requests;
    connect(&server, &QLocalServer::newConnection, &server, [&] {
      auto *client = server.nextPendingConnection();
      connect(client, &QLocalSocket::readyRead, client, [&, client] {
        if (!client->canReadLine())
          return;
        requests.append(QJsonDocument::fromJson(client->readLine()).object()["op"].toString());
        client->write(deskskim::peer::line(
          {{"self", "host"}, {"devices", QJsonObject{{"mac", QJsonObject{{"name", "MacBook"}, {"caps", int(deskskim::peer::sendFiles)}}}}},
           {"transfer", QJsonObject{{"name", "movie.mov"}, {"peer", "MacBook"}, {"direction", "out"}, {"stage", "sending"},
                                    {"bytes", 1}, {"total", 2}}}}));
        client->disconnectFromServer();
      });
    });
    FilesPage page;
    QTRY_VERIFY(fileRow(page.panel, QStringLiteral("movie.mov")));
    page.panel->showPhoneCode();
    QTRY_COMPARE(service.starts, 1);
    service.phone();
    service.transfer(QStringLiteral("in-1"), {}, QStringLiteral("IMG_1.jpg"), 250, 1000);
    QTRY_VERIFY(fileRow(page.panel, QStringLiteral("IMG_1.jpg")));
    const auto top = [&](const QString &name) { return fileRow(page.panel, name)->mapTo(page.panel, QPoint()).y(); };
    QTRY_VERIFY(top(QStringLiteral("movie.mov")) < top(QStringLiteral("IMG_1.jpg")));
    button(*page.panel, QStringLiteral("取消传输"), true)->click();
    QTRY_VERIFY(requests.contains(QStringLiteral("cancel")));
    QVERIFY(service.last("cancel").isEmpty());
    button(*page.panel, QStringLiteral("取消 IMG_1.jpg"), true)->click();
    QTRY_VERIFY(!service.last("cancel").isEmpty());
    QCOMPARE(requests.count(QStringLiteral("cancel")), 1);
  }

  void encryptionForThePhoneIsAChoice()
  {
    PhoneService service;
    QTemporaryDir profile;
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    MainWindow window;
    window.show();
    settingsSection(window, QStringLiteral("权限"))->click();
    const auto name = QStringLiteral("加密手机传输");
    auto *encrypt = toggle(window, name);
    // The phone does not depend on the connection between computers.
    QVERIFY(encrypt && encrypt->isEnabled() && !encrypt->isChecked());
    QVERIFY(shows(&window, QStringLiteral("手机连接时会先提示不安全，需要手动继续。")));
    encrypt->click();
    QVERIFY(QSettings(Settings::settingsFile(), QSettings::IniFormat).value(deskskim::product::kEncryptPhone).toBool());

    auto *panel = window.m_product->m_files;
    panel->showPhoneCode();
    QTRY_VERIFY(service.last("start")["encrypted"].toBool());
    service.code(true);
    auto *dialog = qobject_cast<PhoneDialog *>(QApplication::activeModalWidget());
    QVERIFY(dialog);
    QTRY_VERIFY(shows(dialog, QStringLiteral("手机会先提示连接不安全，照下面的步骤继续。")));
    QVERIFY(shows(dialog, QStringLiteral("https://192.168.1.20:24883/#k7qm2x")));
    QVERIFY(shows(dialog, QStringLiteral("iPhone：点「显示详细信息」，再点「访问此网站」。")));
    QVERIFY(shows(dialog, QStringLiteral("安卓：点「高级」，再点「继续前往」。")));
    QVERIFY(shows(dialog, QStringLiteral("传输已加密。")));
    dialog->reject();
    // Turning it off counts from the next code.
    toggle(window, name)->click();
    panel->showPhoneCode();
    QTRY_COMPARE(service.starts, 2);
    QTRY_VERIFY(!service.last("start").isEmpty());
    QVERIFY(!service.last("start")["encrypted"].toBool(true));
  }

  void everyEndOfThePhoneSaysWhatToDo_data()
  {
    QTest::addColumn<QString>("reason");
    QTest::addColumn<bool>("linked");
    QTest::addColumn<QString>("title"); // empty when the user asked for it
    const auto row = [](const char *reason, bool linked, const QString &title) {
      QTest::addRow("%s%s", reason, linked ? ", with a phone" : "") << QString::fromLatin1(reason) << linked << title;
    };
    row("closed", false, {});
    row("disconnected", true, {});
    row("phone", true, QStringLiteral("iPhone 已断开"));
    row("idle", true, QStringLiteral("10 分钟没有传输，已自动断开"));
    row("idle", false, QStringLiteral("10 分钟没有手机连接，二维码已失效"));
    row("locked", true, QStringLiteral("电脑锁屏了，手机已自动断开"));
    row("locked", false, QStringLiteral("电脑锁屏了，二维码已失效"));
    row("sleep", true, QStringLiteral("电脑睡眠了，手机已自动断开"));
    row("sleep", false, QStringLiteral("电脑睡眠了，二维码已失效"));
    row("network", true, QStringLiteral("电脑的网络断了，手机已断开"));
    row("noNetwork", false, QStringLiteral("电脑没有连上局域网"));
    row("port", false, QStringLiteral("没能显示二维码，端口被占用"));
    row("encryption", false, QStringLiteral("没能打开加密，二维码没有显示"));
    row("crash", true, QStringLiteral("手机传输意外停止了"));
    row("crash", false, QStringLiteral("手机传输意外停止了"));
    row("failedToStart", false, QStringLiteral("没能启动手机传输"));
  }

  void everyEndOfThePhoneSaysWhatToDo()
  {
    QFETCH(QString, reason);
    QFETCH(bool, linked);
    QFETCH(QString, title);
    PhoneService service;
    FilesPage page;
    const auto *card = button(*page.panel, QStringLiteral("显示二维码"))->parentWidget();
    QCoreApplication::processEvents();
    const int width = card->width();
    const auto program = PhoneSession::program;
    if (reason == "failedToStart")
      PhoneSession::program = page.profile.filePath(QStringLiteral("missing"));
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QPointer<PhoneDialog> dialog = page.dialog();
    QVERIFY(dialog);
    if (reason != "failedToStart") {
      QTRY_COMPARE(service.starts, 1);
      if (linked) {
        service.phone();
        service.transfer(QStringLiteral("in-1"), {}, QStringLiteral("IMG_1.jpg"), 250, 1000);
        QTRY_COMPARE(page.session->running(), 1);
      }
      if (reason == "crash")
        service.crash();
      else
        service.end(reason.toLatin1().constData());
    }
    if (title.isEmpty()) {
      QTRY_COMPARE(page.session->state(), PhoneSession::State::Idle);
      QTRY_VERIFY(!dialog);
      QVERIFY(shows(page.panel, QStringLiteral("未连接，扫码就能互传文件")));
      return;
    }
    QTRY_COMPARE(page.session->state(), PhoneSession::State::Ended);
    QVERIFY(shows(dialog, title) && shows(dialog, page.session->ending().advice));
    QVERIFY(!page.session->ending().advice.isEmpty());
    QVERIFY(shows(page.panel, title));
    QCOMPARE(card->width(), width);
    QVERIFY(!fileRow(page.panel, QStringLiteral("IMG_1.jpg")) && !shows(page.panel, QStringLiteral("正在传输")));
    QVERIFY(!dialog->findChild<QComboBox *>()->isVisible() && !button(*dialog, QStringLiteral("断开")));
    // One click shows a new code.
    PhoneSession::program = program;
    const int starts = service.starts;
    button(*dialog, QStringLiteral("重新显示二维码"))->click();
    QTRY_COMPARE(service.starts, starts + 1);
    service.code();
    QTRY_VERIFY(shows(dialog, QStringLiteral("正在等手机扫码")));
    service.end("noNetwork");
    QTRY_VERIFY(shows(dialog, QStringLiteral("电脑没有连上局域网")));
    // Closing the window means the message was read.
    button(*dialog, QStringLiteral("关闭"))->click();
    QVERIFY(shows(page.panel, QStringLiteral("未连接，扫码就能互传文件")));
  }

  void filesThePhoneCannotHaveSayWhy()
  {
    PhoneService service;
    FilesPage page;
    page.panel->showPhoneCode();
    QTRY_COMPARE(service.starts, 1);
    service.phone();
    const auto path = page.file(QStringLiteral("big.iso"));
    for (const auto &[reason, message] : {
           std::pair{"missing", QStringLiteral("找不到「big.iso」，或者没有权限读取。")},
           {"notFile", QStringLiteral("「big.iso」不是普通文件，不能发送。")},
           {"tooLarge", QStringLiteral("「big.iso」有 7 B，超过单个文件 1 GB 的上限。")},
           {"tooMany", QStringLiteral("一次最多给手机 100 个文件，「big.iso」没有加进去。")}}) {
      QVERIFY(page.session->add({path}));
      service.send({{"op", "rejected"}, {"path", path}, {"reason", reason}});
      QTRY_VERIFY2(shows(page.dialog(), message) && shows(page.panel, message), reason);
    }
    // One message speaks for many files, after the last answer.
    QVERIFY(page.session->add({path, path + u'2', path + u'3'}));
    service.send({{"op", "rejected"}, {"path", path}, {"reason", "missing"}});
    service.added(QStringLiteral("1"), path + u'2', 7);
    service.send({{"op", "rejected"}, {"path", path + u'3'}, {"reason", "missing"}});
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("找不到「big.iso」，或者没有权限读取。另外还有 1 个文件没有加进去。")));
    // A long list is split so that a command stays within the limit of the service.
    QStringList many;
    for (int index = 0; index < 400; ++index)
      many.append(QStringLiteral("/%1/%2.txt").arg(QString(200, u'x')).arg(index));
    service.commands.clear();
    QVERIFY(page.session->add(many));
    const auto offered = [&] {
      QStringList paths;
      for (const auto &command : service.commands)
        if (command["op"] == "add")
          for (const auto &value : command["paths"].toArray())
            paths.append(value.toString());
      return paths;
    };
    QTRY_COMPARE(offered(), many);
    for (const auto &command : service.commands)
      QVERIFY(QJsonDocument(command).toJson(QJsonDocument::Compact).size() < deskskim::phone::maxLine);
  }

  void firewallHelpHasTheRealPort()
  {
    PhoneService service;
    FilesPage page;
    const auto original = std::exchange(PhoneSession::firewallSettings, page.file(QStringLiteral("ufw.conf"), "# ufw\nENABLED=yes\n"));
    const auto restore = qScopeGuard([&] { PhoneSession::firewallSettings = original; });
    page.panel->showPhoneCode();
    QTRY_COMPARE(service.starts, 1);
    service.code();
    auto *dialog = page.dialog();
    button(*dialog, QStringLiteral("手机打不开？"))->click();
    const auto command = QStringLiteral("sudo ufw allow 24883/tcp");
    QTRY_VERIFY(shows(dialog, command));
    button(*dialog, QStringLiteral("复制命令"), true)->click();
    QCOMPARE(QApplication::clipboard()->text(), command);
    page.file(QStringLiteral("ufw.conf"), "ENABLED=no\n");
    service.code();
    QTRY_VERIFY(!shows(dialog, command));
  }

  void thePhoneOutlivesThePagesButNotTheWindow()
  {
    PhoneService service;
    QTemporaryDir profile;
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    Settings::setValue(Settings::Security::TlsEnabled, false);
    auto window = std::make_unique<MainWindow>();
    window->show();
    QPointer<PeerPanel> before = window->m_product->m_files;
    before->showPhoneCode();
    QTRY_COMPARE(service.starts, 1);
    service.phone();
    auto *session = PhoneSession::of(window.get());
    QTRY_VERIFY(session->linked());
    qobject_cast<QDialog *>(QApplication::activeModalWidget())->reject();
    // Another language builds the pages again.
    Q_EMIT I18N::instance()->languageChanged({});
    QTRY_VERIFY(!before);
    QCOMPARE(PhoneSession::of(window.get()), session);
    window->m_product->selectPage(ProductView::Files);
    QTRY_VERIFY(shows(window->m_product->m_files, QStringLiteral("已连接")));
    QCOMPARE(service.starts, 1);
    QPointer<QLocalSocket> process = service.client;
    QCOMPARE(process->state(), QLocalSocket::ConnectedState);
    window.reset();
    QTRY_VERIFY(!process || process->state() == QLocalSocket::UnconnectedState);
  }

  // The real service with a browser on this computer.
  void aPhoneExchangesFilesWithThePage()
  {
    FilesPage page;
#ifdef Q_OS_MACOS
    // The program finds Qt here until it is packaged.
    qputenv("DYLD_FRAMEWORK_PATH", QLibraryInfo::path(QLibraryInfo::LibrariesPath).toUtf8());
#endif
    PhoneSession::program = QStringLiteral(DESKSKIM_PHONE_PROGRAM);
    PhoneSession::arguments = {QStringLiteral("--loopback")};
    const auto restore = qScopeGuard([] {
      PhoneSession::program.clear();
      PhoneSession::arguments.clear();
    });
    const auto inbox = page.profile.filePath(QStringLiteral("inbox"));
    QVERIFY(deskskim::peer::writeObject(deskskim::peer::policyPath(deskskim::product::peerDataDirectory()),
                                       {{"directory", inbox}}));
    const auto offered = page.file(QStringLiteral("报价单.pdf"), QByteArray(300000, 'p'));
    button(*page.panel, QStringLiteral("显示二维码"))->click();
    QVERIFY(page.session->add({offered}));
    QTRY_VERIFY_WITH_TIMEOUT(page.session->state() != PhoneSession::State::Starting, 10000);
    if (page.session->ending().title == QStringLiteral("电脑锁屏了，二维码已失效"))
      QSKIP("This desktop is locked");
    QCOMPARE(page.session->state(), PhoneSession::State::Waiting);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("扫码后就能下载 报价单.pdf")));

    const auto address = page.session->code().address;
    const auto origin = QStringLiteral("http://") + address.section(u'/', 0, 0);
    QNetworkAccessManager phone;
    phone.setProxy(QNetworkProxy::NoProxy);
    const auto ask = [&](const QByteArray &method, const QString &path, const QByteArray &body = {}) {
      QNetworkRequest request(QUrl(origin + path));
      request.setRawHeader("Origin", origin.toLatin1());
      request.setRawHeader("Content-Type", "application/json");
      request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0 (iPhone; CPU iPhone OS 26_1 like Mac OS X)"));
      auto *reply = phone.sendCustomRequest(request, method, body);
      [&] { QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 10000); }();
      reply->deleteLater();
      return std::pair{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll()};
    };
    QCOMPARE(ask("POST", QStringLiteral("/api/claim?page=p&turn=1"),
                 QJsonDocument(QJsonObject{{"code", address.section(u'#', 1)}, {"touch", true}}).toJson()).first, 204);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("iPhone 已连接")));
    QVERIFY(shows(page.dialog(), QStringLiteral("发到 iPhone，%1，等手机下载").arg(deskskim::peer::fileSizeLabel(300000))));

    // The page went to the background and came back.
    QCOMPARE(ask("POST", QStringLiteral("/api/presence?page=p&turn=2&state=hidden"), "{}").first, 204);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("手机不在网页上")) && shows(page.panel, QStringLiteral("手机不在网页上")));
    QCOMPARE(ask("GET", QStringLiteral("/api/state?page=p&turn=3")).first, 200);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("iPhone 已连接")) && shows(page.panel, QStringLiteral("已连接")));

    const QByteArray photo(200000, 'i');
    ask("POST", QStringLiteral("/api/upload?key=k1&name=IMG_4021.jpg"), photo);
    QTRY_VERIFY(button(*page.panel, QStringLiteral("打开 IMG_4021.jpg"), true));
    QFile saved(inbox + QStringLiteral("/IMG_4021.jpg"));
    QVERIFY(saved.open(QIODevice::ReadOnly) && saved.readAll() == photo);

    const auto download = QStringLiteral("/api/files/") + page.session->items().first().file;
    const auto [status, content] = ask("GET", download);
    QCOMPARE(status, 200);
    QCOMPARE(content.size(), 300000);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("发到 iPhone，%1，已送达").arg(deskskim::peer::fileSizeLabel(300000))));

    // The file on the computer changed, so the phone does not get it until it is added again.
    page.file(QStringLiteral("报价单.pdf"), QByteArray(310000, 'q'));
    ask("GET", download);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("文件改过了，请重新添加")));
    button(*page.dialog(), QStringLiteral("重新添加 报价单.pdf"), true)->click();
    const auto size = deskskim::peer::fileSizeLabel(310000);
    QTRY_VERIFY(shows(page.dialog(), QStringLiteral("发到 iPhone，%1，等手机下载").arg(size)));

    button(*page.dialog(), QStringLiteral("断开"))->click();
    QTRY_VERIFY(!page.dialog());
    QTRY_VERIFY(page.session->findChildren<QProcess *>().isEmpty());
    QTcpSocket probe;
    probe.connectToHost(QHostAddress::LocalHost, quint16(QUrl(origin).port()));
    QTRY_VERIFY_WITH_TIMEOUT(probe.state() == QAbstractSocket::UnconnectedState, 10000);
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
    const auto updateState = [&state](bool receiving, const QString &mode, bool shares = false, bool playing = false) {
      return state.update({{"version", 1}, {"focus", "Desk"}, {"microphoneMode", mode},
                           {"devices", QJsonArray{
                             QJsonObject{{"name", "Primary"}, {"primary", true}, {"input", true}},
                             QJsonObject{{"name", "Desk"}, {"input", true}, {"receivingAudio", receiving},
                                         {"sharesSound", shares}, {"playingSound", playing}, {"address", "192.0.2.11"}},
                             QJsonObject{{"name", "Laptop"}, {"input", false}, {"sharesSound", shares}, {"playingSound", playing}}}}});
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

    // A speaker for the sound of the device itself, gray until it is heard here. It moves over for the microphone.
    const QRect besideMicrophone(110, 34, 18, 18);
    const auto soft = prefs::themeColor(u"soft");
    QCOMPARE(count(paint(1), microphone, soft), 0);
    QVERIFY(updateState(false, QStringLiteral("follow"), true));
    QVERIFY(count(paint(1), microphone, soft) > 0);
    QCOMPARE(count(paint(1), microphone, live), 0);
    QVERIFY(updateState(false, QStringLiteral("follow"), true, true));
    QVERIFY(count(paint(1), microphone, live) > 0);
    QCOMPARE(count(paint(1), microphone, soft), 0);
    QCOMPARE(count(paint(2), microphone, live), 0); // not connected
    QVERIFY(updateState(true, QStringLiteral("follow"), true));
    QVERIFY(count(paint(1), microphone, live) > 0);
    QVERIFY(count(paint(1), besideMicrophone, soft) > 0);
    QVERIFY(updateState(true, QStringLiteral("follow"), true, true));
    QVERIFY(count(paint(1), besideMicrophone, live) > 0);
    QVERIFY(updateState(false, QStringLiteral("follow")));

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
      QCOMPARE(QToolTip::text().contains(QStringLiteral("声音 · 未开启")), item.first == 1);
    }
    for (const bool playing : {false, true}) {
      QVERIFY(updateState(false, QStringLiteral("follow"), true, playing));
      const auto index = model.index(0, 1);
      QStyleOptionViewItem option;
      option.rect = grid.visualRect(index);
      QHelpEvent help(QEvent::ToolTip, option.rect.center(), grid.viewport()->mapToGlobal(option.rect.center()));
      QVERIFY(grid.itemDelegate()->helpEvent(&help, &grid, option, index));
      QVERIFY(QToolTip::text().contains(playing ? QStringLiteral("声音 · 正在主控播放") : QStringLiteral("声音 · 已开启，鼠标移过去时播放")));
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

    const auto share = [&](const QString &focus, bool omarchy, const QString &output = QStringLiteral("idle")) {
      window.m_workbenchSnapshot = QJsonObject{{"version", 1}, {"focus", focus}, {"microphoneMode", "follow"}, {"returnOutput", output},
        {"devices", QJsonArray{
          QJsonObject{{"name", "Studio-PC"}, {"primary", true}, {"input", true}},
          QJsonObject{{"name", "MacBook"}, {"input", true}, {"clipboard", true}, {"capture", true}, {"microphone", true},
                      {"receivingAudio", focus == "MacBook"}, {"sharesSound", true},
                      {"playingSound", focus == "MacBook" && output == "playing"}, {"lock", true}, {"address", "192.0.2.11"}},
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
      if (screenshots.isEmpty())
        return;
      QTest::qWait(100); // the page is still being laid out
      QVERIFY(window.grab().save(QDir(screenshots).filePath(file)));
    };
    const auto detail = [&](ProductView::CapabilityId id) { return view->m_capabilities[id].detail->text(); };

    core.setProcessState(deskflow::core::ProcessState::Started);
    share(QStringLiteral("MacBook"), true, QStringLiteral("playing"));
    select(QStringLiteral("MacBook"));
    QCOMPARE(view->m_focusName->text(), QStringLiteral("MacBook"));
    QVERIFY(view->m_returnHome->isVisible());
    QCOMPARE(view->m_service->text(), QStringLiteral("共享中，2 台已连接"));
    QCOMPARE(view->m_microphoneState->text(), QStringLiteral("麦克风发送到 MacBook"));
    QCOMPARE(detail(ProductView::Pointer), QStringLiteral("已连接"));
    QCOMPARE(detail(ProductView::Microphone), QStringLiteral("可以接收"));
    QVERIFY(!view->m_offlineNotice->isVisible());
    QCOMPARE(detail(ProductView::Sound), QStringLiteral("正在这里播放"));
    capture(QStringLiteral("devices-light.png"));
    share(QStringLiteral("MacBook"), true, QStringLiteral("no-device"));
    QCOMPARE(detail(ProductView::Sound), QStringLiteral("没有可用的输出设备。接上扬声器或耳机后会自动播放。"));
    share(QStringLiteral("Studio-PC"), true);
    QCOMPARE(detail(ProductView::Sound), QStringLiteral("已开启，鼠标移过去时在这里播放"));
    capture(QStringLiteral("devices-sound-ready.png"));

    // A missing permission names the computer and the page where it is granted.
    select(QStringLiteral("omarchy"));
    QCOMPARE(detail(ProductView::Lock), QStringLiteral("未允许。在 omarchy 的「设置 → 权限」中开启。"));
    QCOMPARE(detail(ProductView::Sound), QStringLiteral("未开启。在 omarchy 的「设置 → 声音」中开启或查看原因。"));
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    view->refresh();
    QCOMPARE(detail(ProductView::Lock), QStringLiteral("本机未允许。在「设置 → 权限」中开启。"));
    QCOMPARE(detail(ProductView::Sound), QStringLiteral("本机未允许播放。在「设置 → 声音」中允许。"));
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

  void rendersThePhoneInTheDesign()
  {
    if (qEnvironmentVariableIsEmpty("DESKSKIM_DESIGN_SCREENSHOTS"))
      QSKIP("Set DESKSKIM_DESIGN_SCREENSHOTS to a folder");
    const QDir output(qEnvironmentVariable("DESKSKIM_DESIGN_SCREENSHOTS"));
    namespace prefs = deskskim::product;
    PhoneService service;
    QTemporaryDir profile;
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Studio-PC"));
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    if (qEnvironmentVariable("DESKSKIM_DESIGN_LANGUAGE") == "en")
      I18N::setLanguage("en");
    QApplication::clipboard()->setText(QStringLiteral("https://example.com/"));
    const QDir history(prefs::peerDataDirectory());
    QVERIFY(deskskim::peer::writeObject(deskskim::peer::policyPath(history.path()),
      {{"directory", QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath("DeskSkim")}}));
    const auto received = profile.filePath(QStringLiteral("saved"));
    QVERIFY(QFile(received).open(QIODevice::WriteOnly));
    int index = 0;
    const auto record = [&](const QString &file, const QString &peer, bool in, qint64 size, int age) {
      QVERIFY(deskskim::peer::writeObject(history.filePath(QStringLiteral("history/%1.json").arg(index++)),
        {{"name", file}, {"peer", peer}, {"direction", in ? "in" : "out"}, {"total", size}, {"status", in ? "已保存" : "已送达"},
         {"time", QDateTime::currentDateTime().addSecs(-age).toMSecsSinceEpoch()}, {"path", in ? received : QString{}}}));
    };
    record(QStringLiteral("会议录音.m4a"), QStringLiteral("MacBook"), true, 39845888, 600);
    record(QStringLiteral("报价单-12月.pdf"), QStringLiteral("omarchy"), false, 1887437, 1800);
    record(QStringLiteral("IMG_3987.jpg"), QStringLiteral("iPhone"), true, 3250586, 90000);
    QLocalServer server;
    QVERIFY(server.listen(prefs::peerSocketName()));
    const auto row = [](const char *name, const char *os, const char *mode) {
      return QJsonObject{{"name", name}, {"os", os}, {"caps", int(deskskim::peer::sendFiles | deskskim::peer::receiveFiles)}, {"fileMode", mode}, {"links", true}};
    };
    const QJsonObject computers{{"self", "pc"}, {"host", "pc"}, {"devices", QJsonObject{
      {"a", row("MacBook", "macOS", "direct")}, {"b", row("Mac mini", "macOS", "confirm")},
      {"c", row("omarchy", "Omarchy", "autoOpen")}}}};
    connect(&server, &QLocalServer::newConnection, &server, [&] {
      auto *client = server.nextPendingConnection();
      connect(client, &QLocalSocket::readyRead, client, [&, client] {
        client->write(deskskim::peer::line(computers));
        client->disconnectFromServer();
      });
    });

    MainWindow window;
    window.resize(1080, 740);
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Files);
    auto *panel = view->m_files;
    auto *session = PhoneSession::of(&window);
    QTRY_COMPARE(panel->findChildren<QFrame *>(QStringLiteral("fileDeviceCard")).size(), 4);
    const auto shoot = [&](const QString &name) {
      QTest::qWait(250);
#ifdef Q_OS_MACOS
      view->m_accessibilityNotice->hide();
#endif
      QTest::qWait(30);
      auto image = window.grab();
      if (auto *dialog = QApplication::activeModalWidget()) {
        QPainter painter(&image);
        painter.fillRect(QRect(QPoint(), window.size()), QColor(15, 25, 35, 90));
        painter.drawPixmap((window.width() - dialog->width()) / 2, (window.height() - dialog->height()) / 2, dialog->grab());
      }
      QVERIFY(image.save(output.filePath(name + ".png")));
    };
    const auto close = [&] {
      session->disconnectPhone();
      QTRY_VERIFY(!QApplication::activeModalWidget());
    };
    const auto open = [&](bool encrypted = false, int networks = 1) {
      const int starts = service.starts;
      panel->showPhoneCode();
      QTRY_COMPARE(service.starts, starts + 1);
      service.networks(networks);
      service.code(encrypted);
      QTRY_COMPARE(session->state(), PhoneSession::State::Waiting);
    };
    const auto fold = [] {
      for (auto *part : QApplication::activeModalWidget()->findChildren<QPushButton *>())
        if (part->isCheckable())
          part->click();
    };
    const auto report = QStringLiteral("/files/报价单-12月.pdf"), sound = QStringLiteral("/files/会议录音.m4a");

    shoot(QStringLiteral("desktop-files"));
    open();
    shoot(QStringLiteral("desktop-qr"));
    fold();
    shoot(QStringLiteral("desktop-qr--help"));
    const auto original = std::exchange(PhoneSession::firewallSettings, profile.filePath(QStringLiteral("ufw.conf")));
    const auto restore = qScopeGuard([&] { PhoneSession::firewallSettings = original; });
    QFile firewall(PhoneSession::firewallSettings);
    QVERIFY(firewall.open(QIODevice::WriteOnly) && firewall.write("ENABLED=yes\n") > 0);
    firewall.close();
    service.code();
    shoot(QStringLiteral("extra-qr--ufw"));
    close();
    PhoneSession::firewallSettings.clear();
    open(false, 2);
    shoot(QStringLiteral("desktop-qr--nets"));
    close();
    open(true);
    shoot(QStringLiteral("desktop-qr--secure"));
    close();
    open();
    QVERIFY(session->add({report}));
    service.added(QStringLiteral("1"), report, 1887437);
    shoot(QStringLiteral("desktop-qr--drop"));

    service.phone();
    service.send({{"op", "removed"}, {"id", "1"}});
    shoot(QStringLiteral("desktop-qr--linked"));
    service.added(QStringLiteral("1"), report, 1887437);
    service.added(QStringLiteral("2"), sound, 39845888);
    service.transfer(QStringLiteral("o"), QStringLiteral("2"), QStringLiteral("会议录音.m4a"), 12582912, 39845888);
    service.transfer(QStringLiteral("i"), {}, QStringLiteral("VID_0817.mov"), 117440512, 195035136);
    service.send({{"op", "presence"}, {"present", false}});
    shoot(QStringLiteral("extra-qr--away"));
    service.send({{"op", "presence"}, {"present", true}});
    service.transfer(QStringLiteral("d"), {}, QStringLiteral("IMG_4021.jpg"), 3565158, 3565158, "done", "", QStringLiteral("/IMG_4021.jpg"));
    record(QStringLiteral("IMG_4021.jpg"), QStringLiteral("iPhone"), true, 3565158, 10);
    shoot(QStringLiteral("extra-qr--linked-files"));
    service.send({{"op", "rejected"}, {"path", "/files/备份.iso"}, {"reason", "tooMany"}});
    service.transfer(QStringLiteral("x"), QStringLiteral("1"), {}, 0, 1887437);
    service.transfer(QStringLiteral("x"), QStringLiteral("1"), {}, 0, 1887437, "failed", "source");
    shoot(QStringLiteral("extra-qr--changed"));
    session->addAgain(QStringLiteral("file-1"));
    service.added(QStringLiteral("4"), report, 1887437);
    QApplication::activeModalWidget()->close();
    QTest::qWait(8200); // the notice has gone
    shoot(QStringLiteral("desktop-files--transferring"));
    service.transfer(QStringLiteral("o"), QStringLiteral("2"), QStringLiteral("会议录音.m4a"), 0, 39845888, "failed", "connection");
    service.transfer(QStringLiteral("i"), {}, QStringLiteral("VID_0817.mov"), 0, 195035136, "cancelled");
    service.send({{"op", "presence"}, {"present", false}});
    shoot(QStringLiteral("extra-files--away"));
    service.end("network");
    shoot(QStringLiteral("extra-files--ended"));
    session->closeWindow();
    open();
    service.end("encryption");
    shoot(QStringLiteral("extra-qr--ended"));
    QApplication::activeModalWidget()->close();

    Settings::setValue(prefs::kAppearance, QStringLiteral("dark"));
    view->applyTheme();
    open();
    shoot(QStringLiteral("desktop-qr--dark"));
    service.phone(QStringLiteral("Android"));
    service.added(QStringLiteral("1"), report, 1887437);
    shoot(QStringLiteral("extra-qr--linked-dark"));
    service.send({{"op", "presence"}, {"present", false}});
    shoot(QStringLiteral("extra-qr--away-dark"));
    close();
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    view->applyTheme();
    view->selectPage(ProductView::Permissions);
    shoot(QStringLiteral("extra-permissions"));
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

#ifdef Q_OS_WIN
  void windowsSaysThatItsSoundStaysHere()
  {
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    Settings::setValue(deskskim::kReturnAudio, true);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    QVERIFY(view->m_returning->isVisible() && !view->m_returned->isVisible());
    QVERIFY(shows(view->m_returning, QStringLiteral("这台电脑的声音还不能在主控播放")));
    QVERIFY(!toggle(window, QStringLiteral("在主控播放这台电脑的声音")));
    QCOMPARE(deskskim::product::coreSettings().value(deskskim::kReturnAudio).toString(), QStringLiteral("false"));
  }
#else
  void theSoundStaysHereUntilTheUserTurnsItOn()
  {
    namespace prefs = deskskim::product;
    const SoundCheck check("standby");
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client, false);
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    core.setConnectionState(deskflow::core::ConnectionState::Connected);
    QVERIFY(settingsSection(window, QStringLiteral("声音")));
    settingsSection(window, QStringLiteral("声音"))->click();
    QVERIFY(view->m_returning->isVisible() && !view->m_returned->isVisible());
    auto *control = toggle(window, QStringLiteral("在主控播放这台电脑的声音"));
    QVERIFY(control && control->isEnabled() && !control->isChecked());
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("鼠标移到这台电脑，或主控对它开启 Sound Stick 时")));
    const auto passed = [] {
      QProcessEnvironment environment;
      prefs::applyProcessEnvironment(environment, Settings::CoreMode::Client);
      return environment.value(QLatin1String(deskskim::returnAudioVariable));
    };
    QCOMPARE(prefs::coreSettings().value(deskskim::kReturnAudio).toString(), QStringLiteral("false"));
    QVERIFY(passed().isEmpty());
    // Looking at the page asks the system for nothing.
    QTest::qWait(1200);
    QVERIFY(SoundCheck::started().isEmpty());
    captureSettingsPage(window, QStringLiteral("native-sound-client.png"));

    control->click();
    QVERIFY(control->isChecked());
    const auto saved = [] {
      return QSettings(Settings::settingsFile(), QSettings::IniFormat).value(deskskim::kReturnAudio);
    };
    QVERIFY(saved().toBool());
    QCOMPARE(passed(), QStringLiteral("1"));
    // The core takes it over when it starts the next time.
    QVERIFY(view->m_reconnect->isVisible());
    // It opens the channel it needs and nothing else.
    QVERIFY(prefs::extensionPermission(Settings::CoreMode::Client));
    for (const auto &key : {Settings::Security::ClipboardChannel, prefs::kAllowCapture, prefs::kFiles, prefs::kAllowLock,
                            prefs::kAllowIme, prefs::kAllowVoice})
      QVERIFY(!Settings::value(key).toBool());
#ifdef Q_OS_MACOS
    QTRY_COMPARE(SoundCheck::started().size(), 1);
    QTRY_VERIFY(!view->m_returnCheck);
#else
    QVERIFY(!view->m_returnCheck);
#endif

    // A window that opens later shows the choice and does not check again.
    {
      MainWindow later;
      later.show();
      later.m_product->selectPage(ProductView::Audio);
      QVERIFY(later.m_product->m_returnAudio->isChecked());
      QVERIFY(!later.m_product->m_returnCheck);
    }

    // The running core took it over, so turning it off waits for the next connection.
    view->rememberCoreSettings();
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
    control->click();
    QVERIFY(!control->isChecked() && !saved().toBool());
    QCOMPARE(passed(), QStringLiteral("0"));
    QVERIFY(view->m_reconnectText->text().contains(QStringLiteral("仍然有效")));

    // Opening the channel for something else does not bring it back, and without the channel nothing is sent.
    control->click();
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    view->refresh();
    QVERIFY(!control->isChecked());
    QVERIFY(view->openExtensions());
    view->refresh();
    QVERIFY(!control->isChecked());

    Settings::setValue(Settings::Security::TlsEnabled, false);
    view->refresh();
    QVERIFY(!control->isEnabled() && !control->isChecked());
    QCOMPARE(view->m_returningText->text(), QStringLiteral("需要先恢复加密。"));
  }

  void theControlledComputerSaysHowItsSoundIsDoing_data()
  {
    QTest::addColumn<QString>("state");
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("warns");
    QTest::newRow("connecting") << "connecting" << "鼠标移到这台电脑，或主控对它开启 Sound Stick 时" << false;
    QTest::newRow("not reported yet") << "" << "鼠标移到这台电脑，或主控对它开启 Sound Stick 时" << false;
    QTest::newRow("standby") << "standby" << "已就绪。" << false;
    QTest::newRow("playing") << "playing" << "听不到时，看主控的「设置 → 声音」" << false;
    QTest::newRow("old controller") << "controller-too-old" << "更新主控的 DeskSkim，再重新连接。" << true;
    QTest::newRow("controller without Windows") << "controller-cannot-play" << "目前只有 Windows 主控支持。" << true;
    QTest::newRow("disconnected") << "disconnected" << "断开主控再重新连接就能恢复。" << true;
#ifdef Q_OS_MACOS
    QTest::newRow("old system") << "unsupported" << "需要 macOS 14.2 或更高版本。" << true;
    QTest::newRow("no permission") << "no-permission" << "没有权限。先在「系统设置 → 隐私与安全性 → 录屏与系统录音」" << true;
    QTest::newRow("failed") << "failed" << "确认这台电脑有可用的输出设备" << true;
#else
    QTest::newRow("no PipeWire") << "unsupported" << "需要 PipeWire。" << true;
    QTest::newRow("failed") << "failed" << "WirePlumber" << true;
#endif
  }

  void theControlledComputerSaysHowItsSoundIsDoing()
  {
    QFETCH(QString, state);
    QFETCH(QString, text);
    QFETCH(bool, warns);
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    Settings::setValue(deskskim::kReturnAudio, true);
    const auto path = deskskim::returnStatePath(Settings::settingsFile());
    QVERIFY(writeFile(deskskim::returnAllowedPath(path), "this version"));
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    view->selectPage(ProductView::Audio);
    // Without a connection the file is from an earlier one.
    QVERIFY(writeFile(path, "playing"));
    view->refresh();
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("鼠标移到这台电脑，或主控对它开启 Sound Stick 时")));

    core.setProcessState(deskflow::core::ProcessState::Starting);
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    QVERIFY(!QFile::exists(path));
    core.setProcessState(deskflow::core::ProcessState::Started);
    core.setConnectionState(deskflow::core::ConnectionState::Connected);
    if (!state.isEmpty())
      QVERIFY(writeFile(path, state.toLatin1()));
    // Without a click: the page looks at it now and then.
    QTRY_VERIFY2(view->m_returningText->text().contains(text), qPrintable(view->m_returningText->text()));
    QCOMPARE(view->m_returningText->property("tone").toString(), warns ? QStringLiteral("warn") : QString());
    QVERIFY(view->m_returnAudio->isChecked());
    captureSettingsPage(window, QStringLiteral("native-sound-%1.png").arg(state.isEmpty() ? "none" : state));

    // A core that was started without it says nothing about it.
    view->m_coreSettings.insert(deskskim::kReturnAudio, QStringLiteral("false"));
    view->refresh();
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("鼠标移到这台电脑，或主控对它开启 Sound Stick 时")));
  }
#endif

#ifdef Q_OS_MACOS
  void anOldMacCannotTurnTheSoundOn()
  {
    const SoundCheck check("standby");
    const auto restore = qScopeGuard([] { ProductView::returnSupported.reset(); });
    ProductView::returnSupported = false;
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    QVERIFY(!view->m_returnAudio->isEnabled());
    QCOMPARE(view->m_returningText->text(), QStringLiteral("需要 macOS 14.2 或更高版本。"));
    // Chosen on a newer system: it can still be turned off.
    Settings::setValue(deskskim::kReturnAudio, true);
    view->refresh();
    QVERIFY(view->m_returnAudio->isEnabled() && view->m_returnAudio->isChecked());
    view->m_returnAudio->click();
    QVERIFY(!Settings::value(deskskim::kReturnAudio).toBool() && !view->m_returnAudio->isEnabled());
    QVERIFY(SoundCheck::started().isEmpty());
  }

  void turningTheSoundOnChecksThePermission_data()
  {
    QTest::addColumn<QByteArray>("answer");
    QTest::addColumn<QString>("text");
    QTest::newRow("allowed") << QByteArray("standby") << "鼠标移到这台电脑，或主控对它开启 Sound Stick 时";
    QTest::newRow("refused") << QByteArray("no-permission") << "再回来把这个开关关掉重新打开。";
    QTest::newRow("unsupported") << QByteArray("unsupported") << "需要 macOS 14.2 或更高版本。";
    QTest::newRow("no output device") << QByteArray("failed") << "没能完成检查。";
    QTest::newRow("crashed") << QByteArray("crash") << "没能完成检查。";
    QTest::newRow("program missing") << QByteArray() << "没能完成检查。";
  }

  void turningTheSoundOnChecksThePermission()
  {
    QFETCH(QByteArray, answer);
    QFETCH(QString, text);
    const SoundCheck check(answer);
    if (answer.isEmpty())
      SoundCheck::neverReal();
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    view->m_returnAudio->click();
    QTRY_VERIFY(!view->m_returnCheck);
    QVERIFY2(view->m_returningText->text().contains(text), qPrintable(view->m_returningText->text()));
    QCOMPARE(view->m_returningText->property("tone").toString(), answer == "standby" ? QString() : QStringLiteral("warn"));
    QVERIFY(view->m_returnAudio->isChecked());
    QCOMPARE(SoundCheck::started().size(), answer.isEmpty() ? 0 : 1);

    // As the text says: turned off and on again, it checks once more.
    qputenv(SoundCheck::variable, "standby");
    ProductView::returnProgram = QCoreApplication::applicationFilePath();
    view->m_returnAudio->click();
    view->m_returnAudio->click();
    QTRY_VERIFY(!view->m_returnCheck);
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("鼠标移到这台电脑，或主控对它开启 Sound Stick 时")));
  }

  // The check only says that this Mac may capture. A controller that refused still does, until the next connection.
  void aCheckDoesNotHideHowTheConnectionEnded_data()
  {
    QTest::addColumn<QByteArray>("state");
    QTest::addColumn<QString>("text");
    QTest::newRow("too old") << QByteArray("controller-too-old") << "更新主控的 DeskSkim";
    QTest::newRow("not Windows") << QByteArray("controller-cannot-play") << "目前只有 Windows 主控支持";
    QTest::newRow("refused") << QByteArray("failed") << "没能播放。主控要用 Windows";
    QTest::newRow("lost") << QByteArray("disconnected") << "断开主控再重新连接";
  }

  void aCheckDoesNotHideHowTheConnectionEnded()
  {
    QFETCH(QByteArray, state);
    QFETCH(QString, text);
    const SoundCheck check("no-permission");
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    Settings::setValue(deskskim::kReturnAudio, true);
    const auto path = deskskim::returnStatePath(Settings::settingsFile());
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    auto &core = window.m_coreProcess;
    core.setProcessState(deskflow::core::ProcessState::Starting);
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    core.setConnectionState(deskflow::core::ConnectionState::Connected);
    QVERIFY(writeFile(path, state));
    const auto again = [&] {
      view->m_returnAudio->click();
      view->m_returnAudio->click();
      return QTest::qWaitFor([&] { return !view->m_returnCheck; });
    };
    // What the check finds comes first, then the connection again.
    QVERIFY(again());
    QVERIFY2(view->m_returningText->text().startsWith(QStringLiteral("没有权限。")), qPrintable(view->m_returningText->text()));
    qputenv(SoundCheck::variable, "standby");
    QVERIFY(again());
    QVERIFY2(view->m_returningText->text().contains(text), qPrintable(view->m_returningText->text()));
    // A check that is ended has changed nothing.
    qputenv(SoundCheck::variable, "wait");
    view->m_returnAudio->click();
    view->m_returnAudio->click();
    QVERIFY(view->m_returnCheck);
    view->m_returnAudio->click();
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), state);
  }

  void aMissingPermissionShowsBeforeThePointerComes()
  {
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    Settings::setValue(deskskim::kReturnAudio, true);
    MainWindow window;
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Audio);
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("没有权限。")));
    auto &core = window.m_coreProcess;
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    core.setConnectionState(deskflow::core::ConnectionState::Connected);
    QVERIFY(writeFile(deskskim::returnStatePath(Settings::settingsFile()), "standby"));
    view->refresh();
    QVERIFY(view->m_returningText->text().startsWith(QStringLiteral("没有权限。")));
  }

  // The system may be asking the user, so the check can take any time. Nothing waits for it.
  void aCheckThatWaitsForTheUserEndsWithTheSwitch()
  {
    const SoundCheck check("wait");
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Client);
    auto window = std::make_unique<MainWindow>();
    window->show();
    window->m_product->selectPage(ProductView::Audio);
    const auto running = [](const QByteArray &id) { return ::kill(id.toInt(), 0) == 0; };
    const auto start = [&](int count) {
      QElapsedTimer clicked;
      clicked.start();
      window->m_product->m_returnAudio->click();
      return clicked.elapsed() < 1000 && QTest::qWaitFor([&] { return SoundCheck::started().size() == count; }) &&
             running(SoundCheck::started().last()) &&
             window->m_product->m_returningText->text().startsWith(QStringLiteral("正在检查。"));
    };
    QVERIFY(start(1));
    window->m_product->m_returnAudio->click();
    QTRY_VERIFY(!running(SoundCheck::started().last()));
    QVERIFY(window->m_product->m_returningText->text().startsWith(QStringLiteral("鼠标移到这台电脑，或主控对它开启 Sound Stick 时")));

    // Another language builds the page again.
    QVERIFY(start(2));
    const auto *before = window->m_product;
    Q_EMIT I18N::instance()->languageChanged(I18N::currentLanguage());
    QTRY_VERIFY(window->m_product != before);
    QTest::qWait(100);
    QVERIFY(running(SoundCheck::started().last()));
    QVERIFY(window->m_product->m_returnCheck);
    QVERIFY(window->m_product->m_returningText->text().startsWith(QStringLiteral("正在检查。")));

    // This computer becomes the controller.
    window->setProductRole(Settings::CoreMode::Server);
    QTRY_VERIFY(!running(SoundCheck::started().last()));
    window->setProductRole(Settings::CoreMode::Client);
    window->m_product->selectPage(ProductView::Audio);
    window->m_product->m_returnAudio->click();

    QVERIFY(start(3));
    window.reset();
    QTRY_VERIFY(!running(SoundCheck::started().last()));
  }
#endif

  void theControllerSaysWhoseSoundItPlays()
  {
    QTemporaryDir profile;
    prepareSound(profile, Settings::CoreMode::Server);
    MainWindow window;
    window.resize(1120, 800);
    window.show();
    auto *view = window.m_product;
    auto &core = window.m_coreProcess;
    view->selectPage(ProductView::Audio);
    QVERIFY(view->m_returned->isVisible() && !view->m_returning->isVisible());
#ifndef Q_OS_WIN
    // Not a matter of the version.
    QCOMPARE(view->m_returnedText->text(), QStringLiteral("这台主控还不能播放。目前只有 Windows 主控支持。"));
    QVERIFY(!view->m_allowReturned->isVisible());
#endif
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stop = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    const auto shown = [&](const QString &output, const QString &device = {}) {
      window.m_workbenchSnapshot = playingSnapshot(output, device);
      view->refresh();
      return view->m_returnedText->text();
    };
    const auto warns = [&] { return view->m_returnedText->property("tone").toString() == "warn"; };
#ifndef Q_OS_WIN
    QVERIFY(shown("unavailable").contains(QStringLiteral("只有 Windows 主控支持")));
#endif
    QVERIFY(shown("idle").contains(QStringLiteral("在被控电脑的「设置 → 声音」里打开")) && !warns());
    captureSettingsPage(window, QStringLiteral("native-sound-host.png"));
    QCOMPARE(shown("playing", "MacBook"), QStringLiteral("正在播放 MacBook 的声音。"));
    QVERIFY(!warns());
    captureSettingsPage(window, QStringLiteral("native-sound-host-playing.png"));
    QVERIFY(shown("idle").contains(QStringLiteral("在被控电脑的「设置 → 声音」里打开")));
    QVERIFY(shown("no-device", "MacBook").contains(QStringLiteral("接上扬声器或耳机")) && warns());
    QVERIFY(shown("no-session", "MacBook").contains(QStringLiteral("登录并解锁")) && warns());
    QVERIFY(shown("failed", "MacBook").contains(QStringLiteral("换一个输出设备")) && warns());

    // Devices reach it over the extension channel, which the controller has to allow too.
    Settings::setValue(Settings::Security::ExtensionChannel, false);
    view->rememberCoreSettings();
    QVERIFY(shown("idle").startsWith(QStringLiteral("允许后，")));
    captureSettingsPage(window, QStringLiteral("native-sound-host-allow.png"));
    auto *allow = button(window, QStringLiteral("允许播放"));
    QVERIFY(allow);
    allow->click();
    QVERIFY(deskskim::product::extensionPermission(Settings::CoreMode::Server));
    QVERIFY(!Settings::value(Settings::Security::ClipboardChannel).toBool());
    QVERIFY(!Settings::value(deskskim::product::kAllowCapture).toBool());
    QVERIFY(!allow->isVisible() && view->m_reconnect->isVisible());
    Settings::setValue(Settings::Security::TlsEnabled, false);
    QCOMPARE(shown("idle"), QStringLiteral("需要先恢复加密。"));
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
    // The English text is not cut, however wide the font.
    change->setText(QStringLiteral("Change"));
    QTRY_VERIFY2(change->width() >= change->sizeHint().width() && change->geometry().right() < view->m_sidebar->width(),
                 qPrintable(QStringLiteral("%1 of %2").arg(change->width()).arg(change->sizeHint().width())));
    change->setText(QStringLiteral("更换角色"));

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

    Settings::setValue(deskskim::product::kFileSharingShortcut, QKeySequence(kControl | Qt::Key_5).toString(QKeySequence::PortableText));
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
        QTest::keyClick(recorder, Qt::Key_NumberSign, kControl);
        QVERIFY(!save(rule)->isEnabled());
        QVERIFY(shows(rule, QStringLiteral("这里不支持符号键和小键盘，请换一个键。")));
        QTest::keyClick(recorder, Qt::Key_5, kControl);
        QVERIFY(!save(rule)->isEnabled());
        QVERIFY(shows(rule, QStringLiteral("这个组合键已用于其他操作。")));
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
    QVERIFY(view->m_smoothScrolling->isChecked());
    captureSettingsPage(window, QStringLiteral("native-scrolling.png"));

    auto &core = window.m_coreProcess;
    core.setProcessState(deskflow::core::ProcessState::Started);
    const auto stopped = qScopeGuard([&] { core.setProcessState(deskflow::core::ProcessState::Stopped); });
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
#ifdef Q_OS_MACOS
    // Like the other choices on this page, it waits for the next connection.
    QVERIFY(view->m_smoothScrolling->isVisible());
    view->m_smoothScrolling->click();
    QVERIFY(!deskskim::product::smoothScrollingEnabled());
    QVERIFY(!view->m_smoothScrolling->isChecked());
    QVERIFY(view->m_reconnect->isVisible());
    view->m_smoothScrolling->click();
    QVERIFY(deskskim::product::smoothScrollingEnabled());
    QVERIFY(!view->m_reconnect->isVisible());
#else
    QVERIFY(!view->m_smoothScrolling->isVisible());
#endif

    view->m_invertScroll->click();
    QVERIFY(Settings::value(Settings::Client::InvertYScroll).toBool());
    QVERIFY(Settings::value(Settings::Client::InvertXScroll).toBool());
    Q_EMIT view->m_scrollSpeed->activated(view->m_scrollSpeed->findData(1.5));
    QCOMPARE(Settings::value(Settings::Client::YScrollScale).toDouble(), 1.5);
    QCOMPARE(Settings::value(Settings::Client::XScrollScale).toDouble(), 1.5);
    QCOMPARE(view->m_scrollSpeed->count(), 5);
  }

  void pointerSpeedBelongsToOneDevice()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    Settings::setValue(prefs::kPointerSpeeds, QVariantMap{{"omarchy", 1.1}});
    MainWindow window;
    window.serverConfig().addClient(QStringLiteral("MacBook"));
    window.serverConfig().addClient(QStringLiteral("omarchy"));
    window.show();
    auto *view = window.m_product;
    view->refresh();
    const auto select = [&](const QString &name) {
      const auto *model = view->m_layoutGrid->model();
      for (int row = 0; row < model->rowCount(); ++row)
        for (int column = 0; column < model->columnCount(); ++column)
          if (model->index(row, column).data().toString() == name)
            view->m_layoutGrid->setCurrentIndex(model->index(row, column));
      view->refresh();
      return view->displayedLayoutDevice() == name;
    };
    int opened = 0;
    int expected = 3;
    const auto withChoice = [&](const std::function<void(QComboBox &)> &use) {
      QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        const auto close = qScopeGuard([&] { dialog->reject(); });
        auto *choice = dialog->findChild<QComboBox *>(QStringLiteral("pointerSpeed"));
        QVERIFY(choice && choice->isVisible() && choice->isEnabled());
        use(*choice);
        ++opened;
      });
      view->m_deviceMenu->click();
    };
    const auto choose = [](QComboBox &choice, double speed) {
      const auto index = choice.findData(speed);
      QVERIFY(index >= 0);
      choice.setCurrentIndex(index);
      Q_EMIT choice.activated(index);
    };

    // The controller moves its own pointer, so its window has no such choice.
    QVERIFY(select(window.serverConfig().getServerName()));
    QVERIFY(!view->m_deviceMenu->isVisible());

    QVERIFY(select(QStringLiteral("MacBook")));
    const auto before = prefs::coreSettings();
    withChoice([&](QComboBox &choice) {
      QStringList labels;
      for (int index = 0; index < choice.count(); ++index)
        labels.append(choice.itemText(index));
      QCOMPARE(labels, QStringList({"0.5", "0.75", "1.0", "1.25", "1.5", "2.0"}));
      QCOMPARE(choice.currentText(), QStringLiteral("1.0"));
      choose(choice, 0.75);
    });
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("MacBook")), 0.75);
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("omarchy")), 1.1);
    QCOMPARE(prefs::coreSettings(), before);
    QCOMPARE(QSettings(Settings::settingsFile(), QSettings::IniFormat).value(prefs::kPointerSpeeds).toMap(),
             QVariantMap({{"MacBook", 0.75}, {"omarchy", 1.1}}));

    // Another valid value in the file stays selected until the user picks a different one.
    QVERIFY(select(QStringLiteral("omarchy")));
    withChoice([&](QComboBox &choice) {
      QCOMPARE(choice.count(), 7);
      QCOMPARE(choice.currentText(), QStringLiteral("1.1"));
    });
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("omarchy")), 1.1);

    auto &core = window.m_coreProcess;
    const auto stopped = qScopeGuard([&] {
      core.m_lastProcessMode.reset();
      core.m_layoutTrialKey.clear();
      core.setProcessState(deskflow::core::ProcessState::Stopped);
    });
    core.setMode(Settings::CoreMode::Server);
    core.setProcessState(deskflow::core::ProcessState::Started);
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
    // A core run by the service takes no live changes. Nothing disconnects until the user asks for it.
    Settings::setValue(Settings::Core::ProcessMode, Settings::ProcessMode::Service);
    core.m_lastProcessMode = Settings::ProcessMode::Service;
    QVERIFY(!core.canControlWorkbench());
    withChoice([&](QComboBox &choice) {
      choose(choice, 1.25);
      QVERIFY(view->m_reconnect->isVisible());
      choose(choice, 1.5);
    });
    QVERIFY(core.isStarted());
    QVERIFY(view->m_reconnect->isVisible());
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("omarchy")), 1.5);
    Settings::setValue(Settings::Core::ProcessMode, Settings::ProcessMode::Desktop);
#ifndef Q_OS_WIN
    {
      // Stand in for the core in a private folder, away from a DeskSkim that is really running.
      const auto original = qgetenv("TMPDIR");
      const auto restore = qScopeGuard([&] { original.isNull() ? qunsetenv("TMPDIR") : qputenv("TMPDIR", original); });
      qputenv("TMPDIR", QFile::encodeName(profile.path()));
      QLocalServer server;
      QVERIFY(server.listen(kCoreIpcName));
      QVERIFY(server.fullServerName().startsWith(profile.path()));
      QByteArray received;
      connect(&server, &QLocalServer::newConnection, &server, [&] {
        auto *client = server.nextPendingConnection();
        connect(client, &QLocalSocket::readyRead, client, [&received, client] {
          const auto data = client->readAll();
          received += data;
          if (data.startsWith("hello="))
            client->write(data);
        });
      });
      deskflow::gui::ipc::CoreIpcClient client;
      core.m_coreIpcClient = &client;
      const auto detach = qScopeGuard([&] { core.m_coreIpcClient = nullptr; });
      client.connectToServer();
      QTRY_VERIFY(client.isConnected());
      const auto action = [](double speed) {
        return "workbenchAction=key=" + prefs::pointerSpeedAction(QStringLiteral("omarchy"), speed).toUtf8() + '\n';
      };
      core.m_lastProcessMode = Settings::ProcessMode::Desktop;
      core.m_layoutTrialKey = QStringLiteral("key");
      QVERIFY(core.canControlWorkbench());
      // A speed chosen before the core listened reaches it now, and only the changed device is sent.
      view->refresh();
      QTRY_VERIFY(received.endsWith(action(1.5)));
      QVERIFY(!view->m_reconnect->isVisible());
      withChoice([&](QComboBox &choice) { choose(choice, 2.0); });
      QTRY_VERIFY(received.endsWith(action(2.0)));
      // Picking the same speed again changes nothing.
      withChoice([&](QComboBox &choice) { choose(choice, 2.0); });
      QTest::qWait(50);
      QCOMPARE(received.count("workbenchAction="), 2);
      QVERIFY(core.isStarted());
      QVERIFY(!view->m_reconnect->isVisible());
      QCOMPARE(prefs::pointerSpeed(QStringLiteral("omarchy")), 2.0);
      expected += 2;
    }
#endif
    QCOMPARE(prefs::pointerSpeed(QStringLiteral("MacBook")), 0.75);
    QCOMPARE(opened, expected);
  }

  void soundStickKeepsOneDevicePlaying()
  {
    namespace prefs = deskskim::product;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    Settings::setValue(Settings::Core::ComputerName, QStringLiteral("Studio-PC"));
    Settings::setValue(Settings::Security::ExtensionChannel, true);
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    const auto appearance = qScopeGuard([] {
      Settings::setValue(prefs::kAppearance, QString{});
      prefs::applyAppearance();
    });
    MainWindow window;
    auto &core = window.m_coreProcess;
    const auto stopped = qScopeGuard([&] {
      core.m_lastProcessMode.reset();
      core.m_layoutTrialKey.clear();
      core.setProcessState(deskflow::core::ProcessState::Stopped);
    });
    auto *view = window.m_product;
    view->addScreen(QStringLiteral("MacBook"));
    view->addScreen(QStringLiteral("omarchy"));
    window.resize(1120, 800);
    window.show();
    const auto share = [&](bool macOnline, bool macShares, const QString &output = QStringLiteral("playing")) {
      window.m_workbenchSnapshot = QJsonObject{{"version", 1}, {"focus", "Studio-PC"}, {"microphoneMode", "follow"}, {"returnOutput", output},
        {"devices", QJsonArray{
          QJsonObject{{"name", "Studio-PC"}, {"primary", true}, {"input", true}},
          QJsonObject{{"name", "MacBook"}, {"input", macOnline}, {"clipboard", true}, {"capture", true}, {"microphone", true}, {"lock", true},
                      {"sharesSound", macShares}, {"playingSound", macShares && Settings::value(prefs::kSoundStick) == "MacBook"}},
          QJsonObject{{"name", "omarchy"}, {"input", true}, {"clipboard", true}, {"sharesSound", true}}}}};
      view->refresh();
    };
    const auto select = [&](const QString &name) {
      const auto *model = view->m_layoutGrid->model();
      for (int row = 0; row < model->rowCount(); ++row)
        for (int column = 0; column < model->columnCount(); ++column)
          if (model->index(row, column).data().toString() == name)
            view->m_layoutGrid->setCurrentIndex(model->index(row, column));
      view->refresh();
    };
    const auto screenshots = qEnvironmentVariable("DESKSKIM_PRODUCT_SCREENSHOTS");
    const auto capture = [&](const QString &file) {
      QCoreApplication::processEvents();
      if (screenshots.isEmpty())
        return;
      QTest::qWait(150);
      QVERIFY(window.grab().save(QDir(screenshots).filePath(file)));
    };
    const auto chosen = [] { return Settings::value(prefs::kSoundStick).toString(); };
    // The band is the only place on the desk with this color, apart from the outline of the selected card.
    const auto bandPixels = [&](const QColor &color) {
      const auto image = view->m_layoutGrid->viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
      int pixels = 0;
      for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
          pixels += image.pixelColor(x, y) == color;
      return pixels / (image.devicePixelRatio() * image.devicePixelRatio());
    };

    core.setMode(Settings::CoreMode::Server);
    core.setProcessState(deskflow::core::ProcessState::Started);
    // Off unless the user turns it on, and the controller itself has no such switch.
    share(true, true);
    QVERIFY(chosen().isEmpty());
    select(window.serverConfig().getServerName());
    QVERIFY(!view->m_soundStickLine->isVisible());
    select(QStringLiteral("MacBook"));
    QVERIFY(view->m_soundStickLine->isVisible() && view->m_soundStick->isEnabled() && !view->m_soundStick->isChecked());
    capture(QStringLiteral("sound-stick-off.png"));

    // It needs a device that shares its sound.
    share(true, false);
    QVERIFY(!view->m_soundStick->isEnabled());
    QVERIFY(view->m_soundStickText->text().contains(QStringLiteral("在主控播放这台电脑的声音")));
    share(false, false);
    QVERIFY(!view->m_soundStick->isEnabled());

    share(true, true);
    const auto accent = prefs::themeColor(u"accent");
    select(window.serverConfig().getServerName());
    const auto plain = bandPixels(accent);
    select(QStringLiteral("MacBook"));
    const auto before = prefs::coreSettings();
    core.m_lastProcessMode = Settings::ProcessMode::Service;
    view->m_soundStick->click();
    QCOMPARE(chosen(), QStringLiteral("MacBook"));
    QCOMPARE(QSettings(Settings::settingsFile(), QSettings::IniFormat).value(prefs::kSoundStick).toString(), QStringLiteral("MacBook"));
    QCOMPARE(prefs::coreSettings(), before);
    QVERIFY(view->m_soundStick->isChecked());
    QCOMPARE(view->m_capabilities[ProductView::Sound].detail->text(), QStringLiteral("一直在这里播放"));
    // A core run by the service takes no live changes.
    QVERIFY(view->m_reconnect->isVisible());
    share(true, true);
    view->rememberCoreSettings();
    view->refresh();
    QVERIFY(!view->m_reconnect->isVisible());
    capture(QStringLiteral("sound-stick-on.png"));
    select(window.serverConfig().getServerName());
    QVERIFY(bandPixels(accent) > plain + 1000);
    select(QStringLiteral("MacBook"));
    Settings::setValue(prefs::kAppearance, QStringLiteral("dark"));
    prefs::applyAppearance();
    view->applyTheme();
    capture(QStringLiteral("sound-stick-on--dark.png"));
    Settings::setValue(prefs::kAppearance, QStringLiteral("light"));
    prefs::applyAppearance();
    view->applyTheme();
    window.resize(800, 720);
    capture(QStringLiteral("sound-stick-on--narrow.png"));
    window.resize(1120, 800);

    // While the device is away it can still be turned off, and the band is gray.
    share(false, false);
    QVERIFY(view->m_soundStick->isEnabled() && view->m_soundStick->isChecked());
    capture(QStringLiteral("sound-stick-waiting.png"));
    select(window.serverConfig().getServerName());
    QVERIFY(bandPixels(accent) < plain + 500);
    share(true, true, QStringLiteral("no-device"));
    select(QStringLiteral("MacBook"));
    QCOMPARE(view->m_soundStickText->property("tone").toString(), QStringLiteral("warn"));

    // Only one device at a time.
    share(true, true);
    select(QStringLiteral("omarchy"));
    QVERIFY(!view->m_soundStick->isChecked());
    QVERIFY(view->m_soundStickText->text().contains(QStringLiteral("MacBook")));
    capture(QStringLiteral("sound-stick-other.png"));
#ifndef Q_OS_WIN
    {
      // Stand in for the core in a private folder, away from a DeskSkim that is really running.
      const auto original = qgetenv("TMPDIR");
      const auto restore = qScopeGuard([&] { original.isNull() ? qunsetenv("TMPDIR") : qputenv("TMPDIR", original); });
      qputenv("TMPDIR", QFile::encodeName(profile.path()));
      QLocalServer server;
      QVERIFY(server.listen(kCoreIpcName));
      QVERIFY(server.fullServerName().startsWith(profile.path()));
      QByteArray received;
      connect(&server, &QLocalServer::newConnection, &server, [&] {
        auto *client = server.nextPendingConnection();
        connect(client, &QLocalSocket::readyRead, client, [&received, client] {
          const auto data = client->readAll();
          received += data;
          if (data.startsWith("hello="))
            client->write(data);
        });
      });
      deskflow::gui::ipc::CoreIpcClient client;
      core.m_coreIpcClient = &client;
      const auto detach = qScopeGuard([&] { core.m_coreIpcClient = nullptr; });
      client.connectToServer();
      QTRY_VERIFY(client.isConnected());
      core.m_lastProcessMode = Settings::ProcessMode::Desktop;
      core.m_layoutTrialKey = QStringLiteral("key");
      QVERIFY(core.canControlWorkbench());
      view->m_soundStick->click();
      QCOMPARE(chosen(), QStringLiteral("omarchy"));
      QTRY_VERIFY(received.endsWith("workbenchAction=key=soundStick:b21hcmNoeQ\n"));
      QVERIFY(!view->m_reconnect->isVisible());
      view->m_soundStick->click();
      QVERIFY(chosen().isEmpty());
      QTRY_VERIFY(received.endsWith("workbenchAction=key=soundStick:\n"));
      view->refresh();
      QTest::qWait(50);
      QCOMPARE(received.count("workbenchAction="), 2);
    }
#endif
    // A controller that cannot play anything does not offer it.
    share(true, false, QStringLiteral("unavailable"));
    select(QStringLiteral("MacBook"));
#ifndef Q_OS_WIN
    QVERIFY(!view->m_soundStickLine->isVisible());
#endif

    // A device that leaves the layout does not keep the choice. A running core would be restarted for that.
    core.setProcessState(deskflow::core::ProcessState::Stopped);
    Settings::setValue(prefs::kSoundStick, QStringLiteral("omarchy"));
    view->removeScreen(QStringLiteral("omarchy"));
    QVERIFY(chosen().isEmpty());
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

  void oneShortcutLightsEveryScreen()
  {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("profile.ini"));
    Settings::setStateFile(profile.filePath("state.ini"));
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Server);
    MainWindow window;
    window.resize(1080, 740);
    window.show();
    auto *view = window.m_product;
    view->selectPage(ProductView::Controller);
    const auto &light = view->m_shortcuts[ProductView::LightShortcut];
    const auto &lock = view->m_shortcuts[ProductView::LockShortcut];
    QCOMPARE(button(*view, QStringLiteral("更改点亮全部屏幕快捷键"), true), light.edit);
    // As saved, not only as shown.
    const auto saved = [](Action::Type type) {
      QStringList keys;
      const ServerConfig config;
      for (const auto &hotkey : config.hotkeys())
        for (const auto &action : hotkey.actions())
          if (action.type() == static_cast<int>(type))
            keys.append(hotkey.keySequence().toString().toLower());
      return keys;
    };
    using enum Action::Type;
    const auto press = [&](const ProductView::ShortcutDisplay &display, int key, Qt::KeyboardModifiers modifiers) {
      if (!display.recording)
        display.edit->click();
      QKeyEvent event(QEvent::KeyPress, key, modifiers);
      QApplication::sendEvent(display.recorder, &event);
    };

    // Not set until the user does it.
    QCOMPARE(saved(lightScreens), QStringList{});
    QVERIFY(light.bindings.isEmpty() && light.status->isVisible());
    QCOMPARE(light.status->text(), QStringLiteral("未设置"));
    QCOMPARE(light.edit->text(), QStringLiteral("设置"));
    const auto locking = saved(lockGroup);

    press(light, Qt::Key_J, kControlAlt);
    QCOMPARE(saved(lightScreens), QStringList("control+alt+j"));
    QVERIFY(!light.recording && !light.status->isVisible());
    QCOMPARE(light.edit->text(), QStringLiteral("更改"));
    QCOMPARE(saved(lockGroup), locking);
    // What the core reads.
    const auto file = profile.filePath(QStringLiteral("core.conf"));
    QVERIFY(window.serverConfig().save(file));
    QFile config(file);
    QVERIFY(config.open(QIODevice::ReadOnly));
    QCOMPARE(config.readAll().count(" = lightScreens"), 1);

    press(light, Qt::Key_M, kControlAlt);
    QCOMPARE(saved(lightScreens), QStringList("control+alt+m"));

    // Taken in both directions, and nothing changes.
    press(lock, Qt::Key_M, kControlAlt);
    QVERIFY(lock.recording);
    QCOMPARE(lock.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(lock.recorder, Qt::Key_Escape);
    press(lock, Qt::Key_K, kControlAlt);
    press(light, Qt::Key_K, kControlAlt);
    QVERIFY(light.recording);
    QCOMPARE(light.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(light.recorder, Qt::Key_Escape);
    QCOMPARE(saved(lightScreens), QStringList("control+alt+m"));
    QCOMPARE(saved(lockGroup), QStringList("control+alt+k"));

    // The file window has its shortcut in another setting.
    const auto &files = view->m_shortcuts[ProductView::FileShortcut];
    const QKeySequence opening(kControl | Qt::Key_5);
    Settings::setValue(deskskim::product::kFileSharingShortcut, opening.toString(QKeySequence::PortableText));
    press(light, Qt::Key_5, kControl);
    QVERIFY(light.recording);
    QCOMPARE(light.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(light.recorder, Qt::Key_Escape);
    press(files, Qt::Key_M, kControlAlt);
    QVERIFY(files.recording);
    QCOMPARE(files.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(files.recorder, Qt::Key_Escape);
    // Keys that the core cannot read back, or that are another key for the file window.
    for (const auto *each : {&light, &lock, &files})
      for (const auto &[key, extra] : {std::pair{Qt::Key_NumberSign, Qt::ShiftModifier}, {Qt::Key_ParenRight, Qt::ShiftModifier},
                                       {Qt::Key_Equal, Qt::NoModifier}, {Qt::Key_Plus, Qt::KeypadModifier},
                                       {Qt::Key_7, Qt::KeypadModifier}, {Qt::Key_Enter, Qt::KeypadModifier}}) {
        press(*each, key, kControl | extra);
        QVERIFY(each->recording);
        QCOMPARE(each->note->text(), QStringLiteral("这里不支持符号键和小键盘，请换一个键。"));
        QTest::keyClick(each->recorder, Qt::Key_Escape);
      }
    QCOMPARE(saved(lightScreens), QStringList("control+alt+m"));
    QCOMPARE(deskskim::product::fileSharingShortcut(), opening);
    for (const auto key : {Qt::Key_F6, Qt::Key_Return, Qt::Key_Space, Qt::Key_Home, Qt::Key_Up}) {
#ifdef Q_OS_MACOS
      press(light, key, kControlAlt | (key == Qt::Key_Up ? Qt::KeypadModifier : Qt::NoModifier));
#else
      press(light, key, kControlAlt);
#endif
      QVERIFY2(!light.recording, qPrintable(light.note->text()));
    }
#ifdef Q_OS_WIN
    // Saved by an earlier version. The system has one key for both.
    Settings::setValue(deskskim::product::kFileSharingShortcut, QKeySequence(kControl | Qt::Key_Enter).toString(QKeySequence::PortableText));
    press(light, Qt::Key_Return, kControl);
    QVERIFY(light.recording);
    QCOMPARE(light.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(light.recorder, Qt::Key_Escape);
    Settings::setValue(deskskim::product::kFileSharingShortcut, opening.toString(QKeySequence::PortableText));
#endif
    press(light, Qt::Key_M, kControlAlt);
    window.setProductRole(Settings::CoreMode::Client);
    const auto &clientFiles = view->m_shortcuts[ProductView::ClientFileShortcut];
    press(clientFiles, Qt::Key_M, kControlAlt);
    QVERIFY(clientFiles.recording);
    QCOMPARE(clientFiles.note->text(), QStringLiteral("这个组合键已用于其他操作。"));
    QTest::keyClick(clientFiles.recorder, Qt::Key_Escape);
    window.setProductRole(Settings::CoreMode::Server);
    view->selectPage(ProductView::Controller);
    QCOMPARE(deskskim::product::fileSharingShortcut(), opening);
    QCOMPARE(saved(lightScreens), QStringList("control+alt+m"));

    press(light, Qt::Key_Backspace, Qt::NoModifier);
    QCOMPARE(saved(lightScreens), QStringList{});
    QCOMPARE(saved(lockGroup), QStringList("control+alt+k"));
    QVERIFY(light.status->isVisible());

    // Only the controller has it.
    window.setProductRole(Settings::CoreMode::Client);
    QVERIFY(view->m_navigation[ProductView::Controller]->isHidden());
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
    auto *audio = button(*view, QStringLiteral("声音"));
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
    QVERIFY(button(window, QStringLiteral("Sound")));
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
          QVERIFY2(scroll->horizontalScrollBar()->maximum() == 0, qPrintable(QStringLiteral("page %1 is too wide").arg(page)));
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

int main(int argc, char *argv[])
{
  if (argc > 2 && argv[1] == PhoneService::option)
    return PhoneService::run(argc, argv);
  if (argc == 2 && argv[1] == ProductViewTests::SoundCheck::option)
    return ProductViewTests::SoundCheck::run();
  QApplication app(argc, argv);
  app.setAttribute(Qt::AA_Use96Dpi);
  QTEST_SET_MAIN_SOURCE_PATH
  ProductViewTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "ProductView_test.moc"
