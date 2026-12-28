/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "IPlatformScreen.h"
#include "OptionTypes.h"
#include "base/BaseException.h"
#include "base/String.h"
#include "net/NetworkAddress.h"
#include "server/InputFilter.h"

#include <iosfwd>
#include <map>
#include <set>

namespace synergy::server {
class Config;
class ConfigReadContext;
} // namespace synergy::server

class IEventQueue;

namespace std {
template <> struct iterator_traits<synergy::server::Config>
{
  using value_type = std::string;
  using difference_type = ptrdiff_t;
  using iterator_category = bidirectional_iterator_tag;
  using pointer = std::string *;
  using reference = std::string &;
};
} // namespace std

namespace synergy::server {

//! 服务端配置
/*!
这个类保存服务端的配置信息，包括屏幕及其别名的名字、
屏幕之间的连接，还有网络地址。

注意：屏幕名保留大小写，但比较时忽略大小写。
屏幕名和别名共享一个命名空间，不能重名。
*/
class Config
{
public:
  using ScreenOptions = std::map<OptionID, OptionValue>;
  using Interval = std::pair<float, float>;

  class CellEdge
  {
  public:
    CellEdge(Direction side, float position);
    CellEdge(Direction side, const Interval &);
    CellEdge(const std::string &name, Direction side, const Interval &);
    ~CellEdge() = default;

    Interval getInterval() const;
    void setName(const std::string_view &newName);
    std::string getName() const;
    Direction getSide() const;
    bool overlaps(const CellEdge &) const;
    bool isInside(float x) const;

    // 把位置变换到 [0,1]
    float transform(float x) const;

    // 把 [0,1] 变换回位置
    float inverseTransform(float x) const;

    // 比较边和区间起点
    bool operator<(const CellEdge &) const;

    // 比较边和区间
    bool operator==(const CellEdge &) const;

  private:
    void init(const std::string_view &name, Direction side, const Interval &);

  private:
    std::string m_name;
    Direction m_side;
    Interval m_interval;
  };

private:
  class Name
  {
  public:
    Name(Config *, const std::string &name);

    bool operator==(const std::string &name) const;

  private:
    Config *m_config;
    std::string m_name;
  };

  class Cell
  {
  private:
    using EdgeLinks = std::map<CellEdge, CellEdge>;

  public:
    using const_iterator = EdgeLinks::const_iterator;

    bool add(const CellEdge &src, const CellEdge &dst);
    void remove(Direction side);
    void remove(Direction side, float position);
    void remove(const Name &destinationName);
    void rename(const Name &oldName, const std::string &newName);

    bool hasEdge(const CellEdge &) const;
    bool overlaps(const CellEdge &) const;

    bool getLink(Direction side, float position, const CellEdge *&src, const CellEdge *&dst) const;

    bool operator==(const Cell &) const;

    const_iterator begin() const;
    const_iterator end() const;

  private:
    EdgeLinks m_neighbors;

  public:
    ScreenOptions m_options;
  };
  using CellMap = std::map<std::string, Cell, synergy::string::CaselessCmp>;
  using NameMap = std::map<std::string, std::string, synergy::string::CaselessCmp>;

public:
  using link_const_iterator = Cell::const_iterator;
  using internal_const_iterator = CellMap::const_iterator;
  using all_const_iterator = NameMap::const_iterator;
  class const_iterator : public std::iterator_traits<Config>
  {
  public:
    explicit const_iterator() = default;
    explicit const_iterator(const internal_const_iterator &i) : m_i(i)
    {
      // 什么都不做
    }
    const_iterator(const const_iterator &src) = default;
    ~const_iterator() = default;

    const_iterator &operator=(const const_iterator &i)
    {
      m_i = i.m_i;
      return *this;
    }
    std::string operator*() const
    {
      return m_i->first;
    }
    const std::string *operator->() const
    {
      return &(m_i->first);
    }
    const_iterator &operator++()
    {
      ++m_i;
      return *this;
    }
    const_iterator operator++(int)
    {
      return const_iterator(m_i++);
    }
    const_iterator &operator--()
    {
      --m_i;
      return *this;
    }
    const_iterator operator--(int)
    {
      return const_iterator(m_i--);
    }
    bool operator==(const const_iterator &i) const
    {
      return (m_i == i.m_i);
    }

  private:
    internal_const_iterator m_i;
  };

  explicit Config(IEventQueue *events);
  virtual ~Config() = default;

  //! @name 修改器
  //@{

  //! 添加屏幕
  /*!
  加一块屏幕，成功返回 true。同名屏幕或别名已存在则失败。
  */
  bool addScreen(const std::string &name);

  //! 重命名屏幕
  /*!
  重命名一块屏幕，所有引用都会更新。成功才返回 true。
  */
  bool renameScreen(const std::string &oldName, const std::string &newName);

  //! 删除屏幕
  /*!
  删掉一块屏幕，同时删掉它的别名，并断开所有指向它的连接。
  \c name 可以是别名。
  */
  void removeScreen(const std::string &name);

  //! 删除所有屏幕
  /*!
  把屏幕、别名和连接全部清掉。
  */
  void removeAllScreens();

  //! 添加别名
  /*!
  给屏幕名加一个别名。凡是用规范屏幕名的地方都能用别名
  （addScreen() 除外）。别名已存在或规范名未知返回 false，否则 true。
  */
  bool addAlias(const std::string &canonical, const std::string &alias);

  //! 删除别名
  /*!
  删掉一个屏幕别名。别名不存在或者它其实是规范名，返回 false，
  否则 true。
  */
  bool removeAlias(const std::string &alias);

  //! 删除某屏幕的全部别名
  /*!
  删掉一个规范屏幕名下的所有别名。规范名未知返回 false，否则 true。
  */
  bool removeAliases(const std::string &canonical);

  //! 删除所有别名
  /*!
  把别名全删掉，屏幕保留。
  */
  void removeAllAliases();

  //! 连接屏幕
  /*!
  在两块屏幕相对边的某两段之间建立单向连接。每段用一个区间描述，
  区间由两个数定义：起点和终点（终点是半开的）。数值从左/上到右/下
  取 0 到 1（含端点）。两块屏幕都连上服务端、且用户没锁屏时，
  用户就能从屏幕 \c srcName 的 \c srcSide 边上 [\c srcStart, \c srcEnd]
  这一段，跳到屏幕 \c dstName 对应边上 [\c dstStart, \c dstEnd] 那一段。
  \c srcName 未知返回 false。\c srcStart 必须小于等于 \c srcEnd，
  \c dstStart 必须小于等于 \c dstEnd，且四个数都得落在 [0,1] 内。
  */
  bool connect(
      const std::string &srcName, Direction srcSide, float srcStart, float srcEnd, const std::string &dstName,
      float dstStart, float dstEnd
  );

  //! 断开屏幕连接
  /*!
  删掉 connect() 在 \c srcSide 边上建的所有连接。
  \c srcName 未知返回 false。
  */
  bool disconnect(const std::string &srcName, Direction srcSide);

  //! 断开屏幕连接
  /*!
  删掉 connect() 在 \c srcSide 边上建的所有覆盖位置 \c position 的连接。
  \c srcName 未知返回 false。
  */
  bool disconnect(const std::string &srcName, Direction srcSide, float position);

  //! 设置服务端地址
  /*!
  设 Synergy 的监听地址。没有默认地址，要用这份配置跑服务端
  就必须调它。
  */
  void setSynergyAddress(const NetworkAddress &);

  //! 添加屏幕选项
  /*!
  给指定屏幕加一个选项及其值；已有同名选项就覆盖它的值。
  \c name 是已知屏幕才返回 true。
  */
  bool addOption(const std::string &name, OptionID option, OptionValue value);

  //! 删除屏幕选项
  /*!
  从指定屏幕删掉一个选项及其值；屏幕上没这个选项就什么都不做。
  \c name 是已知屏幕才返回 true。
  */
  bool removeOption(const std::string &name, OptionID option);

  //! 删除屏幕的全部选项
  /*!
  把指定屏幕的选项和值全删掉。\c name 是已知屏幕才返回 true。
  */
  bool removeOptions(const std::string &name);

  //! 取热键输入过滤器
  /*!
  返回热键输入过滤器，客户端可以用它改热键。
  */
  virtual InputFilter *getInputFilter();

  //@}
  //! @name 访问器
  //@{

  //! 检查屏幕名是否合法
  /*!
  \c name 是合法屏幕名才返回 true。
  */
  bool isValidScreenName(const std::string &name) const;

  //! 取开始（规范名）迭代器
  const_iterator begin() const;
  //! 取结束（规范名）迭代器
  const_iterator end() const;

  //! 取开始的屏幕名迭代器（含别名）
  all_const_iterator beginAll() const;
  //! 取结束的屏幕名迭代器（含别名）
  all_const_iterator endAll() const;

  //! 检查是否是屏幕名
  /*!
  \c name 是某块屏幕的名字才返回 true。
  */
  virtual bool isScreen(const std::string &name) const;

  //! 检查是否是规范屏幕名
  /*!
  \c name 是某块屏幕的规范名才返回 true。
  */
  bool isCanonicalName(const std::string &name) const;

  //! 取规范名
  /*!
  返回屏幕的规范名；名字未知返回空串。传进来的本来就是规范名
  就原样返回。
  */
  std::string getCanonicalName(const std::string &name) const;

  //! 取邻居
  /*!
  返回给定方向上、位置 \c position 处邻居（由 connect() 设置）的
  规范屏幕名。那个方向没有邻居返回空串；\c positionOut 不是
  \c nullptr 的话，把邻居上的对应位置存进去。
  */
  std::string getNeighbor(const std::string &, Direction, float position, float *positionOut) const;

  //! 检查有无邻居
  /*!
  屏幕在给定方向的边上任何位置有邻居就返回 \c true。
  */
  bool hasNeighbor(const std::string &, Direction) const;

  //! 检查有无邻居
  /*!
  屏幕在给定方向的边上、给定区间内有邻居就返回 \c true。
  */
  bool hasNeighbor(const std::string &, Direction, float start, float end) const;

  //! 取开始的邻居迭代器
  link_const_iterator beginNeighbor(const std::string &) const;
  //! 取结束的邻居迭代器
  link_const_iterator endNeighbor(const std::string &) const;

  //! 取服务端地址
  const NetworkAddress &getSynergyAddress() const;

  //! 取屏幕选项
  /*!
  返回指定屏幕已加的全部选项。屏幕未知返回 nullptr；
  没有选项返回空集合。
  */
  const ScreenOptions *getOptions(const std::string &name) const;

  //! 检查有无锁屏动作
  /*!
  配置里有锁屏动作就返回 \c true。这是为了向后兼容
  ScrollLock 锁屏的老用法。
  */
  bool hasLockToScreenAction() const;

  //! 比较配置
  bool operator==(const Config &) const;

  //! 读取配置
  /*!
  从上下文读配置。出错抛 ServerConfigReadException，上下文保持不变。
  */
  void read(ConfigReadContext &context);

  //! 读取配置
  /*!
  从流读配置。出错抛 ServerConfigReadException。
  */
  friend std::istream &operator>>(std::istream &, Config &);

  //! 写出配置
  /*!
  把配置写到流里。
  */
  friend std::ostream &operator<<(std::ostream &, const Config &);

  //! 取方向名
  /*!
  返回方向的名字（调试用）。
  */
  static const char *dirName(Direction);

  //! 把区间转成字符串
  /*!
  返回一个可解析的区间字符串。
  */
  static std::string formatInterval(const Interval &);
  //@}

private:
  void readSection(ConfigReadContext &);
  void readSectionOptions(ConfigReadContext &);
  void readSectionScreens(ConfigReadContext &);
  void readSectionLinks(ConfigReadContext &);
  void readSectionAliases(ConfigReadContext &);

  InputFilter::Condition *
  parseCondition(const ConfigReadContext &, const std::string &condition, const std::vector<std::string> &args);
  void parseAction(
      ConfigReadContext &, const std::string &action, const std::vector<std::string> &args, InputFilter::Rule &,
      bool activate
  );

  void parseScreens(const ConfigReadContext &, const std::string_view &, std::set<std::string> &screens) const;
  static const char *getOptionName(OptionID);
  static std::string getOptionValue(OptionID, OptionValue);

private:
  CellMap m_map;
  NameMap m_nameToCanonicalName;
  NetworkAddress m_synergyAddress;
  ScreenOptions m_globalOptions;
  InputFilter m_inputFilter;
  bool m_hasLockToScreenAction = false;
  IEventQueue *m_events;
};

//! 配置读取上下文
/*!
从流读配置时维护上下文（当前行号等）。
*/
class ConfigReadContext
{
public:
  using ArgList = std::vector<std::string>;

  explicit ConfigReadContext(std::istream &, int32_t firstLine = 1);
  ~ConfigReadContext() = default;

  bool readLine(std::string &);
  uint32_t getLineNumber() const;

  bool operator!() const;

  OptionValue parseBoolean(const std::string &) const;
  OptionValue parseInt(const std::string &) const;
  OptionValue parseModifierKey(const std::string &) const;
  OptionValue parseCorner(const std::string &) const;
  OptionValue parseCorners(const std::string &) const;
  OptionValue parseProtocol(const std::string &) const;
  Config::Interval parseInterval(const ArgList &args) const;
  void parseNameWithArgs(
      const std::string &type, const std::string &line, const std::string &delim, std::string::size_type &index,
      std::string &name, ArgList &args
  ) const;
  IPlatformScreen::KeyInfo *parseKeystroke(const std::string &keystroke) const;
  IPlatformScreen::KeyInfo *parseKeystroke(const std::string &keystroke, const std::set<std::string> &screens) const;
  IPlatformScreen::ButtonInfo parseMouse(const std::string &mouse) const;
  KeyModifierMask parseModifier(const std::string &modifiers) const;
  std::istream &getStream() const
  {
    return m_stream;
  };

private:
  // 未实现
  ConfigReadContext &operator=(const ConfigReadContext &);

  static std::string concatArgs(const ArgList &args);

private:
  std::istream &m_stream;
  int32_t m_line;
};

//! 配置流读取异常
/*!
配置流解析不了时抛出。
*/
class ServerConfigReadException : public BaseException
{
public:
  ServerConfigReadException(const ConfigReadContext &context, const std::string &);
  ServerConfigReadException(const ConfigReadContext &context, const char *errorFmt, const std::string &arg);
  ~ServerConfigReadException() throw() override = default;

protected:
  // BaseException 接口实现
  QString getWhat() const throw() override;

private:
  std::string m_error;
};

} // namespace synergy::server
