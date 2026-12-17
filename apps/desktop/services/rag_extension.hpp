#pragma once

#include <QList>
#include <QString>
#include <functional>

class QWidget;

namespace desktop {

struct RagExtensionInfo {
  bool installed = false;
  QString id;
  QString name;
  QString version;
  QString description;
  QString installDir;
  QString executablePath;
};

QString ragExtensionsRoot();
QList<RagExtensionInfo> listInstalledRagExtensions();
RagExtensionInfo readInstalledRagExtension(const QString &id = QStringLiteral("pdf-rag-assistant"));
bool installRagExtensionArchive(const QString &archivePath, RagExtensionInfo *installedOut, QString *errorOut);
bool uninstallRagExtension(const QString &id, QString *errorOut);
bool launchRagExtension(const RagExtensionInfo &info, QString *errorOut);
void showRagExtensionDialog(QWidget *parent,
                            const std::function<bool()> &busyCheck,
                            const std::function<void()> &onChanged = {});

}  // namespace desktop
