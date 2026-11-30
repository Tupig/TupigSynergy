/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2014 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ServerConfigTests.h"

#include "server/Config.h"

class OnlySystemFilter : public InputFilter::Condition
{
public:
  Condition *clone() const override
  {
    return new OnlySystemFilter();
  }
  std::string format() const override
  {
    return "";
  }

  InputFilter::FilterStatus match(const Event &ev) override
  {
    return ev.getType() == EventTypes::System ? InputFilter::FilterStatus::Activate
                                              : InputFilter::FilterStatus::NoMatch;
  }
};

using namespace synergy::server;

void ServerConfigTests::equalityCheck()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(a != b);

  QVERIFY(b.addScreen("screenB"));
  QVERIFY(a != b);

  QVERIFY(a.addScreen("screenB"));
  QVERIFY(a.addScreen("screenC"));
  QVERIFY(a.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(a.connect("screenB", Direction::Left, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(b.addScreen("screenC"));
  QVERIFY(b.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(b.connect("screenB", Direction::Left, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(a.addOption("screenA", kOptionClipboardSharing, 1));
  QVERIFY(b.addOption("screenA", kOptionClipboardSharing, 1));
  QVERIFY(a.addOption(std::string(), kOptionClipboardSharing, 1));
  QVERIFY(b.addOption(std::string(), kOptionClipboardSharing, 1));

  a.getInputFilter()->addFilterRule(InputFilter::Rule{new OnlySystemFilter()});
  b.getInputFilter()->addFilterRule(InputFilter::Rule{new OnlySystemFilter()});
  QVERIFY(a.addAlias("screenA", "aliasA"));
  QVERIFY(b.addAlias("screenA", "aliasA"));
  /* TODO Fix linking to the proper libs
  NetworkAddress addr1("localhost", 8080);
  addr1.resolve();
  NetworkAddress addr2("localhost", 8080);
  addr2.resolve();
  a.setSynergyAddress(addr1);
  b.setSynergyAddress(addr2);
  */
  QVERIFY(a == b);
}

void ServerConfigTests::equalityCheck_diff_options()
{
  Config a(nullptr);
  Config b(nullptr);

  QVERIFY(a.addScreen("screenA"));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(a.addOption("screenA", kOptionClipboardSharing, 0));
  QVERIFY(b.addOption("screenA", kOptionClipboardSharing, 1));
  QVERIFY(a != b);
}

void ServerConfigTests::equalityCheck_diff_alias()
{
  Config a(nullptr);
  Config b(nullptr);

  QVERIFY(a.addScreen("screenA"));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(b.addAlias("screenA", "aliasA"));
  QVERIFY(a != b);

  QVERIFY(a.addAlias("screenA", "aliasA"));
  QVERIFY(b.addAlias("screenA", "aliasB"));
  QVERIFY(a != b);
}

void ServerConfigTests::equalityCheck_diff_filters()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(b.addScreen("screenA"));

  a.getInputFilter()->addFilterRule(InputFilter::Rule{new OnlySystemFilter()});
  QVERIFY(a != b);
}

// TODO FIX
/*
void ServerConfigTests::equalityCheck_diff_address()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(b.addScreen("screenA"));
  a.setSynergyAddress(NetworkAddress(8000));
  b.setSynergyAddress(NetworkAddress(9000));
  QVERIFY(a != b);
}
*/

void ServerConfigTests::equalityCheck_diff_neighbours1()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(a.addScreen("screenB"));
  QVERIFY(a.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(b.addScreen("screenB"));
  QVERIFY(a != b);
  QVERIFY(b != a);
}

void ServerConfigTests::equalityCheck_diff_neighbours2()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(a.addScreen("screenB"));
  QVERIFY(a.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(b.addScreen("screenB"));
  QVERIFY(b.connect("screenA", Direction::Bottom, 0.0f, 0.25f, "screenB", 0.25f, 1.0f));
  QVERIFY(a != b);
}

void ServerConfigTests::equalityCheck_diff_neighbours3()
{
  Config a(nullptr);
  Config b(nullptr);
  QVERIFY(a.addScreen("screenA"));
  QVERIFY(a.addScreen("screenB"));
  QVERIFY(a.addScreen("screenC"));
  QVERIFY(a.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenB", 0.5f, 1.0f));
  QVERIFY(b.addScreen("screenA"));
  QVERIFY(b.addScreen("screenB"));
  QVERIFY(b.addScreen("screenC"));
  QVERIFY(b.connect("screenA", Direction::Bottom, 0.0f, 0.5f, "screenC", 0.5f, 1.0f));
  QVERIFY(a != b);
}

void ServerConfigTests::canonicalRenameUpdatesAliasesAndLinks()
{
  Config config(nullptr);
  QVERIFY(config.addScreen("Primary"));
  QVERIFY(config.addScreen("Secondary"));
  QVERIFY(config.addAlias("Primary", "primary-alias"));
  QVERIFY(config.connect("Secondary", Direction::Right, 0.0f, 1.0f, "primary-alias", 0.0f, 1.0f));
  QVERIFY(config.renameScreen("PRIMARY", "Renamed"));
  QVERIFY(config.addAlias("Renamed", "renamed-alias"));
  QVERIFY(config.renameScreen("renamed", "RENAMED"));

  QCOMPARE(config.getCanonicalName("primary-alias"), std::string("RENAMED"));
  QCOMPARE(config.getNeighbor("Secondary", Direction::Right, 0.5f, nullptr), std::string("RENAMED"));
  QVERIFY(config.removeAlias("primary-alias"));
  QVERIFY(!config.removeAlias("primary-alias"));
  QVERIFY(config.renameScreen("RENAMED", "Final"));
  QCOMPARE(config.getNeighbor("Secondary", Direction::Right, 0.5f, nullptr), std::string("Final"));
}

void ServerConfigTests::aliasesAndLinksCanBeRemovedByAlias()
{
  Config config(nullptr);
  QVERIFY(config.addScreen("A"));
  QVERIFY(config.addScreen("B"));
  QVERIFY(config.addScreen("C"));
  QVERIFY(config.addAlias("B", "b-one"));
  QVERIFY(config.addAlias("B", "b-two"));
  QVERIFY(!config.addAlias("A", "B"));
  QVERIFY(!config.addAlias("missing", "unknown"));
  QVERIFY(config.connect("A", Direction::Right, 0.0f, 0.5f, "b-one", 0.5f, 1.0f));
  QVERIFY(config.connect("A", Direction::Bottom, 0.0f, 0.5f, "C", 0.5f, 1.0f));
  config.removeScreen("b-two");
  QVERIFY(config.getOptions("B") == nullptr);
  QVERIFY(!config.removeAliases("B"));
  QVERIFY(!config.removeAlias("b-one"));
  config.removeScreen("b-one");
  QVERIFY(!config.hasNeighbor("A", Direction::Right));
  QCOMPARE(config.getNeighbor("A", Direction::Bottom, 0.25f, nullptr), std::string("C"));
}

void ServerConfigTests::optionsAndSegmentedDisconnectStayIsolated()
{
  Config config(nullptr);
  QVERIFY(config.addScreen("A"));
  QVERIFY(config.addScreen("B"));
  QVERIFY(config.addScreen("C"));
  QVERIFY(config.addOption("A", kOptionClipboardSharing, 1));
  QVERIFY(config.addOption(std::string(), kOptionClipboardSharing, 0));
  QVERIFY(config.addOption("B", kOptionClipboardSharing, 2));
  QCOMPARE(config.getOptions("A")->at(kOptionClipboardSharing), OptionValue(1));
  QCOMPARE(config.getOptions("B")->at(kOptionClipboardSharing), OptionValue(2));
  QCOMPARE(config.getOptions("")->at(kOptionClipboardSharing), OptionValue(0));
  QVERIFY(config.connect("A", Direction::Right, 0.0f, 0.5f, "B", 0.5f, 1.0f));
  QVERIFY(config.connect("A", Direction::Right, 0.5f, 1.0f, "C", 0.0f, 0.5f));
  QVERIFY(config.disconnect("A", Direction::Right, 0.25f));
  QCOMPARE(config.getNeighbor("A", Direction::Right, 0.25f, nullptr), std::string());
  QCOMPARE(config.getNeighbor("A", Direction::Right, 0.75f, nullptr), std::string("C"));
  QVERIFY(config.removeOption("A", kOptionClipboardSharing));
  QVERIFY(config.removeOptions("B"));
  QVERIFY(config.getOptions("A")->empty());
  QVERIFY(config.getOptions("B")->empty());
  QVERIFY(config.getOptions("")->at(kOptionClipboardSharing) == 0);
}

void ServerConfigTests::aliasCanonicalCaseRemoval()
{
  Config config(nullptr);
  QVERIFY(config.addScreen("Target"));
  QVERIFY(config.addAlias("TARGET", "alias"));
  config.removeScreen("Target");
  QVERIFY(!config.isScreen("alias"));
}

void ServerConfigTests::removeAliasesAcceptsCanonicalCase()
{
  Config config(nullptr);
  QVERIFY(config.addScreen("Target"));
  QVERIFY(config.addScreen("Other"));
  QVERIFY(config.addAlias("Target", "first"));
  QVERIFY(config.addAlias("Target", "second"));
  QVERIFY(config.addAlias("Other", "other-alias"));
  QVERIFY(config.removeAliases("TARGET"));
  QVERIFY(config.isScreen("Target"));
  QVERIFY(!config.isScreen("first"));
  QVERIFY(!config.isScreen("second"));
  QVERIFY(config.isScreen("other-alias"));
}

QTEST_MAIN(ServerConfigTests)
