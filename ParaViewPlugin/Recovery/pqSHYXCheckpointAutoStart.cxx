#include "pqSHYXCheckpointAutoStart.h"
#include "pqSHYXAtomicFile.h"
#include "pqSHYXCheckpointStore.h"

#include "pqSHYXStatusNotifier.h"

#include "pqApplicationCore.h"
#include "pqObjectBuilder.h"
#include "pqPipelineSource.h"
#include "pqProxy.h"
#include "pqServer.h"
#include "pqServerManagerModel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSettings>
#include <QScopedValueRollback>
#include <QTemporaryFile>
#include <QTimer>

namespace
{
constexpr auto kSettingsGroup = "SHYX/Checkpoint";
constexpr auto kEnabledKey = "enabled";
// Let the load reaction finish rebuilding views before snapshotting. The
// previous checkpoint stays valid until then.
constexpr int kDeferredWriteDelayMs = 500;
QString currentCheckpointName;
QPointer<pqSHYXCheckpointAutoStart> checkpointInstance;

} // namespace

//-----------------------------------------------------------------------------
pqSHYXCheckpointAutoStart::pqSHYXCheckpointAutoStart(QObject* parent)
  : Superclass(parent)
{
  checkpointInstance = this;
  this->SaveTimer = new QTimer(this);
  this->SaveTimer->setSingleShot(true);
  this->SaveTimer->setInterval(kDeferredWriteDelayMs);
  QObject::connect(
    this->SaveTimer, &QTimer::timeout, this, &pqSHYXCheckpointAutoStart::writeCheckpoint);
}

//-----------------------------------------------------------------------------
pqSHYXCheckpointAutoStart::~pqSHYXCheckpointAutoStart()
{
  this->onShutdown();
}

//-----------------------------------------------------------------------------
QString pqSHYXCheckpointAutoStart::checkpointFileName()
{
  return currentCheckpointName.isEmpty()
    ? pqSHYXCheckpointStore::currentFileName() : currentCheckpointName;
}

//-----------------------------------------------------------------------------
bool pqSHYXCheckpointAutoStart::autoSaveEnabled()
{
  QSettings settings;
  settings.beginGroup(QString::fromLatin1(kSettingsGroup));
  return settings.value(QString::fromLatin1(kEnabledKey), true).toBool();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::setAutoSaveEnabled(bool enabled)
{
  QSettings settings;
  settings.beginGroup(QString::fromLatin1(kSettingsGroup));
  settings.setValue(QString::fromLatin1(kEnabledKey), enabled);
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::onStartup()
{
  this->ShuttingDown = false;
  QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
    &pqSHYXCheckpointAutoStart::onShutdown, Qt::UniqueConnection);
  if (pqApplicationCore* core = pqApplicationCore::instance())
  {
    // After the main window and the Server Manager model exist.
    QObject::connect(core, &pqApplicationCore::clientEnvironmentDone, this,
      &pqSHYXCheckpointAutoStart::install, Qt::UniqueConnection);
    QObject::connect(core, &pqApplicationCore::stateLoaded, this,
      &pqSHYXCheckpointAutoStart::onStateLoaded, Qt::UniqueConnection);
  }
  this->install();
  // The plugin can also be loaded from Tools -> Manage Plugins while the UI is
  // already up.
  QTimer::singleShot(0, this, &pqSHYXCheckpointAutoStart::install);
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::onShutdown()
{
  this->ShuttingDown = true;
  if (this->SaveTimer)
  {
    this->SaveTimer->stop();
  }
  this->Writing = false;
  if (this->CheckpointSession)
  {
    this->CheckpointSession->remove();
    this->CheckpointSession.reset();
    currentCheckpointName.clear();
    pqSHYXCheckpointStore::prune(QDir(QDir::tempPath()));
  }
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::cancelPendingCheckpoint()
{
  if (checkpointInstance) checkpointInstance->SaveTimer->stop();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::install()
{
  pqApplicationCore* core = pqApplicationCore::instance();
  if (!core || this->ShuttingDown)
  {
    return;
  }

  if (pqObjectBuilder* builder = core->getObjectBuilder())
  {
    QObject::connect(builder, &pqObjectBuilder::sourceCreated, this,
      &pqSHYXCheckpointAutoStart::onCreated, Qt::UniqueConnection);
    QObject::connect(builder, &pqObjectBuilder::filterCreated, this,
      &pqSHYXCheckpointAutoStart::onCreated, Qt::UniqueConnection);
  }

  if (pqServerManagerModel* model = core->getServerManagerModel())
  {
    QObject::connect(model, &pqServerManagerModel::modifiedStateChanged, this,
      &pqSHYXCheckpointAutoStart::onModifiedStateChanged, Qt::UniqueConnection);
  }
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::onModifiedStateChanged(pqServerManagerModelItem* item)
{
  auto* source = qobject_cast<pqPipelineSource*>(item);
  if (!source || this->Writing ||
    (pqApplicationCore::instance() && pqApplicationCore::instance()->isLoadingState()))
  {
    return;
  }

  if (source->modifiedState() == pqProxy::UNMODIFIED)
  {
    this->ContextName = source->getSMName();
    // Apply finished (pqApplyBehavior sets UNMODIFIED), including the first
    // apply of a newly created filter. Deferred so the new representations
    // created by the apply behavior are part of the snapshot.
    this->scheduleCheckpoint();
    return;
  }

  if (source->modifiedState() != pqProxy::MODIFIED)
  {
    return;
  }

  // Synchronous: this runs from pqPropertiesPanel::sourcePropertyChanged()
  // before changeFinished() starts the Apply (manual or auto). The edited
  // values still live in the unchecked SM properties here.
  this->ContextName = source->getSMName();
  this->writeCheckpoint();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::onCreated(pqPipelineSource* source)
{
  if (!source || this->Writing ||
    (pqApplicationCore::instance() && pqApplicationCore::instance()->isLoadingState()))
  {
    return;
  }
  // Before the auto-apply timer (or the user's Apply) gets a chance to run.
  this->ContextName = source->getSMName();
  this->writeCheckpoint();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::onStateLoaded()
{
  this->ContextName = QStringLiteral("LoadedState");
  this->scheduleCheckpoint();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::scheduleCheckpoint()
{
  if (this->ShuttingDown || !autoSaveEnabled())
  {
    return;
  }
  this->SaveTimer->start();
}

//-----------------------------------------------------------------------------
void pqSHYXCheckpointAutoStart::writeCheckpoint()
{
  if (this->ShuttingDown || this->Writing || !autoSaveEnabled())
  {
    return;
  }

  pqApplicationCore* core = pqApplicationCore::instance();
  if (!core || core->isLoadingState() || !core->getActiveServer())
  {
    return;
  }

  if (!this->CheckpointSession)
  {
    this->CheckpointSession =
      std::make_unique<pqSHYXCheckpointStore::Session>(QDir(QDir::tempPath()));
  }
  if (!this->CheckpointSession->acquire())
  {
    pqSHYXStatusNotifier::warning(tr("SHYX checkpoint: could not lock this session's state file."));
    return;
  }
  const QString path = this->CheckpointSession->path();
  QTemporaryFile staged(QDir::tempPath() + QStringLiteral("/shyx_checkpoint-XXXXXX.pvsm"));
  if (!staged.open())
  {
    pqSHYXStatusNotifier::warning(tr("SHYX checkpoint: could not create a temporary state file."));
    return;
  }
  const QString tmpPath = staged.fileName();
  staged.close();

  QScopedValueRollback<bool> writingGuard(this->Writing, true);
  const bool saved = core->saveState(tmpPath);

  if (!saved || !QFileInfo(tmpPath).isFile() || QFileInfo(tmpPath).size() <= 0)
  {
    pqSHYXStatusNotifier::warning(
      tr("SHYX checkpoint: could not write %1.").arg(QDir::toNativeSeparators(path)));
    return;
  }

  QFile source(tmpPath);
  QString error;
  if (!source.open(QIODevice::ReadOnly) ||
    !this->CheckpointSession->save(source, this->ContextName, &error))
  {
    pqSHYXStatusNotifier::warning(
      tr("SHYX checkpoint: could not replace %1: %2.")
        .arg(QDir::toNativeSeparators(path), error.isEmpty() ? source.errorString() : error));
    return;
  }

  currentCheckpointName = QFileInfo(this->CheckpointSession->path()).fileName();
  pqSHYXStatusNotifier::info(tr("checkpoint saved"));
  pqSHYXCheckpointStore::prune(QDir(QDir::tempPath()));
}
