#include "Recovery/pqSHYXCheckpointStore.h"

#include <pqApplicationCore.h>
#include <pqCoreUtilities.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqServerResource.h>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLockFile>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QXmlStreamReader>

#include <iostream>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

QByteArray readState(const QString& path)
{
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "checkpoint could not be read");
  const QByteArray xml = file.readAll();
  QXmlStreamReader reader(xml);
  while (!reader.atEnd()) reader.readNext();
  require(!reader.hasError(), "checkpoint is not complete XML");
  return xml;
}
}

int main(int argc, char** argv)
{
  if (argc != 2) return 2;
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QTemporaryDir temp;
  if (!temp.isValid()) return 1;
  // Confine the real plugin's saves and retention to a disposable test folder.
  qputenv("TMP", temp.path().toUtf8());
  qputenv("TEMP", temp.path().toUtf8());
  qputenv("TMPDIR", temp.path().toUtf8());
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPACheckpointTest");
  QCoreApplication::setApplicationName("CheckpointPluginTest");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
  try
  {
    require(QDir(QDir::tempPath()) == QDir(temp.path()), "test temp folder not active");
    QMainWindow window;
    pqCoreUtilities::setMainWidget(&window);
    QMenu* fileMenu = window.menuBar()->addMenu("File");
    fileMenu->setObjectName("menu_File");
    fileMenu->addAction("Save State")->setObjectName("actionFileSaveServerState");
    pqApplicationCore core(argc, argv, nullptr, false);
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
      pqPluginManager::NOTLOADED, qPrintable(error));
    QApplication::processEvents();
    auto* sphere = builder->createSource("sources", "SphereSource", server);
    require(sphere != nullptr, "sphere creation failed");
    const QDir directory(temp.path());
    const auto files = directory.entryList({ "shyx_checkpoint_*.pvsm" }, QDir::Files);
    require(files.size() == 1, "real plugin did not save one session checkpoint");
    const QString path = directory.filePath(files.front());
    require(readState(path).contains("SphereSource"), "saved state omitted sphere");
    require(files.front().endsWith("_Sphere1.pvsm"), "sphere node suffix missing");
    QLockFile competingLock(pqSHYXCheckpointStore::lockPath(path));
    competingLock.setStaleLockTime(0);
    require(!competingLock.tryLock(0), "real plugin did not protect its checkpoint");
    require(builder->createSource("sources", "ConeSource", server) != nullptr, "cone creation failed");
    const auto updated = directory.entryList({ "shyx_checkpoint_*.pvsm" }, QDir::Files);
    require(updated.size() == 1 && updated.front().endsWith("_Cone1.pvsm"),
      "real plugin did not update the node suffix in its single checkpoint");
    require(!QFileInfo::exists(path), "previous named checkpoint was left behind");
    require(readState(directory.filePath(updated.front())).contains("ConeSource"), "updated state omitted cone");
    auto* clip = builder->createFilter("filters", "Clip", sphere);
    require(clip != nullptr, "clip creation failed");
    const auto clipped = directory.entryList({ "shyx_checkpoint_*.pvsm" }, QDir::Files);
    require(clipped.size() == 1 && clipped.front().endsWith("_Clip1.pvsm"), "filter suffix missing");
    clip->rename(QStringLiteral("血管 / Remesh:1?*"));
    clip->setModifiedState(pqProxy::UNMODIFIED);
    QEventLoop waitForSave;
    QTimer::singleShot(700, &waitForSave, &QEventLoop::quit);
    waitForSave.exec();
    const auto custom = directory.entryList({ "shyx_checkpoint_*.pvsm" }, QDir::Files);
    require(custom.size() == 1 && custom.front().endsWith(QStringLiteral("_血管_Remesh_1.pvsm")),
      "Apply completion did not use custom node name");
    require(readState(directory.filePath(custom.front())).contains("Clip"), "named state omitted filter");
    QMenu* recovery = window.findChild<QMenu*>("menuSHYXRecovery");
    require(recovery != nullptr, "Recovery menu missing");
    QMetaObject::invokeMethod(recovery, "aboutToShow", Qt::DirectConnection);
    bool labeled = false;
    for (QAction* action : recovery->actions())
    {
      if (action->text().startsWith("Current session checkpoint - ") &&
          action->text().contains(custom.front())) labeled = true;
    }
    require(labeled, "Recovery did not label the current session");

    // Queue another Apply save: Clear must cancel it rather than repopulate immediately.
    clip->setModifiedState(pqProxy::MODIFIED);
    clip->setModifiedState(pqProxy::UNMODIFIED);
    pqSHYXCheckpointStore::Session other(directory, pqSHYXCheckpointStore::newFileName());
    QBuffer otherState;
    otherState.setData("other process state");
    otherState.open(QIODevice::ReadOnly);
    require(other.save(otherState, "Other1"), "other session fixture failed");
    const QString manualPath = directory.filePath("manual.pvsm");
    QFile manual(manualPath);
    require(manual.open(QIODevice::WriteOnly) && manual.write("manual") == 6, "manual state fixture failed");
    manual.close();
    QFile keep(directory.filePath("keep.txt"));
    require(keep.open(QIODevice::WriteOnly) && keep.write("keep") == 4, "non-state fixture failed");
    keep.close();
    QAction* clear = recovery->findChild<QAction*>("actionSHYXRecoveryClear");
    require(clear != nullptr, "Clear action missing");
    const auto actions = recovery->actions();
    const int clearIndex = actions.indexOf(clear);
    require(clearIndex > 0 && actions.at(clearIndex - 1)->text() == "Refresh", "Clear is not after Refresh");
    clear->trigger();
    QTimer::singleShot(700, &waitForSave, &QEventLoop::quit);
    waitForSave.exec();
    require(directory.entryList({ "*.pvsm" }, QDir::Files).isEmpty(), "Clear left or recreated state files");
    require(QFileInfo::exists(keep.fileName()) && QFileInfo::exists(pqSHYXCheckpointStore::lockPath(other.path())),
      "Clear removed a non-state file or live lock");
    bool emptyListed = false;
    for (QAction* action : recovery->actions())
      if (action->text() == "No .pvsm files in the temp folder") emptyListed = true;
    require(emptyListed, "Clear did not refresh the menu");

    require(builder->createSource("sources", "CylinderSource", server) != nullptr, "save after Clear failed");
    const auto resumed = directory.entryList({ "shyx_checkpoint_*.pvsm" }, QDir::Files);
    require(resumed.size() == 1 && resumed.front().endsWith("_Cylinder1.pvsm"), "auto-save did not resume after Clear");
    otherState.seek(0);
    require(other.save(otherState, "Other1"), "other session recreation failed");
    require(manual.open(QIODevice::WriteOnly) && manual.write("manual") == 6, "manual recreation failed");
    manual.close();
    QTimer::singleShot(0, &app, &QCoreApplication::quit);
    app.exec(); // Exercise the real normal-exit signal while the plugin is still alive.
    require(!QFileInfo::exists(directory.filePath(resumed.front())), "normal exit left its checkpoint");
    require(QFileInfo::exists(other.path()) && QFileInfo::exists(manualPath), "normal exit removed other state files");
    clip->setModifiedState(pqProxy::MODIFIED);
    clip->setModifiedState(pqProxy::UNMODIFIED);
    QTimer::singleShot(700, &waitForSave, &QEventLoop::quit);
    waitForSave.exec();
    require(directory.entryList({ "*.pvsm" }, QDir::Files).size() == 2, "shutdown recreated its checkpoint");
    std::cout << "CHECKPOINT_PLUGIN_PASS: node suffix, Clear ordering/scope, pending-save cancellation, resumed saving and normal-exit cleanup\n";
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
  pqCoreUtilities::setMainWidget(nullptr);
  return 0;
}
