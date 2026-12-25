// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "workbench.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

using namespace deskskim;

class WorkbenchTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void viewingAnotherDevicePreservesTheActualFocus()
  {
    WorkbenchState state;
    const QJsonArray rows{
        QJsonObject{{"name", "primary"}, {"primary", true}, {"input", true}},
        QJsonObject{{"name", "MacBook"}, {"input", true}, {"clipboard", false}, {"microphone", true},
                    {"sharesSound", true}, {"playingSound", true}},
        QJsonObject{{"name", "Omarchy"}, {"input", true}, {"clipboard", true}, {"microphone", false}, {"sharesSound", true}}};
    QVERIFY(state.update({{"version", 1}, {"devices", rows}, {"focus", "primary"}}));
    QVERIFY(state.select("Omarchy"));
    QVERIFY(state.update({{"version", 1}, {"devices", rows}, {"focus", "MacBook"}, {"microphoneMode", "follow"}}));
    QCOMPARE(state.selection(), QStringLiteral("Omarchy"));
    QCOMPARE(state.focus(), QStringLiteral("MacBook"));
    QVERIFY(state.devices()[1].input);
    QVERIFY(!state.devices()[1].clipboard);
    QVERIFY(state.devices()[1].microphone);
    QVERIFY(state.devices()[1].sharesSound && state.devices()[1].playingSound);
    QVERIFY(state.devices()[2].sharesSound && !state.devices()[2].playingSound);
    QVERIFY(!state.devices()[0].sharesSound);
    QVERIFY(state.devices()[2].input);
    QVERIFY(!state.devices()[2].microphone);
  }

  void previewExcludesRawNamesAndRejectsUnrecognizedStatuses()
  {
    WorkbenchState state;
    const QJsonArray rows{QJsonObject{{"name", "workstation 192.0.2.5"}, {"input", true}, {"address", "2001:db8::5"},
                                    {"lockState", "fingerprint ABC123"}, {"debug", "clipboard secret"}}};
    QVERIFY(state.update({{"version", 1}, {"devices", rows}, {"focus", "workstation 192.0.2.5"},
                          {"microphoneMode", "/Users/example/private"}}));
    QCOMPARE(state.devices().front().lockState, QStringLiteral("unknown"));
    QCOMPARE(state.devices().front().address, QStringLiteral("2001:db8::5"));
    const auto output = QJsonDocument(state.diagnosticSummary()).toJson();
    for (const auto *value : {"workstation", "192.0.2.5", "2001:db8::5", "ABC123", "clipboard secret", "/Users/example"}) {
      QVERIFY2(!output.contains(value), output.constData());
    }
    QVERIFY(output.contains("unknown"));
    QVERIFY(output.contains("unavailable"));
    QVERIFY(!state.update({{"version", 2}, {"devices", rows}}));
    QCOMPARE(state.devices().size(), 1);
  }
};

QTEST_GUILESS_MAIN(WorkbenchTests)
#include "workbench_test.moc"
