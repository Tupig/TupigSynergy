/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "UpdateCheckerTests.h"

#include "TestHttpServer.h"
#include "gui/update/UpdateChecker.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QTranslator>

#include <memory>

using synergy::gui::update::UpdateChecker;
using synergy::gui::update::UpdateInfo;

namespace {

const auto kDigest = QStringLiteral("sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
const auto kReleaseUrl = QStringLiteral("https://github.com/Tupig/TupigSynergy/releases/tag/v1.2.4");

QByteArray releaseJson(
    const QString &tag, const QString &assetName, const QString &assetUrl, const QString &digest,
    const QString &releaseUrl = kReleaseUrl, bool prerelease = false
)
{
  QJsonObject asset{
      {QStringLiteral("name"), assetName},
      {QStringLiteral("browser_download_url"), assetUrl},
      {QStringLiteral("size"), 1024},
  };
  if (!digest.isEmpty()) {
    asset.insert(QStringLiteral("digest"), digest);
  }

  const QJsonObject root{
      {QStringLiteral("tag_name"), tag},
      {QStringLiteral("html_url"), releaseUrl},
      {QStringLiteral("body"), QStringLiteral("release notes")},
      {QStringLiteral("draft"), false},
      {QStringLiteral("prerelease"), prerelease},
      {QStringLiteral("assets"), QJsonArray{asset}},
  };
  return QJsonDocument(root).toJson();
}

QString downloadUrl(const QString &name)
{
  return QStringLiteral("https://github.com/Tupig/TupigSynergy/releases/download/v1.2.4/%1").arg(name);
}

} // namespace

void UpdateCheckerTests::newerVersionEmitsUpdate()
{
  TestHttpServer server;
  server.setJson(releaseJson(
      QStringLiteral("v1.2.4"), QStringLiteral("synergy_1.2.4_windows_x64.msi"),
      downloadUrl(QStringLiteral("synergy_1.2.4_windows_x64.msi")), kDigest
  ));

  UpdateChecker checker;
  checker.setApiUrl(server.url(QStringLiteral("/releases/latest")));
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(available.count(), 1, 5000);

  const auto info = available.first().first().value<UpdateInfo>();
  QCOMPARE(info.version, QStringLiteral("1.2.4"));
  QCOMPARE(info.asset.name, QStringLiteral("synergy_1.2.4_windows_x64.msi"));
  QCOMPARE(info.asset.sha256, kDigest.mid(7));
}

void UpdateCheckerTests::sameVersionEmitsNoUpdate()
{
  TestHttpServer server;
  server.setJson(releaseJson(
      QStringLiteral("v1.2.3"), QStringLiteral("synergy_1.2.3_windows_x64.msi"),
      downloadUrl(QStringLiteral("synergy_1.2.3_windows_x64.msi")), kDigest
  ));

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy noUpdate(&checker, &UpdateChecker::noUpdate);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(noUpdate.count(), 1, 5000);
}

void UpdateCheckerTests::missingDigestFails()
{
  TestHttpServer server;
  server.setJson(releaseJson(
      QStringLiteral("v1.2.4"), QStringLiteral("synergy_1.2.4_windows_x64.msi"),
      downloadUrl(QStringLiteral("synergy_1.2.4_windows_x64.msi")), QString()
  ));

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy failed(&checker, &UpdateChecker::failed);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
}

void UpdateCheckerTests::nonGithubAssetFails()
{
  TestHttpServer server;
  server.setJson(releaseJson(
      QStringLiteral("v1.2.4"), QStringLiteral("synergy_1.2.4_windows_x64.msi"),
      QStringLiteral("https://example.com/synergy_1.2.4_windows_x64.msi"), kDigest
  ));

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy failed(&checker, &UpdateChecker::failed);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
}

void UpdateCheckerTests::malformedJsonFails()
{
  TestHttpServer server;
  server.setJson(QByteArrayLiteral("{not json"));

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));

  QSignalSpy failed(&checker, &UpdateChecker::failed);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
}

void UpdateCheckerTests::refusalsOfferOfficialReleases_data()
{
  QTest::addColumn<int>("status");
  QTest::addColumn<QByteArray>("headers");
  QTest::addColumn<bool>("limited");
  QTest::newRow("forbidden") << 403 << QByteArray() << false;
  QTest::newRow("quota-exhausted") << 403 << QByteArray("X-RateLimit-Remaining: 0\r\n") << true;
  QTest::newRow("retry-after") << 403 << QByteArray("Retry-After: 60\r\n") << true;
  QTest::newRow("too-many-requests") << 429 << QByteArray() << true;
}

void UpdateCheckerTests::refusalsOfferOfficialReleases()
{
  QFETCH(int, status);
  QFETCH(QByteArray, headers);
  QFETCH(bool, limited);
  TestHttpServer server;
  QVERIFY(server.isListening());
  server.setJson(QByteArrayLiteral("{\"message\":\"example gateway response\"}"), status);
  server.setExtraHeaders(headers);

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
  const QString reason = failed.first().first().toString();
  QVERIFY2(reason.contains(limited ? QStringLiteral("limited") : QStringLiteral("HTTP 403")), qPrintable(reason));
  QVERIFY(!reason.contains(server.url().toString()));
  QCOMPARE(failed.first().size(), 2);
  QCOMPARE(failed.first().at(1).toBool(), false);
  QCOMPARE(available.count(), 0);
  QCOMPARE(server.ordinaryRequests(), 1);
}

void UpdateCheckerTests::reportsServiceUnavailableInChinese()
{
#ifdef UI_TEST_TRANSLATIONS_DIR
  QTranslator translator;
  QVERIFY(translator.load(QStringLiteral("synergy_zh_CN.qm"), QStringLiteral(UI_TEST_TRANSLATIONS_DIR)));
  QVERIFY(QCoreApplication::installTranslator(&translator));

  TestHttpServer server;
  QVERIFY(server.isListening());
  server.setJson(QByteArrayLiteral("{}"), 503);

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
  QCOMPARE(
      failed.first().first().toString(), QStringLiteral("无法连接 GitHub Releases：更新服务器返回错误（HTTP 503）。")
  );
  QVERIFY(failed.first().at(1).toBool());
#else
  QSKIP("Application translations are not built");
#endif
}

void UpdateCheckerTests::invalidReleaseMetadata_data()
{
  QTest::addColumn<QString>("tag");
  QTest::addColumn<QString>("releaseUrl");
  QTest::addColumn<QString>("suffix");
  QTest::addColumn<QString>("message");
  const auto suffix = QStringLiteral("_windows_x64.msi");
  QTest::newRow("bad-version") << QStringLiteral("latest") << kReleaseUrl << suffix
                               << QStringLiteral("not a semantic version");
  QTest::newRow("different-repository") << QStringLiteral("v1.2.4")
                                        << QStringLiteral("https://github.com/Tupig/Other/releases/tag/v1.2.4")
                                        << suffix << QStringLiteral("outside this repository");
  QTest::newRow("no-package") << QStringLiteral("v1.2.4") << kReleaseUrl << QStringLiteral("_mac_arm64.dmg")
                              << QStringLiteral("No release package");
}

void UpdateCheckerTests::invalidReleaseMetadata()
{
  QFETCH(QString, tag);
  QFETCH(QString, releaseUrl);
  QFETCH(QString, suffix);
  QFETCH(QString, message);
  const auto name = QStringLiteral("synergy_1.2.4_windows_x64.msi");
  TestHttpServer server;
  server.setJson(releaseJson(tag, name, downloadUrl(name), kDigest, releaseUrl));
  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({suffix});
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
  QVERIFY(failed.first().first().toString().contains(message));
  QCOMPARE(available.count(), 0);
}

void UpdateCheckerTests::truncatesLongReleaseNotes()
{
  const auto name = QStringLiteral("synergy_1.2.4_windows_x64.msi");
  auto json = QJsonDocument::fromJson(releaseJson(QStringLiteral("v1.2.4"), name, downloadUrl(name), kDigest)).object();
  const QString prefix(64 * 1024, QLatin1Char('a'));
  json.insert(QStringLiteral("body"), prefix + QStringLiteral("unmapped tail"));
  TestHttpServer server;
  server.setJson(QJsonDocument(json).toJson());
  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});
  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(available.count(), 1, 5000);
  const auto info = available.first().first().value<UpdateInfo>();
  QCOMPARE(info.notes, prefix + QStringLiteral("\n\n[release notes truncated]"));
}

void UpdateCheckerTests::supersedingCheckIgnoresCanceledReply()
{
  const auto name = QStringLiteral("synergy_1.2.4_windows_x64.msi");
  const auto package = releaseJson(QStringLiteral("v1.2.4"), name, downloadUrl(name), kDigest);
  TestHttpServer server;
  server.setOrdinaryResponses({{200, package, -1, 1, false, true}, {200, package}});
  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});
  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(server.ordinaryRequests(), 1, 5000);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(available.count(), 1, 5000);
  QCOMPARE(server.ordinaryRequests(), 2);
  QCOMPARE(failed.count(), 0);
}

void UpdateCheckerTests::destroyingCheckerDoesNotReportFailure()
{
  TestHttpServer server;
  server.setOrdinaryResponses({{200, QByteArrayLiteral("{}"), -1, 1, false, true}});
  auto checker = std::make_unique<UpdateChecker>();
  checker->setApiUrl(server.url());
  QSignalSpy failed(checker.get(), &UpdateChecker::failed);
  checker->checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(server.ordinaryRequests(), 1, 5000);
  checker.reset();
  QCOMPARE(failed.count(), 0);
}

void UpdateCheckerTests::refusesOversizedResponseBeforeReadingBody_data()
{
  QTest::addColumn<bool>("hasDeclaredLength");
  QTest::newRow("declared-length") << true;
  QTest::newRow("received-bytes") << false;
}

void UpdateCheckerTests::refusesOversizedResponseBeforeReadingBody()
{
  QFETCH(bool, hasDeclaredLength);
  constexpr int oversize = 4 * 1024 * 1024 + 1;
  TestHttpServer server;
  TestHttpServer::OrdinaryResponse response;
  response.stallAfterPrefix = true;
  if (hasDeclaredLength) {
    response.declaredLength = oversize;
  } else {
    response.omitContentLength = true;
    response.body = QByteArray(oversize, 'x');
  }
  server.setOrdinaryResponses({response});
  UpdateChecker checker;
  checker.setApiUrl(server.url());
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
  QVERIFY(failed.first().first().toString().contains(QStringLiteral("unexpectedly large")));
  QCoreApplication::processEvents();
  QCOMPARE(failed.count(), 1);
  QCOMPARE(available.count(), 0);
}

void UpdateCheckerTests::selectsPlatformAsset()
{
  TestHttpServer server;
  QJsonObject macAsset{
      {QStringLiteral("name"), QStringLiteral("synergy_1.2.4_mac_arm64.dmg")},
      {QStringLiteral("browser_download_url"), downloadUrl(QStringLiteral("synergy_1.2.4_mac_arm64.dmg"))},
      {QStringLiteral("size"), 2048},
      {QStringLiteral("digest"), kDigest},
      {QStringLiteral("id"), 123},
  };
  QJsonObject winAsset{
      {QStringLiteral("name"), QStringLiteral("synergy_1.2.4_windows_x64.msi")},
      {QStringLiteral("browser_download_url"), downloadUrl(QStringLiteral("synergy_1.2.4_windows_x64.msi"))},
      {QStringLiteral("size"), 1024},
      {QStringLiteral("digest"), kDigest},
      {QStringLiteral("id"), 456},
  };
  const QJsonObject root{
      {QStringLiteral("tag_name"), QStringLiteral("v1.2.4")},
      {QStringLiteral("html_url"), kReleaseUrl},
      {QStringLiteral("body"), QStringLiteral("notes")},
      {QStringLiteral("assets"), QJsonArray{macAsset, winAsset}},
  };
  server.setJson(QJsonDocument(root).toJson());

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy available(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(available.count(), 1, 5000);

  const auto info = available.first().first().value<UpdateInfo>();
  QCOMPARE(info.asset.name, QStringLiteral("synergy_1.2.4_windows_x64.msi"));
  QCOMPARE(info.asset.githubId, qint64(456));
}

void UpdateCheckerTests::rejectsMetadataRedirectOutsideApiOrigin()
{
  TestHttpServer initial;
  TestHttpServer unrelated;
  initial.setRedirect(unrelated.url());
  unrelated.setJson(releaseJson(
      QStringLiteral("v1.2.4"), QStringLiteral("synergy_1.2.4_windows_x64.msi"),
      downloadUrl(QStringLiteral("synergy_1.2.4_windows_x64.msi")), kDigest
  ));
  UpdateChecker checker;
  checker.setApiUrl(initial.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});
  QSignalSpy failed(&checker, &UpdateChecker::failed);
  QSignalSpy offered(&checker, &UpdateChecker::updateAvailable);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(failed.count() + offered.count(), 1, 5000);
  QCOMPARE(failed.count(), 1);
  QCOMPARE(unrelated.ordinaryRequests(), 0);
}

void UpdateCheckerTests::prereleaseIsIgnored()
{
  TestHttpServer server;
  server.setJson(releaseJson(
      QStringLiteral("v1.2.4"), QStringLiteral("synergy_1.2.4_windows_x64.msi"),
      downloadUrl(QStringLiteral("synergy_1.2.4_windows_x64.msi")), kDigest, kReleaseUrl, true
  ));

  UpdateChecker checker;
  checker.setApiUrl(server.url());
  checker.setCurrentVersion(QStringLiteral("1.2.3"));
  checker.setAssetSuffixes({QStringLiteral("_windows_x64.msi")});

  QSignalSpy noUpdate(&checker, &UpdateChecker::noUpdate);
  checker.checkForUpdates();
  QTRY_COMPARE_WITH_TIMEOUT(noUpdate.count(), 1, 5000);
}

QTEST_GUILESS_MAIN(UpdateCheckerTests)
