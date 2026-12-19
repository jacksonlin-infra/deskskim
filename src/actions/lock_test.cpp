// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/LockAction.h"
#include "net/AudioAssociation.h"

#include <QtTest>

using namespace deskskim;

class LockActionTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void requestValidationAndDeduplication()
  {
    LockRequestReceiver peer;
    const LockMessage request{LockCode::Request, QUuid::createUuid(), 3000};
    const auto wire = encodeLockMessage(request);
    QCOMPARE(wire.size(), lockMessageBytes);
    QVERIFY(decodeLockMessage(wire) == request);
    QVERIFY(!decodeLockMessage(wire.chopped(2)));
    QVERIFY(!peer.accept({LockCode::Requested, request.request}, 1000));
    QVERIFY(peer.accept(request, 1000));
    QVERIFY(!peer.accept(request, 1001));
    QVERIFY(!peer.accept({LockCode::Request, QUuid::createUuid(), 1000}, 1000));
    QVERIFY(!peer.accept({LockCode::Request, QUuid::createUuid(), 10000}, 1000));

    const QByteArray input(32, 'x');
    QCOMPARE(lockAssociation(input).size(), 32);
    QVERIFY(lockAssociation(input) != input);
    QVERIFY(lockAssociation(input) != audioAssociation(AudioStream::Control, input));
  }

  void lockResultsAreScopedToThisRequestAndSession()
  {
    const auto mac = QUuid::createUuid();
    const auto omarchy = QUuid::createUuid();
    LockBatch batch({{"mac", mac, true, true}, {"omarchy", omarchy, true, true}, {"offline", {}, false, false},
                     {"legacy", {}, true, false}}, 2000);
    const auto id = batch.message().request;
    QVERIFY(!batch.report(mac, {LockCode::Locked, QUuid::createUuid()}, 2001));
    QVERIFY(!batch.report(QUuid::createUuid(), {LockCode::Locked, id}, 2001));
    QVERIFY(batch.report(mac, {LockCode::Requested, id}, 2002));
    QVERIFY(!batch.report(mac, {LockCode::Requested, id}, 2003));
    QVERIFY(batch.report(mac, {LockCode::Locked, id}, 2004));
    QVERIFY(!batch.report(mac, {LockCode::Failed, id}, 2005));
    QVERIFY(!batch.report(omarchy, {LockCode::Locked, id}, 5000));
    batch.reportLocal(LockCode::Requested);
    const auto report = batch.results(5000);
    QCOMPARE(report.value("local").toString(), QString("requested"));
    const auto devices = report.value("devices").toObject();
    QCOMPARE(devices.value("mac").toString(), QString("locked"));
    QCOMPARE(devices.value("omarchy").toString(), QString("unconfirmed"));
    QCOMPARE(devices.value("offline").toString(), QString("offline"));
    QCOMPARE(devices.value("legacy").toString(), QString("unavailable"));
  }
};

QTEST_GUILESS_MAIN(LockActionTests)
#include "lock_test.moc"
