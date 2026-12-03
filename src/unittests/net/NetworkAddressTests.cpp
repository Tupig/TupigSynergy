/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "NetworkAddressTests.h"

#include "net/NetworkAddress.h"
#include "net/SocketException.h"

#include <functional>
#include <optional>
#include <string>

namespace {

//! Run a constructor that is expected to throw and report the error code.
std::optional<SocketAddressException::SocketError> capturedError(const std::function<void()> &call)
{
  try {
    call();
  } catch (const SocketAddressException &e) {
    return e.getError();
  }
  return std::nullopt;
}

//! Releases a native address even when a Qt assertion returns from the test.
class ScopedNativeAddress
{
public:
  ScopedNativeAddress(Arch &arch, ArchNetAddress address) : m_arch(arch), m_address(address)
  {
  }
  ~ScopedNativeAddress()
  {
    if (m_address != nullptr) {
      m_arch.closeAddr(m_address);
    }
  }

  ScopedNativeAddress(const ScopedNativeAddress &) = delete;
  ScopedNativeAddress &operator=(const ScopedNativeAddress &) = delete;

  ArchNetAddress get() const
  {
    return m_address;
  }

private:
  Arch &m_arch;
  ArchNetAddress m_address;
};

} // namespace

void NetworkAddressTests::initTestCase()
{
#ifdef Q_OS_WIN
  m_arch.init();
#endif
}

void NetworkAddressTests::parsesHostPortFromSingleColon()
{
  const NetworkAddress address("example.invalid:1234");
  QCOMPARE(address.getHostname(), std::string("example.invalid"));
  QCOMPARE(address.getPort(), 1234);
}

void NetworkAddressTests::parsesBracketedIpv6WithPort()
{
  const NetworkAddress address("[::1]:24800");
  QCOMPARE(address.getHostname(), std::string("::1"));
  QCOMPARE(address.getPort(), 24800);
}

void NetworkAddressTests::parsesUnbracketedLinkLocalWithScopeId()
{
  const NetworkAddress address("fe80::1%lo", 24800);
  QCOMPARE(address.getHostname(), std::string("fe80::1%lo"));
  QCOMPARE(address.getPort(), 24800);
}

void NetworkAddressTests::keepsHostnameWhenNoPortSuffix()
{
  const NetworkAddress address("example.invalid");
  QCOMPARE(address.getHostname(), std::string("example.invalid"));
  QCOMPARE(address.getPort(), 0);
}

void NetworkAddressTests::rejectsEmptyPortAfterColon()
{
  const auto error = capturedError([] { const NetworkAddress address("example.invalid:"); });
  QVERIFY(error.has_value());
  QCOMPARE(*error, SocketAddressException::SocketError::BadPort);
}

void NetworkAddressTests::rejectsNonNumericPort()
{
  const auto error = capturedError([] { const NetworkAddress address("example.invalid:abc"); });
  QVERIFY(error.has_value());
  QCOMPARE(*error, SocketAddressException::SocketError::BadPort);

  const auto ipv6Error = capturedError([] { const NetworkAddress address("[::1]:abc"); });
  QVERIFY(ipv6Error.has_value());
  QCOMPARE(*ipv6Error, SocketAddressException::SocketError::BadPort);
}

void NetworkAddressTests::rejectsPortOutOfRange()
{
  const auto negative = capturedError([] { const NetworkAddress address("example.invalid", -1); });
  QVERIFY(negative.has_value());
  QCOMPARE(*negative, SocketAddressException::SocketError::BadPort);

  const auto tooLarge = capturedError([] { const NetworkAddress address("example.invalid", 65536); });
  QVERIFY(tooLarge.has_value());
  QCOMPARE(*tooLarge, SocketAddressException::SocketError::BadPort);
}

void NetworkAddressTests::rejectsMalformedBracketedIpv6()
{
  const auto error = capturedError([] { const NetworkAddress address("[::1]"); });
  QVERIFY(error.has_value());
  QCOMPARE(*error, SocketAddressException::SocketError::Unknown);
}

void NetworkAddressTests::rejectsLinkLocalWithoutScopeId()
{
  const auto error = capturedError([] { const NetworkAddress address("fe80::1"); });
  QVERIFY(error.has_value());
  QCOMPARE(*error, SocketAddressException::SocketError::Unknown);
}

void NetworkAddressTests::unresolvedAddressIsInvalid()
{
  // the parser must not perform name resolution; an unresolved address has no
  // native address yet
  const NetworkAddress address("example.invalid:1234");
  QVERIFY(!address.isValid());
  QVERIFY(address.getAddress() == nullptr);
}

void NetworkAddressTests::rejectsPortSuffixWithExtraCharacters_data()
{
  QTest::addColumn<QString>("endpoint");
  QTest::newRow("hostname trailing characters") << QStringLiteral("example.invalid:24800oops");
  QTest::newRow("IPv6 trailing characters") << QStringLiteral("[::1]:24800oops");
  QTest::newRow("leading whitespace") << QStringLiteral("127.0.0.1: 24800");
  QTest::newRow("leading plus") << QStringLiteral("[::1]:+24800");
}

void NetworkAddressTests::rejectsPortSuffixWithExtraCharacters()
{
  QFETCH(QString, endpoint);
  const auto error = capturedError([&] { const NetworkAddress address(endpoint.toStdString()); });
  QVERIFY(error.has_value());
  QCOMPARE(*error, SocketAddressException::SocketError::BadPort);
}

void NetworkAddressTests::resolvedAddressSurvivesSelfAssignment()
{
  NetworkAddress address("127.0.0.1", 24800);
  QVERIFY(address.resolve() > 0);
  const NetworkAddress &same = address;
  address = same;
  QVERIFY(address.isValid());
  QCOMPARE(address.getPort(), 24800);
  QCOMPARE(address.getHostname(), std::string("127.0.0.1"));
}

void NetworkAddressTests::comparesResolvedAndUnresolvedAddresses()
{
  NetworkAddress resolved("127.0.0.1", 24800);
  const NetworkAddress unresolved("127.0.0.1", 24800);
  QVERIFY(resolved.resolve() > 0);
  QVERIFY(!(resolved == unresolved));
  QVERIFY(!(unresolved == resolved));

  NetworkAddress copy(resolved);
  QVERIFY(copy.isValid());
  QVERIFY(copy == resolved);
  NetworkAddress otherPort("127.0.0.1", 24801);
  QVERIFY(otherPort.resolve() > 0);
  QVERIFY(!(copy == otherPort));
  copy = unresolved;
  QVERIFY(!copy.isValid());
}

void NetworkAddressTests::resolvesNativeAddress_data()
{
  QTest::addColumn<QString>("hostname");
  QTest::addColumn<int>("family");
  using enum IArchNetwork::AddressFamily;
  QTest::newRow("IPv4") << QStringLiteral("127.0.0.1") << static_cast<int>(INet);
  QTest::newRow("IPv6") << QStringLiteral("::1") << static_cast<int>(INet6);
}

void NetworkAddressTests::resolvesNativeAddress()
{
  QFETCH(QString, hostname);
  QFETCH(int, family);
  NetworkAddress address(hostname.toStdString(), 65535);
  const auto expectedFamily = static_cast<IArchNetwork::AddressFamily>(family);
  QVERIFY(address.resolve() > 0);
  QCOMPARE(m_arch.getAddrFamily(address.getAddress()), expectedFamily);
  QCOMPARE(m_arch.getAddrPort(address.getAddress()), 65535);
  QCOMPARE(m_arch.addrToString(address.getAddress()), hostname.toStdString());
  QVERIFY(!m_arch.isAnyAddr(address.getAddress()));

  NetworkAddress copy(address);
  QVERIFY(copy.getAddress() != address.getAddress());
  QVERIFY(address.resolve(100) > 0);
  QVERIFY(copy == address);
  QCOMPARE(m_arch.getAddrPort(address.getAddress()), 65535);
}

void NetworkAddressTests::wildcardPortIsPreserved()
{
  const NetworkAddress wildcard(24800);
  QVERIFY(wildcard.isValid());
  QVERIFY(m_arch.isAnyAddr(wildcard.getAddress()));
  QCOMPARE(m_arch.getAddrPort(wildcard.getAddress()), 24800);

  NetworkAddress resolved("", 24800);
  QCOMPARE(resolved.resolve(), size_t{1});
  QVERIFY(resolved == wildcard);
}

void NetworkAddressTests::nativeWildcardAddress_data()
{
  QTest::addColumn<int>("family");
  QTest::addColumn<QString>("loopback");
  using enum IArchNetwork::AddressFamily;
  QTest::newRow("IPv4") << static_cast<int>(INet) << QStringLiteral("127.0.0.1");
  QTest::newRow("IPv6") << static_cast<int>(INet6) << QStringLiteral("::1");
}

void NetworkAddressTests::nativeWildcardAddress()
{
  QFETCH(int, family);
  QFETCH(QString, loopback);
  const auto expectedFamily = static_cast<IArchNetwork::AddressFamily>(family);
  constexpr int port = 24800;

  ScopedNativeAddress wildcard(m_arch, m_arch.newAnyAddr(expectedFamily));
  m_arch.setAddrPort(wildcard.get(), port);
  QCOMPARE(m_arch.getAddrFamily(wildcard.get()), expectedFamily);
  QCOMPARE(m_arch.getAddrPort(wildcard.get()), port);
  QVERIFY(m_arch.isAnyAddr(wildcard.get()));

  ScopedNativeAddress copy(m_arch, m_arch.copyAddr(wildcard.get()));
  QVERIFY(m_arch.isAnyAddr(copy.get()));
  QVERIFY(m_arch.isEqualAddr(copy.get(), wildcard.get()));

  NetworkAddress resolved(loopback.toStdString(), port);
  QVERIFY(resolved.resolve() > 0);
  QCOMPARE(m_arch.getAddrFamily(resolved.getAddress()), expectedFamily);
  QCOMPARE(m_arch.getAddrPort(resolved.getAddress()), port);
  QVERIFY(!m_arch.isAnyAddr(resolved.getAddress()));
}

void NetworkAddressTests::resolvesLoopbackAddressRepeatedly()
{
  constexpr int port = 24800;

  for (int attempt = 0; attempt != 20; ++attempt) {
    NetworkAddress address("127.0.0.1", port);
    QVERIFY(address.resolve() > 0);
    QCOMPARE(m_arch.getAddrPort(address.getAddress()), port);

    NetworkAddress copy(address);
    QVERIFY(copy.isValid());
    QVERIFY(copy == address);
    ScopedNativeAddress nativeCopy(m_arch, m_arch.copyAddr(address.getAddress()));
    QVERIFY(nativeCopy.get() != nullptr);
    QVERIFY(m_arch.isEqualAddr(nativeCopy.get(), address.getAddress()));
  }
}
QTEST_MAIN(NetworkAddressTests)
