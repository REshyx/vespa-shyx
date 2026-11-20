#include "Recovery/pqSHYXAtomicFile.h"
#include "Recovery/pqSHYXCheckpointStore.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <iostream>
#include <memory>
#include <vector>

namespace
{
bool check(bool condition, const char* message)
{
  if (!condition) std::cerr << message << '\n';
  return condition;
}

bool writeState(const QString& path, const QByteArray& state, int ageSeconds = 0)
{
  QBuffer source;
  source.setData(state);
  source.open(QIODevice::ReadOnly);
  if (!pqSHYXAtomicFile::replaceFrom(source, path)) return false;
  QFile file(path);
  return file.open(QIODevice::ReadWrite) && file.setFileTime(
    QDateTime::currentDateTimeUtc().addSecs(-ageSeconds), QFileDevice::FileModificationTime);
}

QByteArray contents(const QString& path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int checkpointCount(const QDir& directory)
{
  int count = 0;
  for (const QString& name : directory.entryList(QDir::Files))
  {
    if (pqSHYXCheckpointStore::isCheckpoint(name)) ++count;
  }
  return count;
}

bool startChild(QProcess& child, const QString& directory, QString& path)
{
  child.start(QCoreApplication::applicationFilePath(), { "--hold", directory });
  if (!child.waitForStarted(5000) || !child.waitForReadyRead(5000)) return false;
  path = QString::fromUtf8(child.readLine()).trimmed();
  return QFileInfo::exists(path);
}

void stopChild(QProcess& child, bool crash)
{
  if (crash) child.kill();
  else child.write("exit\n");
  child.waitForFinished(5000);
}
}

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);
  using namespace pqSHYXCheckpointStore;
  if (app.arguments().size() == 3 && app.arguments().at(1) == "--hold")
  {
    Session session(QDir(app.arguments().at(2)));
    QBuffer state;
    state.setData("child state");
    state.open(QIODevice::ReadOnly);
    if (!session.save(state, QStringLiteral("Clip1")) ||
        !writeState(session.path(), "child state", 500)) return 1;
    std::cout << session.path().toUtf8().constData() << std::endl;
    std::string command;
    std::getline(std::cin, command);
    return session.remove() ? 0 : 1;
  }

  QTemporaryDir temp;
  if (!check(temp.isValid(), "temporary directory failed")) return 1;
  const QDir directory(temp.path());
  Session first(directory, newFileName());
  Session second(directory, newFileName());
  if (!check(first.path() != second.path(), "session names collided") ||
      !check(currentFileName() == currentFileName(), "current process name changed") ||
      !check(first.acquire() && second.acquire(), "session locks failed") ||
      !check(writeState(first.path(), "first") && writeState(second.path(), "second"), "writes failed") ||
      !check(writeState(first.path(), "first updated"), "session update failed") ||
      !check(contents(second.path()) == "second", "one session overwrote another") ||
      !check(checkpointCount(directory) == 2, "session update created history")) return 1;

  const QString original = first.path();
  QBuffer state;
  state.setData("named state");
  state.open(QIODevice::ReadOnly);
  if (!check(first.save(state, QStringLiteral("Clip1")), "named save failed") ||
      !check(first.path().endsWith("_Clip1.pvsm") && isCheckpoint(QFileInfo(first.path()).fileName()),
             "node suffix missing or not recognized") ||
      !check(!QFileInfo::exists(original) && checkpointCount(directory) == 2,
             "renaming left checkpoint history") ||
      !check(lockPath(first.path()) == original + ".lock", "node suffix changed session lock")) return 1;
  const QString named = first.path();
  QBuffer broken; // Closed device: replacement must fail without losing the old file/name.
  if (!check(!first.save(broken, "Cone1"), "failed input was accepted") ||
      !check(first.path() == named && contents(named) == "named state" && checkpointCount(directory) == 2,
             "failed renamed save destroyed previous checkpoint")) return 1;
#ifdef Q_OS_WIN
  state.seek(0);
  if (!check(first.save(state, "clip1") && contents(first.path()) == "named state" &&
               checkpointCount(directory) == 2, "case-only rename removed the checkpoint")) return 1;
#endif
  state.seek(0);
  if (!check(first.save(state, QStringLiteral("血管 / Remesh:1?*")), "custom node save failed") ||
      !check(first.path().endsWith(QStringLiteral("_血管_Remesh_1.pvsm")) &&
               isCheckpoint(QFileInfo(first.path()).fileName()), "custom node suffix is unsafe") ||
      !check(!QFileInfo::exists(named) && checkpointCount(directory) == 2, "custom save left history") ||
      !check(contextSuffix(QString(200, 'a')).size() == 64 && contextSuffix("../:*?") == "Pipeline",
             "filename bounds or empty fallback failed")) return 1;

  QProcess childA;
  QProcess childB;
  QString pathA;
  QString pathB;
  if (!check(startChild(childA, temp.path(), pathA) && startChild(childB, temp.path(), pathB),
             "child processes failed") ||
      !check(pathA != pathB && pathA != first.path(), "process names collided")) return 1;

  const QString manual = directory.filePath("shyx_checkpoint_manual.pvsm");
  const QString unrelated = directory.filePath("user_saved.pvsm");
  if (!check(writeState(manual, "manual") && writeState(unrelated, "user"), "manual files failed")) return 1;
  QStringList oldFiles;
  for (int i = 0; i < 12; ++i)
  {
    const QString base = newFileName();
    const QString path = directory.filePath(i % 2 == 0
      ? base.chopped(5) + QStringLiteral("_Remesh1.pvsm") : base);
    if (!check(writeState(path, "old", 400 - i * 10), "old checkpoint failed")) return 1;
    oldFiles.append(path);
  }
  const QString legacy = directory.filePath("shyx_checkpoint.pvsm");
  if (!check(writeState(legacy, "legacy", 1000), "legacy checkpoint failed")) return 1;
  prune(directory);
  if (!check(checkpointCount(directory) == MaximumFiles, "retention did not keep 10") ||
      !check(!QFileInfo::exists(legacy) && !QFileInfo::exists(oldFiles.at(5)) &&
               QFileInfo::exists(oldFiles.at(6)), "retention did not prune oldest inactive states") ||
      !check(contents(pathA) == "child state" && contents(pathB) == "child state",
             "cleanup deleted a live process's older state") ||
      !check(contents(manual) == "manual" && contents(unrelated) == "user", "cleanup touched manual states")) return 1;

  // Normal exit removes the state while locked; a crash leaves state and stale lock.
  stopChild(childA, false);
  stopChild(childB, true);
  if (!check(!QFileInfo::exists(pathA), "normal exit left its checkpoint") ||
      !check(contents(pathB) == "child state", "crash lost its recovery checkpoint") ||
      !check(contents(first.path()) == "named state", "normal exit removed another session")) return 1;
  const QString replacementA = directory.filePath(newFileName());
  const QString replacementB = directory.filePath(newFileName());
  if (!check(writeState(replacementA, "new") && writeState(replacementB, "new"), "new states failed")) return 1;
  prune(directory);
  if (!check(checkpointCount(directory) == MaximumFiles, "post-exit retention failed") ||
      !check(!QFileInfo::exists(pathA) && !QFileInfo::exists(pathB),
             "exited/crashed process locks prevented cleanup")) return 1;

  // More than 10 live instances must keep all their recovery states.
  QTemporaryDir crowdedTemp;
  const QDir crowded(crowdedTemp.path());
  std::vector<std::unique_ptr<Session>> live;
  for (int i = 0; i < 11; ++i)
  {
    auto session = std::make_unique<Session>(crowded, newFileName());
    if (!check(session->acquire() && writeState(session->path(), "live", 100 - i), "live state failed")) return 1;
    live.push_back(std::move(session));
  }
  prune(crowded);
  if (!check(checkpointCount(crowded) == 11, "cleanup removed a running instance")) return 1;
  const QString oldest = live.front()->path();
  live.erase(live.begin());
  prune(crowded);
  if (!check(checkpointCount(crowded) == MaximumFiles && !QFileInfo::exists(oldest),
             "retention did not resume after a live instance exited")) return 1;

  const QString keep = crowded.filePath("keep.txt");
  const QString nested = crowded.filePath("nested");
  if (!check(writeState(crowded.filePath("manual.pvsm"), "manual") &&
               writeState(keep, "keep") && crowded.mkdir("nested") &&
               writeState(QDir(nested).filePath("nested.pvsm"), "nested"), "clear fixtures failed")) return 1;
  const QString livePath = live.front()->path();
  const auto cleared = clear(crowded);
  if (!check(cleared.Removed == MaximumFiles + 1 && cleared.Failed.isEmpty(), "clear did not remove all states") ||
      !check(crowded.entryList({ "*.pvsm" }, QDir::Files).isEmpty(), "clear left top-level state files") ||
      !check(QFileInfo::exists(lockPath(livePath)), "clear removed an active session lock") ||
      !check(contents(keep) == "keep" && contents(QDir(nested).filePath("nested.pvsm")) == "nested",
             "clear touched other file types or nested folders") ||
      !check(writeState(livePath, "resumed"), "save after clear failed") ||
      !check(live.front()->remove() && !QFileInfo::exists(livePath), "normal cleanup after clear failed")) return 1;
  std::cout << "PASS node names, process isolation, normal exit removal, crash recovery, clear-all scope and retention\n";
  return 0;
}
