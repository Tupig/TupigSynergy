/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "server/Config.h"

#include "KeyMap.h"
#include "KeyTypes.h"
#include "OptionTypes.h"
#include "ProtocolTypes.h"
#include "SynergyException.h"
#include "base/IEventQueue.h"
#include "net/SocketException.h"
#include "server/Server.h"

#include <assert.h>
#include <cstdlib>
#include <istream>
#include <ostream>

using namespace synergy::string;

namespace synergy::server {
//
// Config
//

Config::Config(IEventQueue *events) : m_inputFilter(events), m_events(events)
{
  // 什么都不做
}

bool Config::addScreen(const std::string &name)
{
  // 别名不能已存在
  if (m_nameToCanonicalName.contains(name)) {
    return false;
  }

  // 加格子
  m_map.insert(std::make_pair(name, Cell()));

  // 加名字
  m_nameToCanonicalName.insert(std::make_pair(name, name));

  return true;
}

bool Config::renameScreen(const std::string &oldName, const std::string &newName)
{
  // 取规范名并找到格子
  std::string oldCanonical = getCanonicalName(oldName);
  CellMap::iterator index = m_map.find(oldCanonical);
  if (index == m_map.end()) {
    return false;
  }

  // 名字相同（忽略大小写）也接受，但要用新名字替换以保留大小写。
  // 否则的话，新名字必须不存在。
  if (!CaselessCmp::equal(oldName, newName) && m_nameToCanonicalName.contains(newName)) {
    return false;
  }

  // 更新格子
  Cell tmpCell = index->second;
  m_map.erase(index);
  m_map.insert(std::make_pair(newName, tmpCell));

  // 更新名字
  m_nameToCanonicalName.erase(oldCanonical);
  m_nameToCanonicalName.insert(std::make_pair(newName, newName));

  // 更新连接
  Name oldNameObj(this, oldName);
  for (index = m_map.begin(); index != m_map.end(); ++index) {
    index->second.rename(oldNameObj, newName);
  }

  // 更新别名指向的目标
  if (CaselessCmp::equal(oldName, oldCanonical)) {
    for (auto iter = m_nameToCanonicalName.begin(); iter != m_nameToCanonicalName.end(); ++iter) {
      if (CaselessCmp::equal(iter->second, oldCanonical)) {
        iter->second = newName;
      }
    }
  }

  return true;
}

void Config::removeScreen(const std::string &name)
{
  // get canonical name and find cell
  std::string canonical = getCanonicalName(name);
  CellMap::iterator index = m_map.find(canonical);
  if (index == m_map.end()) {
    return;
  }

  // 从映射里删掉
  m_map.erase(index);

  // 断开连接
  Name nameObj(this, name);
  for (index = m_map.begin(); index != m_map.end(); ++index) {
    index->second.remove(nameObj);
  }

  // 删掉别名（连同规范名）
  for (auto iter = m_nameToCanonicalName.begin(); iter != m_nameToCanonicalName.end();) {
    if (iter->second == canonical) {
      m_nameToCanonicalName.erase(iter++);
    } else {
      ++iter;
    }
  }
}

void Config::removeAllScreens()
{
  m_map.clear();
  m_nameToCanonicalName.clear();
}

bool Config::addAlias(const std::string &canonical, const std::string &alias)
{
  // alias name must not exist
  if (m_nameToCanonicalName.contains(alias)) {
    return false;
  }

  // 规范名必须是已知的
  const auto screen = m_map.find(canonical);
  if (screen == m_map.end()) {
    return false;
  }

  // 插入别名
  m_nameToCanonicalName.insert(std::make_pair(alias, screen->first));

  return true;
}

bool Config::removeAlias(const std::string &alias)
{
  // 不能是规范名
  if (m_map.contains(alias)) {
    return false;
  }

  // 找别名
  NameMap::iterator index = m_nameToCanonicalName.find(alias);
  if (index == m_nameToCanonicalName.end()) {
    return false;
  }

  // 删别名
  m_nameToCanonicalName.erase(index);

  return true;
}

bool Config::removeAliases(const std::string &canonical)
{
  // 必须是规范名
  const auto screen = m_map.find(canonical);
  if (screen == m_map.end()) {
    return false;
  }
  const auto &canonicalName = screen->first;

  // 找出并删掉匹配的别名
  for (auto index = m_nameToCanonicalName.begin(); index != m_nameToCanonicalName.end();) {
    if (index->second == canonicalName && index->first != canonicalName) {
      m_nameToCanonicalName.erase(index++);
    } else {
      ++index;
    }
  }

  return true;
}

void Config::removeAllAliases()
{
  // 把名字全清掉
  m_nameToCanonicalName.clear();

  // 把规范名加回去
  for (auto index = m_map.begin(); index != m_map.end(); ++index) {
    m_nameToCanonicalName.insert(std::make_pair(index->first, index->first));
  }
}

bool Config::connect(
    const std::string &srcName, Direction srcSide, float srcStart, float srcEnd, const std::string &dstName,
    float dstStart, float dstEnd
)
{
  assert(srcSide >= Direction::FirstDirection && srcSide <= Direction::LastDirection);

  // 找源格子
  CellMap::iterator index = m_map.find(getCanonicalName(srcName));
  if (index == m_map.end()) {
    return false;
  }

  // 加连接
  CellEdge srcEdge(srcSide, Interval(srcStart, srcEnd));
  CellEdge dstEdge(dstName, srcSide, Interval(dstStart, dstEnd));
  return index->second.add(srcEdge, dstEdge);
}

bool Config::disconnect(const std::string &srcName, Direction srcSide)
{
  assert(srcSide >= Direction::FirstDirection && srcSide <= Direction::LastDirection);

  // 找源格子
  CellMap::iterator index = m_map.find(srcName);
  if (index == m_map.end()) {
    return false;
  }

  // 断开这一边
  index->second.remove(srcSide);

  return true;
}

bool Config::disconnect(const std::string &srcName, Direction srcSide, float position)
{
  assert(srcSide >= Direction::FirstDirection && srcSide <= Direction::LastDirection);

  // 找源格子
  CellMap::iterator index = m_map.find(srcName);
  if (index == m_map.end()) {
    return false;
  }

  // 断开这一边
  index->second.remove(srcSide, position);

  return true;
}

void Config::setSynergyAddress(const NetworkAddress &addr)
{
  m_synergyAddress = addr;
}

bool Config::addOption(const std::string &name, OptionID option, OptionValue value)
{
  // 找选项
  ScreenOptions *options = nullptr;
  if (name.empty()) {
    options = &m_globalOptions;
  } else {
    CellMap::iterator index = m_map.find(name);
    if (index != m_map.end()) {
      options = &index->second.m_options;
    }
  }
  if (options == nullptr) {
    return false;
  }

  // 加选项
  options->insert(std::make_pair(option, value));
  return true;
}

bool Config::removeOption(const std::string &name, OptionID option)
{
  // 找选项
  ScreenOptions *options = nullptr;
  if (name.empty()) {
    options = &m_globalOptions;
  } else {
    CellMap::iterator index = m_map.find(name);
    if (index != m_map.end()) {
      options = &index->second.m_options;
    }
  }
  if (options == nullptr) {
    return false;
  }

  // 删选项
  options->erase(option);
  return true;
}

bool Config::removeOptions(const std::string &name)
{
  // 找选项
  ScreenOptions *options = nullptr;
  if (name.empty()) {
    options = &m_globalOptions;
  } else {
    CellMap::iterator index = m_map.find(name);
    if (index != m_map.end()) {
      options = &index->second.m_options;
    }
  }
  if (options == nullptr) {
    return false;
  }

  // 删全部选项
  options->clear();
  return true;
}

bool Config::isValidScreenName(const std::string &name) const
{
  // 和 GUI 接受的字符保持一致。
  // 外部名字不限长度，结尾带点的写法在老配置里依然合法。
  return !name.empty() && name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") ==
                              std::string::npos;
}

Config::const_iterator Config::begin() const
{
  return const_iterator(m_map.begin());
}

Config::const_iterator Config::end() const
{
  return const_iterator(m_map.end());
}

Config::all_const_iterator Config::beginAll() const
{
  return m_nameToCanonicalName.begin();
}

Config::all_const_iterator Config::endAll() const
{
  return m_nameToCanonicalName.end();
}

bool Config::isScreen(const std::string &name) const
{
  return m_nameToCanonicalName.contains(name);
}

bool Config::isCanonicalName(const std::string &name) const
{
  return (!name.empty() && CaselessCmp::equal(getCanonicalName(name), name));
}

std::string Config::getCanonicalName(const std::string &name) const
{
  NameMap::const_iterator index = m_nameToCanonicalName.find(name);
  if (index == m_nameToCanonicalName.end()) {
    return std::string();
  } else {
    return index->second;
  }
}

std::string Config::getNeighbor(const std::string &srcName, Direction srcSide, float position, float *positionOut) const
{
  assert(srcSide >= Direction::FirstDirection && srcSide <= Direction::LastDirection);

  // 找源格子
  CellMap::const_iterator index = m_map.find(getCanonicalName(srcName));
  if (index == m_map.end()) {
    return std::string();
  }

  // 找边
  const CellEdge *srcEdge;
  const CellEdge *dstEdge;
  if (!index->second.getLink(srcSide, position, srcEdge, dstEdge)) {
    // 没邻居
    return "";
  } else {
    // 算邻居上的对应位置
    if (positionOut != nullptr) {
      *positionOut = dstEdge->inverseTransform(srcEdge->transform(position));
    }

    // 返回邻居名字
    return getCanonicalName(dstEdge->getName());
  }
}

bool Config::hasNeighbor(const std::string &srcName, Direction srcSide) const
{
  return hasNeighbor(srcName, srcSide, 0.0f, 1.0f);
}

bool Config::hasNeighbor(const std::string &srcName, Direction srcSide, float start, float end) const
{
  assert(srcSide >= Direction::FirstDirection && srcSide <= Direction::LastDirection);

  // 找源格子
  CellMap::const_iterator index = m_map.find(getCanonicalName(srcName));
  if (index == m_map.end()) {
    return false;
  }

  return index->second.overlaps(CellEdge(srcSide, Interval(start, end)));
}

Config::link_const_iterator Config::beginNeighbor(const std::string &srcName) const
{
  CellMap::const_iterator index = m_map.find(getCanonicalName(srcName));
  assert(index != m_map.end());
  return index->second.begin();
}

Config::link_const_iterator Config::endNeighbor(const std::string &srcName) const
{
  CellMap::const_iterator index = m_map.find(getCanonicalName(srcName));
  assert(index != m_map.end());
  return index->second.end();
}

const NetworkAddress &Config::getSynergyAddress() const
{
  return m_synergyAddress;
}

const Config::ScreenOptions *Config::getOptions(const std::string &name) const
{
  // 找选项
  const ScreenOptions *options = nullptr;
  if (name.empty()) {
    options = &m_globalOptions;
  } else {
    CellMap::const_iterator index = m_map.find(name);
    if (index != m_map.end()) {
      options = &index->second.m_options;
    }
  }

  // 返回选项
  return options;
}

bool Config::hasLockToScreenAction() const
{
  return m_hasLockToScreenAction;
}

bool Config::operator==(const Config &x) const
{
  if (m_synergyAddress != x.m_synergyAddress) {
    return false;
  }
  if (m_map.size() != x.m_map.size()) {
    return false;
  }
  if (m_nameToCanonicalName.size() != x.m_nameToCanonicalName.size()) {
    return false;
  }

  // 比较全局选项
  if (m_globalOptions != x.m_globalOptions) {
    return false;
  }

  auto index2map = x.m_map.cbegin();
  for (auto const &index1 : m_map) {
    // 比较名字
    if (!CaselessCmp::equal(index1.first, index2map->first)) {
      return false;
    }

    // 比较格子
    if (index1.second != index2map->second) {
      return false;
    }
    ++index2map;
  }

  auto index2 = x.m_nameToCanonicalName.cbegin();
  for (auto const &index1 : m_nameToCanonicalName) {
    if (index2 == x.m_nameToCanonicalName.cend()) {
      return false; // 第二个已经到头
    }
    if (!CaselessCmp::equal(index1.first, index2->first) || !CaselessCmp::equal(index1.second, index2->second)) {
      return false;
    }
    ++index2;
  }

  // 比较输入过滤器
  if (m_inputFilter != x.m_inputFilter) {
    return false;
  }

  return true;
}

const char *Config::dirName(Direction dir)
{
  static const char *s_name[] = {"left", "right", "up", "down"};

  const auto index = static_cast<int>(dir) - static_cast<int>(Direction::FirstDirection);
  assert(index >= 0 && index < static_cast<int>(sizeof(s_name) / sizeof(s_name[0])));

  // 防御性检查：release 版没有 assert，坏的索引会读到表外
  if (index < 0 || index >= static_cast<int>(sizeof(s_name) / sizeof(s_name[0]))) {
    return "invalid";
  }

  return s_name[index];
}

InputFilter *Config::getInputFilter()
{
  return &m_inputFilter;
}

std::string Config::formatInterval(const Interval &x)
{
  if (x.first == 0.0f && x.second == 1.0f) {
    return "";
  }
  return synergy::string::sprintf("(%d,%d)", (int)(x.first * 100.0f + 0.5f), (int)(x.second * 100.0f + 0.5f));
}

} // namespace synergy::server
