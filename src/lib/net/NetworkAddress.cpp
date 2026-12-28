/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "net/NetworkAddress.h"

#include "arch/Arch.h"
#include "arch/ArchException.h"
#include "net/SocketException.h"

#include <algorithm>
#include <charconv>
#include <string_view>

//
// NetworkAddress
//

// 名称重新解析功能改编自 Brent Priddy 的补丁。

namespace {
int parsePort(const std::string &endpoint, size_t offset, int fallback)
{
  const std::string_view suffix = std::string_view(endpoint).substr(offset);
  int port = 0;
  const auto *end = suffix.data() + suffix.size();
  const auto parsed = std::from_chars(suffix.data(), end, port);
  if (parsed.ec != std::errc{} || parsed.ptr != end || suffix.front() == '-')
    throw SocketAddressException(SocketAddressException::SocketError::BadPort, endpoint, fallback);
  return port;
}
} // namespace

NetworkAddress::NetworkAddress(int port) : m_port(port)
{
  checkPort();
  m_address = ARCH->newAnyAddr(IArchNetwork::AddressFamily::INet);
  ARCH->setAddrPort(m_address, m_port);
}

NetworkAddress::NetworkAddress(const NetworkAddress &addr) : m_hostname(addr.m_hostname), m_port(addr.m_port)
{
  *this = addr;
}

NetworkAddress::NetworkAddress(const std::string &hostname, int port) : m_hostname(hostname), m_port(port)
{
  // 根据冒号数量判断互联网协议版本
  auto isColon = [](char c) { return c == ':'; };

  if (auto colonCount = std::count_if(m_hostname.begin(), m_hostname.end(), isColon); colonCount == 1) {
    // 带端口的 ipv4 地址
    auto hostIt = m_hostname.find(':');
    m_port = parsePort(m_hostname, hostIt + 1, m_port);
    m_hostname.resize(hostIt);
  } else if (colonCount > 1) {
    // ipv6 地址
    if (m_hostname[0] == '[') {
      // 带端口的 ipv6 地址
      constexpr std::string_view portDelimiter = "]:";
      auto hostIt = m_hostname.find(portDelimiter);

      // 带端口的 ipv6 地址格式错误
      if (hostIt == std::string::npos) {
        throw SocketAddressException(SocketAddressException::SocketError::Unknown, m_hostname, m_port);
      }

      m_port = parsePort(m_hostname, hostIt + portDelimiter.size(), m_port);
      m_hostname = m_hostname.substr(1, hostIt - 1);
    }

    // 确保 ipv6 链路本地地址以作用域 ID 结尾
    if (m_hostname.rfind("fe80:", 0) == 0 && m_hostname.find('%') == std::string::npos) {
      throw SocketAddressException(SocketAddressException::SocketError::Unknown, m_hostname, m_port);
    }
  }

  // 检查端口号
  checkPort();
}

NetworkAddress::~NetworkAddress()
{
  if (m_address != nullptr) {
    ARCH->closeAddr(m_address);
    m_address = nullptr;
  }
}

NetworkAddress &NetworkAddress::operator=(const NetworkAddress &addr)
{
  if (this == &addr)
    return *this;

  if (m_address != nullptr) {
    ARCH->closeAddr(m_address);
    m_address = nullptr;
  }

  ArchNetAddress newAddr = nullptr;
  if (addr.m_address != nullptr) {
    newAddr = ARCH->copyAddr(addr.m_address);
  }
  m_address = newAddr;

  m_hostname = addr.m_hostname;
  m_port = addr.m_port;
  return *this;
}

size_t NetworkAddress::resolve(size_t index)
{
  size_t resolvedAddressesCount = 0;
  // 丢弃之前的地址
  if (m_address != nullptr) {
    ARCH->closeAddr(m_address);
    m_address = nullptr;
  }

  try {
    if (m_hostname.empty()) {
      m_address = ARCH->newAnyAddr(IArchNetwork::AddressFamily::INet);
      resolvedAddressesCount = 1;
    } else {
      std::vector<ArchNetAddress> ipAddresses;
      {
        auto addresses = ARCH->nameToAddr(m_hostname);
        for (auto address : addresses) {
          if (ARCH->getAddrFamily(address) != IArchNetwork::AddressFamily::Unknown) {
            ipAddresses.emplace_back(address);
          } else {
            ARCH->closeAddr(address);
          }
        }
      }

      resolvedAddressesCount = ipAddresses.size();
      if (resolvedAddressesCount <= 0) {
        throw ArchNetworkNameUnknownException("Hostname lookup failed");
      }
      if (index < resolvedAddressesCount - 1) {
        m_address = ipAddresses[index];
      } else {
        m_address = ipAddresses[resolvedAddressesCount - 1];
      }

      for (auto address : ipAddresses) {
        if (m_address != address) {
          ARCH->closeAddr(address);
        }
      }
    }
  } catch (ArchNetworkNameUnknownException &) {
    throw SocketAddressException(SocketAddressException::SocketError::NotFound, m_hostname, m_port);
  } catch (ArchNetworkNameNoAddressException &) {
    throw SocketAddressException(SocketAddressException::SocketError::NoAddress, m_hostname, m_port);
  } catch (ArchNetworkNameUnsupportedException &) {
    throw SocketAddressException(SocketAddressException::SocketError::Unsupported, m_hostname, m_port);
  } catch (ArchNetworkNameException &) {
    throw SocketAddressException(SocketAddressException::SocketError::Unknown, m_hostname, m_port);
  }

  // 设置地址中的端口
  ARCH->setAddrPort(m_address, m_port);

  return resolvedAddressesCount;
}

bool NetworkAddress::operator==(const NetworkAddress &addr) const
{
  return m_address == addr.m_address ||
         (m_address != nullptr && addr.m_address != nullptr && ARCH->isEqualAddr(m_address, addr.m_address));
}

bool NetworkAddress::isValid() const
{
  return (m_address != nullptr);
}

const ArchNetAddress &NetworkAddress::getAddress() const
{
  return m_address;
}

int NetworkAddress::getPort() const
{
  return m_port;
}

std::string NetworkAddress::getHostname() const
{
  return m_hostname;
}

void NetworkAddress::checkPort() const
{
  // 检查端口号
  if (m_port < 0 || m_port > 65535) {
    throw SocketAddressException(SocketAddressException::SocketError::BadPort, m_hostname, m_port);
  }
}
