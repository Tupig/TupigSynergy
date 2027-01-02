/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2015 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QString>

void requestOSXNotificationPermission();
bool isOSXDevelopmentBuild();
bool showOSXNotification(const QString &title, const QString &body);
bool isOSXInterfaceStyleDark();
void forceAppActive();
void macOSNativeHide();

// Automatic startup checks trust silently. Manual Start can request the system prompt.
bool checkOSXAccessibilityPermission(bool prompt);

// The signing identity of this app, as macOS records permissions against it.
//
// Returns an empty string when the identity cannot be read. The TeamIdentifier
// is what the system's permission database matches, so logging it is what makes
// "the permission prompt appeared again" diagnosable: a changed TeamIdentifier
// means the system no longer recognises the earlier grant.
QString osxSigningIdentity();
