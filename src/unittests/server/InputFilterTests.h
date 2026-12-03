/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "arch/Arch.h"
#include "base/Log.h"

#include <QTest>

class InputFilterTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();

  void ruleWithoutConditionNeverMatches();
  void conditionMatchesOnlyItsEventType();
  void activateAndDeactivateActionsRunInOrder();
  void addFilterRuleRegistersRule();
  void realConditionsMatchOnlyExpectedInputs();
  void switchAndLockActionsDeliverTheirParameters();
  void mouseActionsDeliverModifiersBeforeTheButton();

private:
  Arch m_arch;
  Log m_log;
};
