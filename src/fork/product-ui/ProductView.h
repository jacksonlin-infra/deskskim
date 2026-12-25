// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Action.h"
#include "common/Hotkey.h"
#include "discovery/recovery.h"
#include "gui/config/ComputerList.h"
#include "workbench.h"

#include "net/Fingerprint.h"

#include <QDeadlineTimer>
#include <QDateTime>
#include <QDialog>
#include <QFrame>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>

#include <array>
#include <functional>
#include <optional>
#include <utility>

class MainWindow;

// Five bars that rise with the loudness arriving from the controller. They lie flat in grey while nothing
// arrives and in green while the sound is silent.
class LevelMeter final : public QWidget
{
public:
  // A round sound badge: five bars that rest in a wave shape and follow the level while sound arrives.
  LevelMeter(QWidget *parent, int diameter);
  void setLevel(int level);
  int level() const
  {
    return m_level;
  }

protected:
  void paintEvent(QPaintEvent *) override;

private:
  static constexpr int bars = 5;

  int m_level = -1;
  double m_shown = 0;
  double m_phase = 0;
  QTimer m_animation{this};
};
class ComputerSetupModel;
class ComputerSetupView;
class FileNameLabel;
class PeerPanel;
class QButtonGroup;
class QBoxLayout;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QHBoxLayout;
class QKeyEvent;
class QLineEdit;
class QProcess;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;

// A few choices side by side, used like a combo box.
class ChoiceButtons : public QFrame
{
  Q_OBJECT

public:
  explicit ChoiceButtons(QWidget *parent);
  void addItem(const QString &title, const QVariant &data = {});
  void setCurrentIndex(int index);
  int currentIndex() const;
  QVariant itemData(int index) const { return m_data.value(index); }
  QVariant currentData() const { return itemData(currentIndex()); }
  int findData(const QVariant &data) const { return int(m_data.indexOf(data)); }

Q_SIGNALS:
  // Only a choice by the user, like QComboBox::activated.
  void activated(int index);

private:
  QButtonGroup *m_group;
  QVariantList m_data;
};

class ProductView : public QWidget
{
  Q_OBJECT

public:
  explicit ProductView(MainWindow &window, const ProductView *previous = nullptr);
  ~ProductView() override;
  static QIcon applicationIcon();
  static void prepareApplication();
  static QString styleSheetForWindow();
  static void styleLayoutGrid(ComputerSetupView &grid, const deskskim::WorkbenchState *state = nullptr);
  void refresh();
  void showDevices();
  void showFiles() { selectPage(Files); }
  int currentPage() const;
  void restorePage(int page);
  void addScreen(const QString &name);
  void showSettings() { selectPage(Preferences); }
  void showServerSettings() { selectPage(ServerSettings); }
  void showDiagnostics();
  void editDevicePermissions() { selectPage(Permissions); }
  // True when the core was using an address found on the network. It goes back to the address in the settings.
  bool refuseFoundController();
  void choseController(const QString &fingerprint);
  void recordEvent(const QString &type, const QString &device = {}, const QString &other = {});
  static QIcon trayIcon(bool symbolic);

protected:
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  bool eventFilter(QObject *object, QEvent *event) override;

private:
  friend class ProductViewTests;

  enum Page {
    Devices, Files, Controller, Audio, Preferences, ServerSettings, Diagnostics, Permissions,
    Scrolling, Automation, Advanced, PageCount
  };

  // The first four follow kBindingTypes.
  enum ShortcutId {
    LockShortcut, LightShortcut, CaptureShortcut, ImeShortcut, FileShortcut, ClientFileShortcut, ShortcutCount
  };

  enum CapabilityId { Pointer, Clipboard, Screenshot, FileTransfer, Microphone, Sound, Lock, CapabilityCount };
  struct Capability
  {
    QLabel *mark = nullptr;
    QLabel *detail = nullptr;
    QLabel *name = nullptr;

    void show(bool available, const QString &text);
    void setVisible(bool visible)
    {
      for (auto *label : {mark, detail, name})
        label->setVisible(visible);
    }
  };

  QWidget *addPage(Page page, const QString &title, const QString &description);
  void buildDevices(QWidget *page);
  void buildFoundControllers(QVBoxLayout *layout);
  void startSearch();
  bool searchWanted() const;
  void updateSearch();
  void showFoundController(const deskskim::discovery::Controller &controller);
  void keepFoundControllers(const QStringList &identities);
  void refreshFoundControllers(bool started);
  void buildDeviceDetails(QVBoxLayout *layout);
  void arrangeCapabilities(bool self);
  void addDevice();
  void showDeviceOptions();
  void setPointerSpeed(const QString &device, double speed);
  bool applyPointerSpeeds();
  void setSoundStick(const QString &device);
  bool applySoundStick();
  void refreshSoundStick(const QString &name, const deskskim::WorkbenchDevice &device, bool windows);
  void rememberCoreSettings();
  void managePairedDevices();
  QList<std::pair<Fingerprint, QString>> pairedDevices() const;
  void copyAddress(QPushButton *source);
  void connectToAddress();
  bool selectNextScreen(int step);
  void removeScreen(const QString &name);
  void showDeviceEvents(const QString &device);
  void learnController(bool live, const QString &address);
  QVariantMap deviceSystems();
  QString lastChange(const QString &device, const QString &type) const;
  void applyTheme();
  void refreshBar();
  void arrangeWidth();
  void refreshConnection(bool connected, bool started);
  void buildController(QWidget *page);
  void buildAutomation(QWidget *page);
  void buildAudio(QWidget *page);
  void buildPreferences(QWidget *page);
  void buildScrolling(QWidget *page);
  void buildAdvanced(QWidget *page);
  void refreshSettings(bool host);
  void refreshAdvanced(bool host);
  void connectSettingSwitch(QCheckBox *control, const QString &key);
  void saveSettings();
  void buildShortcut(ShortcutId id, QFrame *card, const QString &title, const QString &description);
  void setRecording(ShortcutId id, bool recording);
  void recordShortcut(ShortcutId id, const QKeyEvent &event);
  QString saveShortcut(Action::Type type, const QKeyEvent *event);
  QString saveFileShortcut(const QKeySequence &shortcut);
  void useExternalLayout(bool enabled);
  void resetIdentity();
  void clearAllSettings();
  void buildPermissions(QWidget *page);
  void refreshPermissions(bool host);
  bool openExtensions();
  void restoreEncryption();
  void refreshReconnect(int devices);
  void buildServerSettings(QWidget *page);
  void buildDiagnostics(QWidget *page);
  void selectPage(Page page);
  bool coreSettingsChanged() const;
  void shareMicrophone();
  void rememberMicrophone(bool on);
  void restartCore();
  QString pairedController() const;
  void followRecovery();
  void lookForController();
  void useFoundAddress(const QString &address);
  void reachedController(const QString &fingerprint, const QString &address);
  void rememberController(const QString &fingerprint);

  void editRole();
  void updateAddress();
  void renderEvents();
  QList<std::pair<QDateTime, QString>> eventLines(bool redact) const;
  QString eventText() const;
  QString eventDescription(const QJsonObject &event, const QHash<QString, QString> &aliases, bool redact) const;
  void editShortcutRules();
  bool editShortcutRule(HotkeyList &rules, qsizetype hotkey, qsizetype action);
  void saveHotkeys(const HotkeyList &updated);
  QWidget *buildRoles();
  void previewDiagnostic();
  void moveScreen(int row, int column);
  bool saveLayoutDraft() const;
  void applyLayout();
  void refreshLayout(bool host);
  void refreshDevice();
  QString displayedLayoutDevice() const;
  void refreshShortcuts(bool host);
  void refreshLockScope(bool host);
  void refreshAudio(bool host);
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
  void installVirtualMicrophone();
  void selectAudioOutput(const QString &id);
#endif
  void buildReturnAudio(QVBoxLayout *layout);
  void refreshReturnAudio();
  bool returnedCanPlay() const;
  std::pair<QString, bool> returnedText() const;
  std::pair<QString, bool> returningText() const;
  void checkReturnAudio();
  void followReturnCheck();
  void stopReturnCheck();
  void restoreReturnState();
  void refreshInputSources();
  int receivedLevel() const;
  void showReceivedLevel();

  MainWindow &m_window;
  QVariantMap m_coreSettings;
  QVariantMap m_corePointerSpeeds;
  QString m_coreSoundStick;
  deskskim::WorkbenchState m_state;
  deskskim::WorkbenchState m_lastObserved;
  bool m_audioReceiving = false;
  bool m_pointerHere = false;
  QDeadlineTimer m_microphoneRequest;
  deskskim::discovery::Recovery *m_recovery = nullptr;
  static inline std::optional<deskskim::discovery::Finder::Setup> finderSetup; // only for tests
  deskskim::discovery::Finder *m_finder = nullptr; // for the list, only while it is on screen
  bool m_searchWanted = false;
  static bool returnCaptureSupported();
  static inline std::optional<bool> returnSupported; // only for tests
  static inline QString returnProgram;               // only for tests
  QPointer<QProcess> m_returnCheck;        // may wait for the user to answer the system
  QString m_returnOver;                    // how the sound of this connection ended before the check, if it did
  QString m_returnProblem;                 // what it found, a name from return_state.h
  struct FoundController
  {
    QString identity;
    QString address; // with the port when it is not the usual one
    QFrame *line = nullptr;
    FileNameLabel *name = nullptr;
    QLabel *details = nullptr;
    QPushButton *connect = nullptr;
  };
  QList<FoundController> m_found;
  std::function<void()> m_switchAddress; // starts or restarts the core
  QDeadlineTimer m_switching;            // while it does
  QTimer m_answered;                     // since the controller was reached without accepting a session
  bool m_chosenRefused = false;          // somebody unknown answers at the chosen address, the found one is next
  ComputerList m_layoutComputers;
  ComputerList m_savedComputers;
  bool m_layoutExternal = false;
  ComputerSetupModel *m_layoutModel = nullptr;
  ComputerSetupView *m_layoutGrid = nullptr;
  QTimer *m_applyLayoutTimer = nullptr;

  QStackedWidget *m_pages = nullptr;
  std::array<QPushButton *, PageCount> m_navigation{};
  struct ShortcutDisplay
  {
    QLabel *note = nullptr;
    QLabel *status = nullptr;
    QVBoxLayout *keys = nullptr;
    QLineEdit *recorder = nullptr;
    QPushButton *edit = nullptr;
    QString description;
    QList<QStringList> bindings;
    bool recording = false;
  };
  std::array<ShortcutDisplay, ShortcutCount> m_shortcuts{};
  QLabel *m_homeTitle = nullptr;
  QLabel *m_homeDescription = nullptr;
  QComboBox *m_pending = nullptr;
  QComboBox *m_network = nullptr;
  QSpinBox *m_port = nullptr;
  QSpinBox *m_clipboardLimit = nullptr;
  QCheckBox *m_useService = nullptr;
  QCheckBox *m_runCommands = nullptr;
  bool m_commandsOpen = false; // switched on, nothing typed yet
  QLineEdit *m_enterCommand = nullptr;
  QLineEdit *m_exitCommand = nullptr;
  QComboBox *m_protocol = nullptr;
  QCheckBox *m_externalLayout = nullptr;
  QPushButton *m_changeLayoutFile = nullptr;
  QPushButton *m_resetIdentity = nullptr;
  QPushButton *m_clearSettings = nullptr;
  QCheckBox *m_startInTray = nullptr;
  QCheckBox *m_launchAtLogin = nullptr;
  QCheckBox *m_startWithApp = nullptr;
  ChoiceButtons *m_closeBehavior = nullptr;
  QCheckBox *m_preventSleep = nullptr;
  QComboBox *m_language = nullptr;
  ChoiceButtons *m_appearance = nullptr;
  ChoiceButtons *m_edgeSwitch = nullptr;
  QSpinBox *m_switchDelay = nullptr;
  QSpinBox *m_switchDoubleTap = nullptr;
  QComboBox *m_screenLock = nullptr;
  QCheckBox *m_relativeMouse = nullptr;
  QCheckBox *m_invertScroll = nullptr;
  QCheckBox *m_smoothScrolling = nullptr;
  QComboBox *m_scrollSpeed = nullptr;
  QCheckBox *m_keyboardLayout = nullptr;
  QCheckBox *m_detailedLog = nullptr;
  QPushButton *m_settingsButton = nullptr;
  QWidget *m_settingsNavigation = nullptr;
  QLabel *m_settingsTitle = nullptr;
  Page m_lastSettings = Preferences;
  PeerPanel *m_files = nullptr;
  QHBoxLayout *m_homeHeader = nullptr;
  QCheckBox *m_toggleMic = nullptr;
  QLabel *m_microphoneDot = nullptr;
  LevelMeter *m_microphoneMeter = nullptr;
  QLabel *m_microphoneState = nullptr;
  QWidget *m_roles = nullptr;
  QWidget *m_shell = nullptr;
  std::array<QLabel *, 2> m_roleIcons{};
  QFrame *m_sender = nullptr;
  QFrame *m_receiver = nullptr;
  QCheckBox *m_shareMicrophone = nullptr;
  QFrame *m_returned = nullptr;  // on the controller: the sound of the other computers
  QLabel *m_returnedText = nullptr;
  QPushButton *m_allowReturned = nullptr;
  QFrame *m_returning = nullptr; // on a controlled computer: its own sound
  QCheckBox *m_returnAudio = nullptr;
  QFrame *m_soundStickLine = nullptr;
  QLabel *m_soundStickMark = nullptr;
  QLabel *m_soundStickText = nullptr;
  QCheckBox *m_soundStick = nullptr;
  QLabel *m_returningText = nullptr;
  QFrame *m_receiverApp = nullptr;
  QFrame *m_receiverCheck = nullptr;
  LevelMeter *m_receiverMeter = nullptr;
  QFrame *m_receiverVolume = nullptr;
  QSlider *m_volume = nullptr;
  QLabel *m_volumeValue = nullptr;
  QLabel *m_receiverState = nullptr;
  QPushButton *m_shortcutRules = nullptr;
  QTableWidget *m_eventsView = nullptr;
  QLabel *m_noEvents = nullptr;
  QWidget *m_eventFilter = nullptr;
  QLabel *m_eventFilterText = nullptr;
  QString m_eventDevice; // empty shows every device
  QList<std::pair<QDateTime, QString>> m_shownEvents;
  QDate m_shownEventDay;
  QList<QJsonObject> m_events;
  QStringList m_trustedIds;
  QString m_trustPath;
  QDateTime m_trustModified;
  QString m_lanAddress;
  QString m_clientState;
  QString m_eventProfile;
  QWidget *m_sidebar = nullptr;
  QList<QWidget *> m_wideOnly; // side bar parts that a narrow window leaves out
  std::optional<bool> m_narrow;
  QWidget *m_desk = nullptr;
  QBoxLayout *m_detailBody = nullptr;
  QWidget *m_detailSummary = nullptr;
  QWidget *m_detailRule = nullptr;
  QLabel *m_role = nullptr;
  QLabel *m_selfName = nullptr;
  QLabel *m_service = nullptr;
  QLabel *m_serviceDot = nullptr;
  QWidget *m_serviceRule = nullptr;
  QLabel *m_stateDot = nullptr;
#ifdef Q_OS_MACOS
  QWidget *m_accessibilityNotice = nullptr;
#endif
  QPushButton *m_toggle = nullptr;
  QFrame *m_hostPanel = nullptr;
  QFrame *m_clientPanel = nullptr;
  QPushButton *m_editLayout = nullptr;
  QPushButton *m_returnHome = nullptr;
  QLabel *m_focus = nullptr;
  QLabel *m_focusName = nullptr;
  QLabel *m_layoutState = nullptr;
  QFrame *m_pairingNotice = nullptr;
  QFrame *m_offlineNotice = nullptr;
  QLabel *m_offlineTitle = nullptr;
  QStringList m_dropped; // screens that went away while sharing kept running
  QWidget *m_connection = nullptr;
  QFrame *m_foundPanel = nullptr;
  QFrame *m_foundCard = nullptr;
  QFrame *m_noneFound = nullptr;
  QLabel *m_noneTitle = nullptr;
  QPushButton *m_searchAgain = nullptr;
  QFrame *m_reconnect = nullptr;
  QLabel *m_reconnectText = nullptr;
  QFrame *m_encryptionNotice = nullptr;
  QLabel *m_encryptionText = nullptr;
  QFrame *m_permissionNotice = nullptr;
  QCheckBox *m_shareClipboard = nullptr;
  QPushButton *m_shareImages = nullptr;
  QCheckBox *m_allowCapture = nullptr;
  QComboBox *m_receiveFiles = nullptr;
  QPushButton *m_receiveFolder = nullptr;
  QCheckBox *m_receiveLinks = nullptr;
  QCheckBox *m_encryptPhone = nullptr;
  QFrame *m_clientPermissions = nullptr;
  QCheckBox *m_allowLock = nullptr;
  QCheckBox *m_allowIme = nullptr;
  QCheckBox *m_allowVoice = nullptr;
  QLineEdit *m_address = nullptr;
  QLabel *m_addressNote = nullptr;
  QPushButton *m_changeAddress = nullptr;
  QLabel *m_permissionsTitle = nullptr;
  QString m_connectedHost; // its name once known, otherwise the address
  QString m_connectedSystem;
  QPointer<QDialog> m_addDialog;
  QLabel *m_filesBadge = nullptr;
  QLabel *m_deviceName = nullptr;
  QLabel *m_deviceSystem = nullptr;
  QLabel *m_deviceState = nullptr;
  QPushButton *m_sendFiles = nullptr;
  QPushButton *m_copyAddress = nullptr;
  QPushButton *m_deviceMenu = nullptr;
  QGridLayout *m_capabilityGrid = nullptr;
  QList<int> m_shownCapabilities;
  std::array<Capability, CapabilityCount> m_capabilities{};
  std::array<Capability, 5> m_permissions{};
  QFrame *m_lockScope = nullptr;
  QStringList m_lockNames;
  QList<QCheckBox *> m_lockSwitches;
  QCheckBox *m_capsLock = nullptr;
  QCheckBox *m_mouseShake = nullptr;
  QComboBox *m_audioSource = nullptr;
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
  QComboBox *m_audioOutput = nullptr;
  QLabel *m_audioOutputStatus = nullptr;
  QPushButton *m_installAudioOutput = nullptr;
  QString m_audioInstallStatus;
#endif
  QCheckBox *m_autoStart = nullptr;
  QCheckBox *m_uuYield = nullptr;
  QLabel *m_sessionStatus = nullptr;
};
