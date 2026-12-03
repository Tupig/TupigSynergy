/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "arch/Arch.h"

#include <QTest>

class NetworkAddressTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  void parsesHostPortFromSingleColon();
  void parsesBracketedIpv6WithPort();
  void parsesUnbracketedLinkLocalWithScopeId();
  void keepsHostnameWhenNoPortSuffix();
  void rejectsEmptyPortAfterColon();
  void rejectsNonNumericPort();
  void rejectsPortOutOfRange();
  void rejectsMalformedBracketedIpv6();
  void rejectsLinkLocalWithoutScopeId();
  void unresolvedAddressIsInvalid();
  void rejectsPortSuffixWithExtraCharacters_data();
  void rejectsPortSuffixWithExtraCharacters();
  void resolvedAddressSurvivesSelfAssignment();
  void comparesResolvedAndUnresolvedAddresses();
  void resolvesNativeAddress_data();
  void resolvesNativeAddress();
  void wildcardPortIsPreserved();
  void nativeWildcardAddress_data();
  void nativeWildcardAddress();
  void resolvesLoopbackAddressRepeatedly();

private:
  Arch m_arch;
};
