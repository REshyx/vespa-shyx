#ifndef pqSHYXCheckpointAutoStart_h
#define pqSHYXCheckpointAutoStart_h

#include <QObject>
#include <QString>
#include <memory>

namespace pqSHYXCheckpointStore
{
class Session;
}

class QTimer;
class pqPipelineSource;
class pqServerManagerModelItem;

/**
 * Keeps one session-specific checkpoint in %TEMP% current so File -> Recovery
 * always has a recent state to fall back to without overwriting other instances.
 *
 * Writes happen:
 *  - when a pipeline source switches to MODIFIED, i.e. on the first pending
 *    change of an Apply cycle. pqPropertyWidget keeps such edits in the
 *    unchecked SM values; SaveXMLState serializes the checked values, so the
 *    checkpoint contains the parameters of the last successful Apply, not the
 *    ones that are about to run.
 *  - when the GUI creates a source, filter or reader (pqObjectBuilder);
 *  - shortly after an Apply finishes (a proxy becomes UNMODIFIED) and shortly
 *    after a state file is loaded, so the checkpoint follows successful work
 *    and the first Apply of a session is covered as well.
 *
 * The filename suffix identifies the pipeline node that last triggered a save
 * (LoadedState after loading a state); it still contains the entire pipeline.
 * One file per process is kept: a complete state is staged in a unique temporary file, then
 * QSaveFile atomically replaces the checkpoint (direct-write fallback disabled).
 * A failed save or replacement preserves the previous checkpoint. Writes are skipped while a state file is loading
 * and when the user unchecks Auto-save checkpoint in File -> Recovery.
 * Every successful write posts a short "checkpoint saved" notice on the SHYX
 * status chip (pqSHYXStatusNotifier).
 * Old inactive checkpoints are removed after successful writes and on shutdown
 * to retain at most 10 files. Live instances are never pruned, so more than 10
 * simultaneous instances can temporarily exceed this limit.
 * Normal shutdown deletes this process's checkpoint; crashes leave it for recovery.
 *
 * Client-side only: no Server Manager proxy, no VTK module.
 */
class pqSHYXCheckpointAutoStart : public QObject
{
  Q_OBJECT
  typedef QObject Superclass;

public:
  explicit pqSHYXCheckpointAutoStart(QObject* parent = nullptr);
  ~pqSHYXCheckpointAutoStart() override;

  void onStartup();
  void onShutdown();

  /// This process's checkpoint file name inside the OS temp folder.
  static QString checkpointFileName();

  /// Setting shared with the File -> Recovery toggle (QSettings).
  static bool autoSaveEnabled();
  static void setAutoSaveEnabled(bool enabled);

  /// Cancel the queued save when Recovery -> Clear removes the existing states.
  static void cancelPendingCheckpoint();

private Q_SLOTS:
  void install();
  void onModifiedStateChanged(pqServerManagerModelItem* item);
  void onCreated(pqPipelineSource* source);
  void onStateLoaded();
  void writeCheckpoint();

private:
  Q_DISABLE_COPY(pqSHYXCheckpointAutoStart)

  /// Write after a short delay, so an Apply / state load can finish first.
  void scheduleCheckpoint();

  QTimer* SaveTimer = nullptr;
  bool Writing = false;
  bool ShuttingDown = false;
  QString ContextName = QStringLiteral("Pipeline");
  std::unique_ptr<pqSHYXCheckpointStore::Session> CheckpointSession;
};

#endif
