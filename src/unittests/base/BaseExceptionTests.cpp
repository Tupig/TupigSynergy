/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello
 * SPDX-FileCopyrightText: (C) 2014 - 2021 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/BaseException.h"

#include <QTest>

class DerivedException : public BaseException
{
protected:
  QString getWhat() const noexcept override
  {
    return QStringLiteral("derived reason");
  }
};

class BaseExceptionTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void emptyMessage();
  void explicitMessage();
  void derivedMessage();
};

void BaseExceptionTests::emptyMessage()
{
  const BaseException exception;
  QCOMPARE(QByteArray(exception.what()), QByteArray());
}

void BaseExceptionTests::explicitMessage()
{
  const BaseException exception(QStringLiteral("test"));
  QCOMPARE(QByteArray(exception.what()), QByteArray("test"));
}

void BaseExceptionTests::derivedMessage()
{
  const DerivedException exception;
  QCOMPARE(QByteArray(exception.what()), QByteArray("derived reason"));
  QCOMPARE(QByteArray(exception.what()), QByteArray("derived reason"));
}

QTEST_GUILESS_MAIN(BaseExceptionTests)
#include "BaseExceptionTests.moc"
