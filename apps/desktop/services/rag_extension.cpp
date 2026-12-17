#include "services/rag_extension.hpp"

#include "services/operator_style.hpp"
#include "services/runtime_paths.hpp"

#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QComboBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace desktop {

namespace {

constexpr auto kRagPackSchema = "aerotrace.ragpack.v1";

bool parseManifestDir(const QString &dirPath, RagExtensionInfo *out, QString *errorOut) {
  const QDir baseDir(dirPath);
  const QString manifestPath = baseDir.filePath(QStringLiteral("ragpack.json"));
  QFile file(manifestPath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorOut) *errorOut = QStringLiteral("Extension manifest ragpack.json is missing.");
    return false;
  }

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (errorOut) *errorOut = QStringLiteral("Invalid ragpack.json: ") + parseError.errorString();
    return false;
  }

  const QJsonObject obj = doc.object();
  if (obj.value(QStringLiteral("schema")).toString() != QLatin1String(kRagPackSchema)) {
    if (errorOut) *errorOut = QStringLiteral("Unsupported extension schema in ragpack.json.");
    return false;
  }

  const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
  static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9._-]+$"));
  if (id.isEmpty() || !idPattern.match(id).hasMatch() || id == QLatin1String(".") || id == QLatin1String("..")) {
    if (errorOut) *errorOut = QStringLiteral("Invalid extension identifier in ragpack.json.");
    return false;
  }

  const QString entry = obj.value(QStringLiteral("entry_executable")).toString().trimmed();
  if (entry.isEmpty() || QDir::isAbsolutePath(entry) || entry.contains(QStringLiteral(".."))) {
    if (errorOut) *errorOut = QStringLiteral("Invalid entry_executable in ragpack.json.");
    return false;
  }

  const QString baseCanon = QFileInfo(baseDir.absolutePath()).canonicalFilePath();
  const QFileInfo exeInfo(baseDir.filePath(entry));
  const QString exeCanon = exeInfo.canonicalFilePath();
  if (!exeInfo.exists() || !exeInfo.isFile() || baseCanon.isEmpty() ||
      (!exeCanon.startsWith(baseCanon + QLatin1Char('/')) && exeCanon != baseCanon)) {
    if (errorOut) *errorOut = QStringLiteral("Extension executable not found inside package: ") + entry;
    return false;
  }

  if (out) {
    out->installed = true;
    out->id = id;
    out->name = obj.value(QStringLiteral("name")).toString(id);
    out->version = obj.value(QStringLiteral("version")).toString(QStringLiteral("1.0.0"));
    out->description = obj.value(QStringLiteral("description")).toString();
    out->installDir = baseDir.absolutePath();
    out->executablePath = exeInfo.absoluteFilePath();
  }
  return true;
}

QString findTarExecutable() {
  const QString sysTar = QStringLiteral("C:/Windows/System32/tar.exe");
  if (QFileInfo::exists(sysTar)) return sysTar;
  return QStringLiteral("tar");
}

}  // namespace

QString ragExtensionsRoot() {
  return dataDirectory() + QStringLiteral("/Extensions");
}

QList<RagExtensionInfo> listInstalledRagExtensions() {
  QList<RagExtensionInfo> list;
  const QDir root(ragExtensionsRoot());
  if (!root.exists()) return list;
  const auto dirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &entry : dirs) {
    if (entry.fileName().startsWith(QLatin1Char('.'))) continue;
    RagExtensionInfo info;
    QString ignored;
    if (parseManifestDir(entry.absoluteFilePath(), &info, &ignored)) {
      list.append(info);
    }
  }
  return list;
}

RagExtensionInfo readInstalledRagExtension(const QString &id) {
  RagExtensionInfo info;
  info.id = id;
  const QString dirPath = ragExtensionsRoot() + QLatin1Char('/') + id;
  if (!QDir(dirPath).exists()) return info;
  QString ignoredError;
  if (!parseManifestDir(dirPath, &info, &ignoredError)) {
    return RagExtensionInfo{};
  }
  return info;
}

bool installRagExtensionArchive(const QString &archivePath, RagExtensionInfo *installedOut, QString *errorOut) {
  const QFileInfo archiveInfo(archivePath);
  if (!archiveInfo.exists() || !archiveInfo.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("Selected package file does not exist.");
    return false;
  }

  const QString rootPath = ragExtensionsRoot();
  if (!QDir().mkpath(rootPath)) {
    if (errorOut) *errorOut = QStringLiteral("Cannot create Extensions directory: ") + rootPath;
    return false;
  }

  const QString stagingName = QStringLiteral(".staging-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  const QString stagingPath = rootPath + QLatin1Char('/') + stagingName;
  if (!QDir().mkpath(stagingPath)) {
    if (errorOut) *errorOut = QStringLiteral("Cannot create staging directory.");
    return false;
  }

  auto cleanupStaging = [&stagingPath]() { QDir(stagingPath).removeRecursively(); };

  QProcess tar;
  tar.setProgram(findTarExecutable());
  tar.setArguments({QStringLiteral("-xf"), archiveInfo.absoluteFilePath(), QStringLiteral("-C"), stagingPath});
  tar.start();
  if (!tar.waitForStarted(5000)) {
    cleanupStaging();
    if (errorOut) *errorOut = QStringLiteral("Could not start archive extractor (tar.exe).");
    return false;
  }
  if (!tar.waitForFinished(300000)) {
    tar.kill();
    tar.waitForFinished(3000);
    cleanupStaging();
    if (errorOut) *errorOut = QStringLiteral("Timed out while extracting extension package.");
    return false;
  }
  if (tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
    const QString stderrText = QString::fromLocal8Bit(tar.readAllStandardError()).trimmed();
    cleanupStaging();
    if (errorOut) {
      *errorOut = stderrText.isEmpty()
                      ? QStringLiteral("Failed to extract .ragpack archive (exit code %1).").arg(tar.exitCode())
                      : stderrText;
    }
    return false;
  }

  RagExtensionInfo parsed;
  if (!parseManifestDir(stagingPath, &parsed, errorOut)) {
    cleanupStaging();
    return false;
  }

  const QString targetPath = rootPath + QLatin1Char('/') + parsed.id;
  if (QDir(targetPath).exists()) {
    if (!QDir(targetPath).removeRecursively()) {
      cleanupStaging();
      if (errorOut) *errorOut = QStringLiteral("Could not replace existing extension folder. Close the PDF Assistant if it is running.");
      return false;
    }
  }

  if (!QDir(rootPath).rename(stagingName, parsed.id)) {
    cleanupStaging();
    if (errorOut) *errorOut = QStringLiteral("Could not finalize extension installation.");
    return false;
  }

  if (!parseManifestDir(targetPath, &parsed, errorOut)) {
    return false;
  }
  if (installedOut) *installedOut = parsed;
  return true;
}

bool uninstallRagExtension(const QString &id, QString *errorOut) {
  const QString targetPath = ragExtensionsRoot() + QLatin1Char('/') + id;
  if (!QDir(targetPath).exists()) return true;
  if (!QDir(targetPath).removeRecursively()) {
    if (errorOut) *errorOut = QStringLiteral("Could not remove extension folder. Close the PDF Assistant if it is running.");
    return false;
  }
  return true;
}

bool launchRagExtension(const RagExtensionInfo &info, QString *errorOut) {
  if (!info.installed || !QFileInfo::exists(info.executablePath)) {
    if (errorOut) *errorOut = QStringLiteral("PDF RAG Assistant extension is not installed.");
    return false;
  }
  if (!QProcess::startDetached(info.executablePath, {}, info.installDir)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to launch ") + info.executablePath;
    return false;
  }
  return true;
}

void showRagExtensionDialog(QWidget *parent,
                            const std::function<bool()> &busyCheck,
                            const std::function<void()> &onChanged) {
  auto *dialog = new QDialog(parent);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setObjectName(QStringLiteral("ragExtensionDialog"));
  dialog->setWindowTitle(QStringLiteral("Install Extensions — AeroTrace"));
  dialog->setMinimumWidth(560);

  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(12);

  layout->addWidget(sectionHeading(QStringLiteral("Install Extensions"), QStringLiteral("download"), false,
                                   QStringLiteral("Install and launch offline AeroTrace extensions (.rag / .ragpack).")));

  auto *extensionSelect = new QComboBox(dialog);
  extensionSelect->setObjectName(QStringLiteral("installedExtensionSelect"));
  extensionSelect->hide();
  layout->addWidget(extensionSelect);

  auto *statusBadge = new QLabel(dialog);
  statusBadge->setWordWrap(true);
  layout->addWidget(statusBadge);

  auto *detailsLabel = new QLabel(dialog);
  detailsLabel->setWordWrap(true);
  detailsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  detailsLabel->setProperty("tone", "muted");
  layout->addWidget(detailsLabel);

  auto *progress = new QProgressBar(dialog);
  progress->setProperty("operatorBusy", true);
  progress->setRange(0, 0);
  progress->setTextVisible(false);
  progress->hide();
  layout->addWidget(progress);

  auto *actions = new QHBoxLayout;
  actions->setSpacing(8);
  auto *installBtn = new QPushButton(QStringLiteral("Install extension"), dialog);
  installBtn->setObjectName(QStringLiteral("installRagExtensionButton"));
  actionIcon(installBtn, QStringLiteral("download"));

  auto *launchBtn = new QPushButton(QStringLiteral("Launch"), dialog);
  launchBtn->setObjectName(QStringLiteral("launchRagExtensionButton"));
  launchBtn->setProperty("primary", true);
  actionIcon(launchBtn, QStringLiteral("activity"), true);

  auto *uninstallBtn = new QPushButton(QStringLiteral("Uninstall"), dialog);
  uninstallBtn->setObjectName(QStringLiteral("uninstallRagExtensionButton"));

  auto *closeBtn = new QPushButton(QStringLiteral("Close"), dialog);

  actions->addWidget(installBtn);
  actions->addWidget(launchBtn);
  actions->addWidget(uninstallBtn);
  actions->addStretch(1);
  actions->addWidget(closeBtn);
  layout->addLayout(actions);

  auto currentInfo = std::make_shared<RagExtensionInfo>();
  auto installedList = std::make_shared<QList<RagExtensionInfo>>();
  auto updateDetails = [currentInfo, statusBadge, detailsLabel, launchBtn, uninstallBtn]() {
    if (currentInfo->installed) {
      statusBadge->setStyleSheet(QStringLiteral(
          "background:#e2f3e8;color:#145331;border:1px solid #9bd1b5;border-radius:6px;padding:8px 12px;font-weight:600;"));
      statusBadge->setText(QStringLiteral("Installed: %1 (v%2)").arg(currentInfo->name, currentInfo->version));
      const QString desc = currentInfo->description.isEmpty() ? QString() : currentInfo->description + QStringLiteral("\n");
      detailsLabel->setText(desc + QStringLiteral("Location: ") + QDir::toNativeSeparators(currentInfo->installDir));
      launchBtn->setEnabled(true);
      uninstallBtn->setEnabled(true);
    } else {
      statusBadge->setStyleSheet(QStringLiteral(
          "background:#f4f8fb;color:#3e5a70;border:1px solid #ccd9e5;border-radius:6px;padding:8px 12px;font-weight:600;"));
      statusBadge->setText(QStringLiteral("No extensions installed"));
      detailsLabel->setText(QStringLiteral("Select a .rag or .ragpack extension file (for example AeroTrace-PDF-RAG-Assistant-%1.ragpack) to install.")
                                .arg(QCoreApplication::applicationVersion()));
      launchBtn->setEnabled(false);
      uninstallBtn->setEnabled(false);
    }
  };
  auto refresh = [currentInfo, installedList, extensionSelect, updateDetails](const QString &preferId = QString()) {
    *installedList = listInstalledRagExtensions();
    QSignalBlocker blocker(extensionSelect);
    extensionSelect->clear();
    for (const auto &ext : *installedList) {
      extensionSelect->addItem(QStringLiteral("%1 (v%2)").arg(ext.name, ext.version), ext.id);
    }
    extensionSelect->setVisible(installedList->size() > 1);
    if (installedList->isEmpty()) {
      *currentInfo = RagExtensionInfo{};
    } else {
      int idx = preferId.isEmpty() ? 0 : extensionSelect->findData(preferId);
      if (idx < 0) idx = 0;
      extensionSelect->setCurrentIndex(idx);
      *currentInfo = installedList->at(idx);
    }
    updateDetails();
  };
  refresh();

  QObject::connect(extensionSelect, &QComboBox::currentIndexChanged, dialog,
                   [currentInfo, installedList, updateDetails](int idx) {
                     if (idx >= 0 && idx < installedList->size()) {
                       *currentInfo = installedList->at(idx);
                     } else {
                       *currentInfo = RagExtensionInfo{};
                     }
                     updateDetails();
                   });

  QObject::connect(installBtn, &QPushButton::clicked, dialog, [=]() {
    if (busyCheck && busyCheck()) {
      QMessageBox::information(dialog, QStringLiteral("Capture active"),
                               QStringLiteral("Wait until recording and session saving finish before installing an extension."));
      return;
    }
    const QString bundledExtDir = QCoreApplication::applicationDirPath() + QStringLiteral("/extensions");
    const QString initialDir = QDir(bundledExtDir).exists() ? bundledExtDir : QDir::homePath();
    const QString chosen = QFileDialog::getOpenFileName(
        dialog, QStringLiteral("Select Extension Package (.rag / .ragpack)"), initialDir,
        QStringLiteral("Extension Packages (*.rag *.ragpack *.rgpack);;All files (*.*)"));
    if (chosen.isEmpty()) return;

    installBtn->setEnabled(false);
    launchBtn->setEnabled(false);
    uninstallBtn->setEnabled(false);
    closeBtn->setEnabled(false);
    progress->show();
    statusBadge->setText(QStringLiteral("Installing extension package..."));

    struct InstallResult {
      bool ok = false;
      RagExtensionInfo info;
      QString error;
    };
    auto *watcher = new QFutureWatcher<InstallResult>(dialog);
    QObject::connect(watcher, &QFutureWatcher<InstallResult>::finished, dialog, [=]() {
      const InstallResult res = watcher->result();
      watcher->deleteLater();
      progress->hide();
      installBtn->setEnabled(true);
      closeBtn->setEnabled(true);
      refresh(res.ok ? res.info.id : QString());
      if (onChanged) onChanged();
      if (!res.ok) {
        QMessageBox::warning(dialog, QStringLiteral("Extension installation failed"), res.error);
      } else {
        QMessageBox::information(dialog, QStringLiteral("Extension installed"),
                                 QStringLiteral("%1 (v%2) is installed and ready to launch.").arg(res.info.name, res.info.version));
      }
    });
    watcher->setFuture(QtConcurrent::run([chosen]() {
      InstallResult res;
      res.ok = installRagExtensionArchive(chosen, &res.info, &res.error);
      return res;
    }));
  });

  QObject::connect(launchBtn, &QPushButton::clicked, dialog, [dialog, currentInfo]() {
    QString err;
    if (!launchRagExtension(*currentInfo, &err)) {
      QMessageBox::warning(dialog, QStringLiteral("Cannot launch extension"), err);
    }
  });

  QObject::connect(uninstallBtn, &QPushButton::clicked, dialog, [dialog, currentInfo, refresh, onChanged]() {
    if (QMessageBox::question(dialog, QStringLiteral("Uninstall extension"),
                              QStringLiteral("Remove %1 from %2?").arg(currentInfo->name, QDir::toNativeSeparators(currentInfo->installDir)),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
      return;
    }
    QString err;
    if (!uninstallRagExtension(currentInfo->id, &err)) {
      QMessageBox::warning(dialog, QStringLiteral("Uninstall failed"), err);
      return;
    }
    refresh();
    if (onChanged) onChanged();
  });

  QObject::connect(closeBtn, &QPushButton::clicked, dialog, &QDialog::accept);
  dialog->exec();
}

}  // namespace desktop
