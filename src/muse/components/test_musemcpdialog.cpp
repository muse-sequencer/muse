#include "musemcpdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

class MuseMcpDialogTests : public QObject
{
  Q_OBJECT

private slots:
  void clientConfigurationUsesProjectEditProfileByDefault();
  void projectEditProfileWarnsAboutHostFileAccess();
  void defaultInterpreterPrefersMcpVirtualEnvironment();
  void connectionStatusIsHiddenUntilThereIsAMessage();
  void clientConfigurationReflectsSelectedProfileAndAddress();
  void startupSettingCanBeChanged();
  void startupSettingIsDisabledWithoutPythonBridgeSupport();
  void bindAddressPolicyAllowsOnlyLoopbackOrPrivateIpv4();
  void processChecksUsePurposeSpecificTimeouts();
  void dependencyInstallationUsesSelectedPythonAndRequirementsFile();
  void dialogStartsAt650AndPreviewFillsAvailableSpace();
};

void MuseMcpDialogTests::clientConfigurationUsesProjectEditProfileByDefault()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  const QJsonObject root = QJsonDocument::fromJson(dialog.clientConfiguration().toUtf8()).object();
  const QJsonObject server = root.value("mcpServers").toObject().value("muse").toObject();
  const QJsonObject environment = server.value("env").toObject();
  const QJsonArray arguments = server.value("args").toArray();

  QCOMPARE(server.value("command").toString(), dialog.pythonExecutable());
  QCOMPARE(arguments.size(), 1);
  QCOMPARE(arguments.at(0).toString(), QFileInfo("/opt/muse/musemcp.py").absoluteFilePath());
  QCOMPARE(environment.value("MUSE_PYRO_NS_HOST").toString(), QString("127.0.0.1"));
  QCOMPARE(environment.value("MUSE_MCP_PROFILE").toString(), QString("project_edit"));
}

void MuseMcpDialogTests::projectEditProfileWarnsAboutHostFileAccess()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  auto* description = dialog.findChild<QLabel*>("mcpProfileDescription");
  QVERIFY(description);
  QVERIFY(description->text().contains("anywhere"));
  QVERIFY(description->text().contains("project folder"));
}

void MuseMcpDialogTests::defaultInterpreterPrefersMcpVirtualEnvironment()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  const QString mcpPython = QDir::home().filePath(QStringLiteral(".venvs/muse-mcp/bin/python"));

  if (QFileInfo(mcpPython).isExecutable())
    QCOMPARE(dialog.pythonExecutable(), QFileInfo(mcpPython).absoluteFilePath());
  else
    QVERIFY(!dialog.pythonExecutable().isEmpty());
}

void MuseMcpDialogTests::connectionStatusIsHiddenUntilThereIsAMessage()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  auto* connectionStatus = dialog.findChild<QLabel*>("mcpConnectionStatus");
  auto* copyConfiguration = dialog.findChild<QPushButton*>("mcpCopyConfiguration");
  QVERIFY(connectionStatus);
  QVERIFY(copyConfiguration);
  QVERIFY(connectionStatus->isHidden());

  copyConfiguration->click();

  QVERIFY(!connectionStatus->isHidden());
  QVERIFY(connectionStatus->text().contains("copied to the clipboard"));
}

void MuseMcpDialogTests::clientConfigurationReflectsSelectedProfileAndAddress()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "192.168.1.10", "9090");
  auto* address = dialog.findChild<QComboBox*>("mcpBindAddress");
  auto* profile = dialog.findChild<QComboBox*>("mcpProfile");
  QVERIFY(address);
  QVERIFY(profile);

  const int privateAddressIndex = address->findData("192.168.1.10");
  QVERIFY(privateAddressIndex >= 0);
  address->setCurrentIndex(privateAddressIndex);
  profile->setCurrentIndex(profile->findData("project_edit"));

  const QJsonObject root = QJsonDocument::fromJson(dialog.clientConfiguration().toUtf8()).object();
  const QJsonObject server = root.value("mcpServers").toObject().value("muse").toObject();
  const QJsonObject environment = server.value("env").toObject();
  QCOMPARE(environment.value("MUSE_MCP_PROFILE").toString(), QString("project_edit"));
  QCOMPARE(environment.value("MUSE_PYRO_NS_HOST").toString(), QString("192.168.1.10"));
  QCOMPARE(environment.value("MUSE_PYRO_NS_PORT").toString(), QString("9090"));
  QCOMPARE(dialog.permissionProfile(), QString("project_edit"));
}

void MuseMcpDialogTests::startupSettingCanBeChanged()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  auto* startAtLaunch = dialog.findChild<QCheckBox*>("mcpStartAtLaunch");
  QVERIFY(startAtLaunch);
  QVERIFY(!dialog.startAtLaunch());

  startAtLaunch->setChecked(true);
  QVERIFY(dialog.startAtLaunch());
}

void MuseMcpDialogTests::startupSettingIsDisabledWithoutPythonBridgeSupport()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                false, false, "127.0.0.1", "");
  auto* startAtLaunch = dialog.findChild<QCheckBox*>("mcpStartAtLaunch");
  QVERIFY(startAtLaunch);
  QVERIFY(!startAtLaunch->isEnabled());
}

void MuseMcpDialogTests::bindAddressPolicyAllowsOnlyLoopbackOrPrivateIpv4()
{
  QVERIFY(MusEGui::MuseMcpDialog::isSafeBindAddress("127.0.0.1"));
  QVERIFY(MusEGui::MuseMcpDialog::isSafeBindAddress("10.0.0.5"));
  QVERIFY(MusEGui::MuseMcpDialog::isSafeBindAddress("172.16.2.3"));
  QVERIFY(MusEGui::MuseMcpDialog::isSafeBindAddress("192.168.1.10"));
  QVERIFY(!MusEGui::MuseMcpDialog::isSafeBindAddress("0.0.0.0"));
  QVERIFY(!MusEGui::MuseMcpDialog::isSafeBindAddress("8.8.8.8"));
  QVERIFY(!MusEGui::MuseMcpDialog::isSafeBindAddress("localhost"));
}

void MuseMcpDialogTests::processChecksUsePurposeSpecificTimeouts()
{
  const QString existingScript = QCoreApplication::applicationFilePath();
  {
    MusEGui::MuseMcpDialog dialog(existingScript, "/opt/muse/README.mcp.md",
                                  true, false, "127.0.0.1", "");
    auto* python = dialog.findChild<QLineEdit*>("mcpPythonExecutable");
    auto* check = dialog.findChild<QPushButton*>("mcpCheckRequirements");
    auto* timeout = dialog.findChild<QTimer*>("mcpProcessTimeout");
    QVERIFY(python);
    QVERIFY(check);
    QVERIFY(timeout);
    python->setText("/nonexistent/mcp-test-python");
    check->click();
    QCOMPARE(timeout->interval(), MusEGui::MuseMcpDialog::RequirementsCheckTimeoutMs);
    QTRY_VERIFY(!timeout->isActive());
  }
  {
    MusEGui::MuseMcpDialog dialog(existingScript, "/opt/muse/README.mcp.md",
                                  true, false, "127.0.0.1", "");
    auto* python = dialog.findChild<QLineEdit*>("mcpPythonExecutable");
    auto* check = dialog.findChild<QPushButton*>("mcpTestConnection");
    auto* timeout = dialog.findChild<QTimer*>("mcpProcessTimeout");
    QVERIFY(python);
    QVERIFY(check);
    QVERIFY(timeout);
    python->setText("/nonexistent/mcp-test-python");
    check->click();
    QCOMPARE(timeout->interval(), MusEGui::MuseMcpDialog::ConnectionCheckTimeoutMs);
    QTRY_VERIFY(!timeout->isActive());
  }
}

void MuseMcpDialogTests::dependencyInstallationUsesSelectedPythonAndRequirementsFile()
{
  QTemporaryDir temporaryDir;
  QVERIFY(temporaryDir.isValid());
  const QString serverScript = temporaryDir.filePath(QStringLiteral("musemcp.py"));
  const QString requirementsFile = temporaryDir.filePath(QStringLiteral("requirements-mcp.txt"));
  QFile server(serverScript);
  QVERIFY(server.open(QIODevice::WriteOnly));
  server.close();
  QFile requirements(requirementsFile);
  QVERIFY(requirements.open(QIODevice::WriteOnly));
  requirements.close();

  MusEGui::MuseMcpDialog dialog(serverScript, "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  auto* python = dialog.findChild<QLineEdit*>("mcpPythonExecutable");
  auto* install = dialog.findChild<QPushButton*>("mcpInstallRequirements");
  auto* process = dialog.findChild<QProcess*>();
  auto* timeout = dialog.findChild<QTimer*>("mcpProcessTimeout");
  QVERIFY(python);
  QVERIFY(install);
  QVERIFY(process);
  QVERIFY(timeout);

  python->setText("/nonexistent/mcp-test-python");
  install->click();

  QCOMPARE(process->program(), QString("/nonexistent/mcp-test-python"));
  QCOMPARE(process->arguments(), QStringList({"-m", "pip", "install", "-r", requirementsFile}));
  QCOMPARE(timeout->interval(), MusEGui::MuseMcpDialog::InstallationTimeoutMs);
  QTRY_VERIFY(!timeout->isActive());
}

void MuseMcpDialogTests::dialogStartsAt650AndPreviewFillsAvailableSpace()
{
  MusEGui::MuseMcpDialog dialog("/opt/muse/musemcp.py", "/opt/muse/README.mcp.md",
                                true, false, "127.0.0.1", "");
  auto* scrollArea = dialog.findChild<QScrollArea*>("mcpDialogScrollArea");
  QVERIFY(scrollArea);
  auto* configurationPreview = dialog.findChild<QPlainTextEdit*>("mcpConfigurationPreview");
  QVERIFY(configurationPreview);
  auto* networkNote = dialog.findChild<QLabel*>("mcpNetworkNote");
  auto* profileDescription = dialog.findChild<QLabel*>("mcpProfileDescription");
  QVERIFY(networkNote);
  QVERIFY(profileDescription);

  const QScreen* screen = QGuiApplication::primaryScreen();
  const int availableHeight = screen ? screen->availableGeometry().height() : 800;
  QCOMPARE(dialog.height(), qMin(650, qMax(400, availableHeight - 48)));

  dialog.show();
  QCoreApplication::processEvents();
  const int initialPreviewHeight = configurationPreview->height();
  const int initialNetworkNoteHeight = networkNote->height();
  const int initialProfileDescriptionHeight = profileDescription->height();
  dialog.resize(dialog.width(), dialog.height() + 80);
  QCoreApplication::processEvents();
  QVERIFY(configurationPreview->height() > initialPreviewHeight);
  QCOMPARE(networkNote->height(), initialNetworkNoteHeight);
  QCOMPARE(profileDescription->height(), initialProfileDescriptionHeight);

  dialog.resize(dialog.width(), 240);
  QCoreApplication::processEvents();

  QVERIFY(scrollArea->verticalScrollBar()->maximum() > 0);
  QVERIFY(networkNote->height() >= networkNote->heightForWidth(networkNote->width()));
  QVERIFY(profileDescription->height() >= profileDescription->heightForWidth(profileDescription->width()));
}

QTEST_MAIN(MuseMcpDialogTests)
#include "test_musemcpdialog.moc"
