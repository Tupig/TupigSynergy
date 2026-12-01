/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/Arch.h"
#include "base/Log.h"
#include <QPoint>
#include <QTest>

class ServerTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  void warnsOnlyForUnexpectedScreenShutdownState_data();
  void warnsOnlyForUnexpectedScreenShutdownState();
  void motionInsideScreenDoesNotSwitch();
  void crossingConnectedEdgeEntersSecondary_data();
  void crossingConnectedEdgeEntersSecondary();
  void requiresTwoEdgeTapsWithAnInwardRetreat_data();
  void requiresTwoEdgeTapsWithAnInwardRetreat();
  void lockedCornersAndScreenOverrides_data();
  void lockedCornersAndScreenOverrides();
  void crossingMissingNeighborDoesNotSwitch();
  void delayedEdgeSwitchHonorsModifiersAndTimer_data();
  void delayedEdgeSwitchHonorsModifiersAndTimer();
  void crossingOfflineCycleDoesNotSwitch();
  void crossingOfflineCycleCanExitAtDifferentPosition();
  void deniedLeaveDoesNotEnterSecondary();
  void pressedMousePreventsEdgeSwitch();
  void explicitSwitchReturnsToPrimary();
  void unknownTargetDoesNotSwitch();
  void switchesDirectionAndTogglesActiveScreen();
  void toggleWithNoSecondaryKeepsPrimary();
  void cursorLockPreventsCrossingUntilUnlocked();
  void routesRepeatButtonsAndWheelToActiveScreen();
  void secondaryMotionClampsAndReturnsToPrimary();
  void lockedSecondaryMotionUsesRelativePackets();
  void secondaryMotionScaling_data();
  void secondaryMotionScaling();
  void routesKeyEventsWithBroadcast_data();
  void routesKeyEventsWithBroadcast();
  void configurationWithoutPrimaryIsRejected();
  void clipboardSharingPolicy_data();
  void clipboardSharingPolicy();
  void forwardsOnlyCurrentClipboardChangesWithinLimit();
  void loopbackClientSwitchesAndReconnects_data();
  void loopbackClientSwitchesAndReconnects();
  void loopbackClientListenerCapsPendingConnections();
  void SwitchToScreenInfo_alloc_screen();
  void KeyboardBroadcastInfo_alloc_stateAndSceens();

private:
  Arch m_arch;
  Log m_log;
};
