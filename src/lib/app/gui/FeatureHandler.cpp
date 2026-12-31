/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 *
 * This package is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "FeatureHandler.h"

#include "app/gui/SettingsMigration.h"
#include "app/gui/SettingsScope.h"
#include "app/gui/TestSettings.h"
#include "app/gui/constants.h"
#include "app/gui/styles.h"
#include "common/Constants.h"
#include "common/I18N.h"
#include "common/Settings.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDate>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPalette>
#include <QRadioButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>

using namespace synergy::gui;

void FeatureHandler::handleMainWindow(QMainWindow *mainWindow)
{
  m_mainWindow = mainWindow;
}

void FeatureHandler::handleAppStart()
{
  if (TestSettings::instance().isEnabled()) {
    addTestMenu();
  }
}

void FeatureHandler::addTestMenu()
{
  if (m_mainWindow == nullptr) {
    qWarning().noquote(
    ) << QCoreApplication::translate("EngineLogMessages", "cannot add test menu, main window not set");
    ;
    return;
  }

  auto testMenu = new QMenu(QObject::tr("Test"), m_mainWindow);
  m_mainWindow->menuBar()->addMenu(testMenu);

  auto fatalAction = new QAction(QObject::tr("Trigger fatal error"), m_mainWindow);
  QObject::connect(fatalAction, &QAction::triggered, [] {
    const auto message = QCoreApplication::translate("EngineLogMessages", "test fatal error").toUtf8();
    qFatal("%s", message.constData());
  });
  testMenu->addAction(fatalAction);

  auto criticalAction = new QAction(QObject::tr("Trigger critical error"), m_mainWindow);
  QObject::connect(criticalAction, &QAction::triggered, [] {
    qCritical().noquote() << QCoreApplication::translate("EngineLogMessages", "test critical error");
    ;
  });
  testMenu->addAction(criticalAction);
}

void FeatureHandler::handleSettings(QDialog *parent) const
{
  if (parent == nullptr) {
    return;
  }

  // License check removed - settings scope always available
  addScopeTab(parent);
}

// The helpers below reach into upstream's AboutDialog.ui by object name and grid
// coordinate. Those references are upstream's, not ours, so they look like magic
// strings/numbers: the logo, version and license links share "gridLayout", where
// row 1 is the logo, row 3 the version and row 6 a trailing spacer.

void FeatureHandler::handleAbout(QDialog *parent) const
{
  if (parent == nullptr) {
    return;
  }
  addTagline(parent);
  setAttribution(parent);
  tightenVersionRow(parent);
  addBuildDate(parent);
  addLicenseLinks(parent);
  addTrademark(parent);
}

void FeatureHandler::addTagline(QDialog *parent) const
{
  auto *grid = parent->findChild<QGridLayout *>(QStringLiteral("gridLayout"));
  if (grid == nullptr) {
    return;
  }
  // Row 2 is empty, so the tagline sits under the logo; the margin is its gap to the version.
  auto *tagline = new QLabel(QObject::tr("Unite every computer on your desk"), parent);
  tagline->setContentsMargins(0, 0, 0, 16);
  grid->addWidget(tagline, 2, 1);

  // Collapse the trailing spacer to tighten the gap to the section below.
  if (auto *item = grid->itemAtPosition(6, 1); item != nullptr && item->spacerItem() != nullptr) {
    item->spacerItem()->changeSize(0, 0);
    grid->invalidate();
  }
}

void FeatureHandler::setAttribution(QDialog *parent) const
{
  auto *description = parent->findChild<QLabel *>(QStringLiteral("lblDescription"));
  if (description == nullptr) {
    return;
  }
  // Dim via alpha on the theme foreground (not a fixed grey) so it adapts to light/dark.
  description->setWordWrap(true);
  auto font = description->font();
  // 应用统一使用像素字号；pointSizeF() 此时为 -1，直接相乘会传入非法负值。
  if (font.pointSizeF() > 0)
    font.setPointSizeF(font.pointSizeF() * 0.85);
  else if (font.pixelSize() > 0)
    font.setPixelSize(qMax(1, qRound(font.pixelSize() * 0.85)));
  description->setFont(font);
  auto palette = description->palette();
  auto color = palette.color(QPalette::WindowText);
  color.setAlphaF(0.6f);
  palette.setColor(QPalette::WindowText, color);
  description->setPalette(palette);
  description->setText(
      QObject::tr(
          "TuPig Synergy is based on the original Synergy by Chris Schoeneman and the Deskflow project. "
          "Thanks to our contributors and the open source projects TuPig Synergy builds on, "
          "including Qt, OpenSSL, and many others."
      )
  );
}

void FeatureHandler::tightenVersionRow(QDialog *parent) const
{
  // The .ui pins lblVersion to a fixed point size, so it renders out of step with its
  // "Version:" sibling on systems whose default UI font differs; match the sibling instead.
  auto *prefix = parent->findChild<QLabel *>(QStringLiteral("label"));
  auto *version = parent->findChild<QLabel *>(QStringLiteral("lblVersion"));
  if (prefix != nullptr && version != nullptr) {
    version->setFont(prefix->font());
  }
}

void FeatureHandler::addBuildDate(QDialog *parent) const
{
  auto *version = parent->findChild<QLabel *>(QStringLiteral("lblVersion"));
  if (version == nullptr) {
    return;
  }

  // Compile date of this file; close enough to the build date since release
  // builds always compile from scratch in CI.
  const auto date = QLocale::c().toDate(QStringLiteral(__DATE__).simplified(), QStringLiteral("MMM d yyyy"));
  if (!date.isValid()) {
    return;
  }
  version->setText(QObject::tr("%1, built %2").arg(version->text(), date.toString(Qt::ISODate)));
}

void FeatureHandler::addLicenseLinks(QDialog *parent) const
{
  // Upstream shows only the GPL link; add the EULA alongside it.
  if (auto *linkGpl = parent->findChild<QLabel *>(QStringLiteral("linkGpl"))) {
    const auto eula = QString(kLink).arg(kUrlEula, kColorSecondary, QObject::tr("End User License Agreement"));
    const auto gpl = QString(kLink).arg(kUrlGpl, kColorSecondary, QObject::tr("License: GNU GPL Version 2"));
    linkGpl->setText(QStringLiteral("%1&nbsp;&nbsp;|&nbsp;&nbsp;%2").arg(eula, gpl));
  }
}

void FeatureHandler::addTrademark(QDialog *parent) const
{
  if (auto *copyright = parent->findChild<QLabel *>(QStringLiteral("lblCopyright"))) {
    copyright->setTextFormat(Qt::RichText);
    copyright->setOpenExternalLinks(true);
    copyright->setTextInteractionFlags(Qt::TextBrowserInteraction);
    const auto body = copyright->text().toHtmlEscaped().replace(QLatin1String("\n"), QLatin1String("<br>"));
    const auto issues = QString(kLink).arg(QString::fromUtf8(kProjectContact), kColorSecondary, QObject::tr("Issues"));
    copyright->setText(
        body + QStringLiteral("<br>") + QObject::tr("TuPig Synergy is a trademark of TuPig") + QStringLiteral("<br>") +
        issues
    );
  }
}

static QString pathLabel(const QString &path)
{
  if (QFileInfo::exists(path)) {
    return QStringLiteral("<a href=\"file://%1\">%1</a>").arg(path);
  }
  return QStringLiteral("<code>%1</code> %2").arg(path, QObject::tr("(not yet created)"));
}

void FeatureHandler::addScopeTab(QDialog *parent) const
{
  auto *tabWidget = parent->findChild<QTabWidget *>();
  if (tabWidget == nullptr) {
    qWarning().noquote(
    ) << QCoreApplication::translate("EngineLogMessages", "scope tab: no QTabWidget in settings dialog, skipping");
    ;
    return;
  }

  // 作用域作为通用设置的下拉项呈现，不再额外占用一个页签。
  auto *generalCard = parent->findChild<QGroupBox *>(QStringLiteral("generalCard"));
  auto *generalForm = parent->findChild<QGridLayout *>(QStringLiteral("generalForm"));
  if (generalCard && generalForm) {
    auto *label = new QLabel(QObject::tr("Settings scope"), generalCard);
    label->setObjectName(QStringLiteral("scopeLabel"));
    label->setFixedWidth(120);
    auto *selector = new QComboBox(generalCard);
    selector->setObjectName(QStringLiteral("comboSettingsScope"));
    selector->addItem(QObject::tr("Current user"), false);
    selector->addItem(QObject::tr("All users"), true);
    selector->setMaximumWidth(180);
    const bool system = Settings::settingsFile() == Settings::systemSettingsFile();
    selector->setCurrentIndex(selector->findData(system));
    selector->setProperty("originalScope", system);
    const auto refreshText = [label, selector] {
      const QSignalBlocker blocker(selector);
      label->setText(QObject::tr("Settings scope"));
      label->setAccessibleName(label->text());
      label->setToolTip(label->text());
      selector->setAccessibleName(label->text());
      selector->setItemText(selector->findData(false), QObject::tr("Current user"));
      selector->setItemText(selector->findData(true), QObject::tr("All users"));
      selector->setToolTip(
          QObject::tr("Choose where %1 stores its settings. Changes take effect when %1 restarts.")
              .arg(QApplication::applicationName())
      );
    };
    QObject::connect(I18N::instance(), &I18N::languageChanged, parent, refreshText);
    refreshText();
    const int row = generalForm->rowCount();
    generalForm->addWidget(label, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
    generalForm->addWidget(selector, row, 1, Qt::AlignLeft | Qt::AlignVCenter);
    // 修改先留在编辑器草稿，只有保存后才执行作用域切换；取消不触碰配置。
    QObject::connect(parent, &QDialog::accepted, parent, [parent, selector, system] {
      const bool toSystem = selector->currentData().toBool();
      if (toSystem != system)
        SettingsScope::switchTo(parent, toSystem);
    });
    return;
  }

  auto *scopeTab = new QWidget(tabWidget);
  auto *layout = new QVBoxLayout(scopeTab);

  auto *intro = new QLabel(
      QObject::tr("Choose where %1 stores its settings. Changes take effect when %1 restarts.")
          .arg(QApplication::applicationName()),
      scopeTab
  );
  intro->setWordWrap(true);
  layout->addWidget(intro);
  layout->addSpacing(8);

  const auto mutedColor = scopeTab->palette().color(QPalette::Disabled, QPalette::WindowText).name();
  const auto helpStyle = QStringLiteral("color: %1;").arg(mutedColor);
  const auto pathStyle = QStringLiteral("color: %1; font-size: 10pt;").arg(mutedColor);

  const auto buildOption = [&](const QString &title, const QString &help, const QString &path) {
    auto *radio = new QRadioButton(title, scopeTab);
    auto *helpLabel = new QLabel(help, scopeTab);
    helpLabel->setWordWrap(true);
    helpLabel->setIndent(22);
    helpLabel->setStyleSheet(helpStyle);
    auto *pathWidget = new QLabel(pathLabel(path), scopeTab);
    pathWidget->setIndent(22);
    pathWidget->setOpenExternalLinks(true);
    pathWidget->setTextInteractionFlags(Qt::TextBrowserInteraction);
    pathWidget->setWordWrap(true);
    pathWidget->setStyleSheet(pathStyle);

    layout->addWidget(radio);
    layout->addWidget(helpLabel);
    layout->addWidget(pathWidget);
    layout->addSpacing(14);
    return radio;
  };

  auto *userRadio = buildOption(
      QObject::tr("Current user"), QObject::tr("Settings apply only to your user account on this computer."),
      Settings::userSettingsFile()
  );
  auto *systemRadio = buildOption(
      QObject::tr("All users"),
      QObject::tr("Settings apply to every user on this computer. Requires administrator privileges."),
      Settings::systemSettingsFile()
  );

  const bool isSystem = (Settings::settingsFile() == Settings::systemSettingsFile());
  userRadio->setChecked(!isSystem);
  systemRadio->setChecked(isSystem);

  layout->addStretch();

  QObject::connect(systemRadio, &QRadioButton::toggled, parent, [parent, userRadio, systemRadio](bool toSystem) {
    if (SettingsScope::switchTo(parent, toSystem)) {
      return;
    }
    QSignalBlocker blockUser(userRadio);
    QSignalBlocker blockSystem(systemRadio);
    userRadio->setChecked(!toSystem);
    systemRadio->setChecked(toSystem ? false : true);
  });

  tabWidget->addTab(scopeTab, QObject::tr("Scope"));
}
