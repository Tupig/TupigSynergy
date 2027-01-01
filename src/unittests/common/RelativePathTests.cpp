/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "common/RelativePath.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using synergy::canonicalFileIsInsideDirectory;
using synergy::isSafeRelativePath;
using synergy::relativeToDirectory;
using synergy::resolveRelativePath;

namespace {

//! 路径穿越防护。
//!
//! 守护进程和屏幕命令只接受「不含父目录段的相对路径」，再拼到已知目录上。
//! 这是安全边界：IPC 传进来的绝对路径能让别的本地用户把服务指向他挑的文件，
//! 而服务是以 SYSTEM 身份跑的。所以每一条拒绝规则都值得钉死。
class RelativePathTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  // isSafeRelativePath：接受的形状
  void acceptsPlainName();
  void acceptsNestedRelativePath();
  void acceptsNativeSeparators();

  // 组合出来的路径：父目录段、危险形状和落在基目录内的结果。
  void generatedParentSegmentsAreRejected();
  void generatedUnsafePathsCannotBeResolved();
  void generatedSafePathsRemainUnderBase();

  // isSafeRelativePath：拒绝的形状。
  // QTest 的数据驱动函数必须叫 <槽名>_data，前缀式写法它认不出来。
  void rejectsUnsafePaths_data();
  void rejectsUnsafePaths();
  void rejectsEmptyPath();
  void rejectsOverlongPath();
  void rejectsAbsolutePosixPath();
  void rejectsWindowsDriveLetter();
  void rejectsUncPath();
  void rejectsParentSegments();
  void rejectsSingleDotSegment();
  void rejectsEmbeddedQuote();
  void rejectsEmbeddedNewline();
  void rejectsSeparatorOnly();

  // resolveRelativePath
  void resolveJoinsUnderDirectory();
  void resolveReturnsEmptyForUnsafePath();

  // relativeToDirectory
  void relativeRoundTrips();
  void relativeReturnsEmptyWhenOutsideDirectory();

  // canonicalFileIsInsideDirectory
  void canonicalAcceptsFileInside();
  void canonicalRejectsPathThatEscapes();
  void canonicalRejectsMissingFile();
};

void RelativePathTests::generatedParentSegmentsAreRejected()
{
  const QStringList segments{QStringLiteral("a"), QStringLiteral("config"), QStringLiteral("x.y")};
  for (const auto &prefix : segments) {
    for (const auto &suffix : segments) {
      const auto path = prefix + QStringLiteral("/../") + suffix;
      QVERIFY2(!isSafeRelativePath(path), qPrintable(path));
    }
  }
}

void RelativePathTests::generatedUnsafePathsCannotBeResolved()
{
  const QStringList unsafe{
      QString(),
      QStringLiteral("../x"),
      QStringLiteral("/absolute"),
      QStringLiteral("C:/absolute"),
      QStringLiteral("a/./b"),
      QStringLiteral("a\nb")
  };
  for (const auto &path : unsafe) {
    QVERIFY2(!isSafeRelativePath(path), qPrintable(path));
    QVERIFY2(resolveRelativePath(QStringLiteral("base"), path).isEmpty(), qPrintable(path));
  }
}

void RelativePathTests::generatedSafePathsRemainUnderBase()
{
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const QStringList segments{QStringLiteral("a"), QStringLiteral("config"), QStringLiteral("x.y")};
  for (const auto &first : segments) {
    for (const auto &second : segments) {
      const auto relative = first + QLatin1Char('/') + second;
      QVERIFY(isSafeRelativePath(relative));
      const auto resolved = resolveRelativePath(root.path(), relative);
      QCOMPARE(relativeToDirectory(root.path(), resolved), relative);
    }
  }
}

void RelativePathTests::acceptsPlainName()
{
  QVERIFY(isSafeRelativePath(QStringLiteral("synergy.conf")));
}

void RelativePathTests::acceptsNestedRelativePath()
{
  QVERIFY(isSafeRelativePath(QStringLiteral("configs/synergy.conf")));
}

void RelativePathTests::acceptsNativeSeparators()
{
  // Windows 风格的写法先归一化再判断，合法的应该照常接受。
  QVERIFY(isSafeRelativePath(QStringLiteral("configs\\synergy.conf")));
}

void RelativePathTests::rejectsUnsafePaths_data()
{
  QTest::addColumn<QString>("path");
  QTest::addColumn<QString>("why");

  QTest::newRow("posix absolute") << QStringLiteral("/etc/passwd") << QStringLiteral("absolute path");
  QTest::newRow("Windows drive") << QStringLiteral("C:/Windows/system32") << QStringLiteral("drive letter");
  QTest::newRow("Windows drive backslash") << QStringLiteral("C:\\Windows") << QStringLiteral("drive letter");
  QTest::newRow("UNC") << QStringLiteral("\\\\server\\share") << QStringLiteral("UNC path");
  QTest::newRow("parent segment") << QStringLiteral("../outside.conf") << QStringLiteral("parent segment");
  QTest::newRow("nested parent") << QStringLiteral("configs/../../outside") << QStringLiteral("parent segment");
  QTest::newRow("current segment") << QStringLiteral("./synergy.conf") << QStringLiteral("current segment");
  QTest::newRow("quote") << QStringLiteral("bad\"name.conf") << QStringLiteral("embedded quote");
  QTest::newRow("newline") << QStringLiteral("bad\nname.conf") << QStringLiteral("embedded newline");
  QTest::newRow("carriage return") << QStringLiteral("bad\rname.conf") << QStringLiteral("embedded carriage return");
  QTest::newRow("separator only") << QStringLiteral("/") << QStringLiteral("separator only");
  QTest::newRow("backslash only") << QStringLiteral("\\") << QStringLiteral("separator only");
}

void RelativePathTests::rejectsUnsafePaths()
{
  QFETCH(QString, path);
  QFETCH(QString, why);

  QVERIFY2(!isSafeRelativePath(path), qPrintable(QStringLiteral("accepted an unsafe path (%1): %2").arg(why, path)));
}

void RelativePathTests::rejectsEmptyPath()
{
  QVERIFY(!isSafeRelativePath(QString()));
}

void RelativePathTests::rejectsOverlongPath()
{
  // 长度上限是 512，刚超一个字符就该拒绝。
  QVERIFY(!isSafeRelativePath(QString(513, QLatin1Char('a'))));
  // 恰好在上限内的应该接受，确认边界没写偏。
  QVERIFY(isSafeRelativePath(QString(512, QLatin1Char('a'))));
}

void RelativePathTests::rejectsAbsolutePosixPath()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral("/tmp/x")));
}

void RelativePathTests::rejectsWindowsDriveLetter()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral("D:file")));
}

void RelativePathTests::rejectsUncPath()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral("//server/share")));
}

void RelativePathTests::rejectsParentSegments()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral("..")));
  QVERIFY(!isSafeRelativePath(QStringLiteral("a/..")));
}

void RelativePathTests::rejectsSingleDotSegment()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral(".")));
}

void RelativePathTests::rejectsEmbeddedQuote()
{
  // 引号会在拼命令行时提前闭合，属于注入面。
  QVERIFY(!isSafeRelativePath(QStringLiteral("a\"b")));
}

void RelativePathTests::rejectsEmbeddedNewline()
{
  // 换行能把一条命令拆成两条。
  QVERIFY(!isSafeRelativePath(QStringLiteral("a\nb")));
}

void RelativePathTests::rejectsSeparatorOnly()
{
  QVERIFY(!isSafeRelativePath(QStringLiteral("/")));
}

void RelativePathTests::resolveJoinsUnderDirectory()
{
  const auto resolved = resolveRelativePath(QStringLiteral("/base"), QStringLiteral("conf/app.conf"));
  QCOMPARE(QDir::fromNativeSeparators(resolved), QStringLiteral("/base/conf/app.conf"));
}

void RelativePathTests::resolveReturnsEmptyForUnsafePath()
{
  // 不合法的输入不能「尽力拼一下」，必须整体拒绝。
  QVERIFY(resolveRelativePath(QStringLiteral("/base"), QStringLiteral("../escape")).isEmpty());
}

void RelativePathTests::relativeRoundTrips()
{
  // 用真实存在的临时目录。硬写 "/base" 这类字面量在 Windows 上不是有效路径，
  // QDir 算不出相对关系，测的就不是被测函数了。
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const auto directory = QDir(root.path()).canonicalPath();
  const auto file = QDir(directory).filePath(QStringLiteral("conf/app.conf"));

  QCOMPARE(relativeToDirectory(directory, file), QStringLiteral("conf/app.conf"));
}

void RelativePathTests::relativeReturnsEmptyWhenOutsideDirectory()
{
  // 目标在被测目录之外时必须返回空，不能给出一个带 ".." 的相对路径。
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const auto directory = QDir(root.path()).canonicalPath();
  const auto outside = QDir(root.path()).filePath(QStringLiteral("../outside.conf"));

  QVERIFY(relativeToDirectory(directory, outside).isEmpty());
}

void RelativePathTests::canonicalAcceptsFileInside()
{
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const auto directory = QDir(root.path()).canonicalPath();

  const auto file = QDir(directory).filePath(QStringLiteral("inside.conf"));
  QFile handle(file);
  QVERIFY(handle.open(QIODevice::WriteOnly));
  handle.close();

  QVERIFY(canonicalFileIsInsideDirectory(directory, file));
}

void RelativePathTests::canonicalRejectsPathThatEscapes()
{
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const auto directory = QDir(root.path()).canonicalPath();

  // 用父目录段逃到根之外，必须拒绝。
  const auto escaping = QDir(directory).filePath(QStringLiteral("../escaped.conf"));
  QVERIFY(!canonicalFileIsInsideDirectory(directory, escaping));
}

void RelativePathTests::canonicalRejectsMissingFile()
{
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const auto directory = QDir(root.path()).canonicalPath();

  const auto missing = QDir(directory).filePath(QStringLiteral("not-there.conf"));
  QVERIFY(!canonicalFileIsInsideDirectory(directory, missing));
}

} // namespace

QTEST_GUILESS_MAIN(RelativePathTests)
#include "RelativePathTests.moc"
