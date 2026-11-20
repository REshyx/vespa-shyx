#ifndef pqSHYXCheckpointStore_h
#define pqSHYXCheckpointStore_h

#include "pqSHYXAtomicFile.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace pqSHYXCheckpointStore
{
constexpr int MaximumFiles = 10;

inline QString newFileName()
{
  return QStringLiteral("shyx_checkpoint_%1_%2_%3.pvsm")
    .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")))
    .arg(QCoreApplication::applicationPid())
    .arg(QUuid::createUuid().toString(QUuid::Id128));
}

// One stable identity for this ParaView process (before the changing node suffix).
inline const QString& currentFileName()
{
  static const QString name = newFileName();
  return name;
}

inline QRegularExpressionMatch checkpointMatch(const QString& fileName)
{
  static const QRegularExpression pattern(QStringLiteral(
    "^(shyx_checkpoint_[0-9]{8}_[0-9]{6}_[0-9]{3}_[0-9]+_[0-9a-f]{32})"
    "(?:_[\\p{L}\\p{N}._-]{1,64})?\\.pvsm$"));
  return pattern.match(fileName);
}

inline QString contextSuffix(QString label)
{
  // Portable file names, including user-defined Chinese pipeline names.
  label.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}._-]+")), QStringLiteral("_"));
  label = label.left(64);
  if (!label.isEmpty() && label.back().isHighSurrogate()) label.chop(1);
  label.remove(QRegularExpression(QStringLiteral("^[._-]+|[._-]+$")));
  return label.isEmpty() ? QStringLiteral("Pipeline") : label;
}

inline QString lockPath(const QString& path)
{
  const QFileInfo info(path);
  const auto match = checkpointMatch(info.fileName());
  // The lock follows the stable process identity, independent of its node suffix.
  // Unsuffixed checkpoints retain the original <path>.lock convention.
  return match.hasMatch()
    ? info.dir().filePath(match.captured(1) + QStringLiteral(".pvsm.lock"))
    : path + QStringLiteral(".lock");
}

inline bool isCheckpoint(const QString& fileName)
{
  // Include the previous shared checkpoint in retention, and keep it loadable.
  if (fileName == QLatin1String("shyx_checkpoint.pvsm"))
  {
    return true;
  }
  return checkpointMatch(fileName).hasMatch();
}

// Hold this lock from before the first write until shutdown. Disabling the
// age timeout keeps even an idle live process protected; QLockFile can still
// recover locks left by a crashed process.
class Session
{
public:
  explicit Session(const QDir& directory, const QString& fileName = currentFileName())
    : Path(directory.filePath(fileName))
    , BasePath(this->Path)
    , Lock(lockPath(this->Path))
  {
    this->Lock.setStaleLockTime(0);
  }

  bool acquire() { return this->Lock.isLocked() || this->Lock.tryLock(0); }
  QString path() const { return this->Path; }

  // Delete while still holding our lock, before releasing the session on a clean exit.
  bool remove()
  {
    return this->Lock.isLocked() &&
      (!QFileInfo::exists(this->Path) || QFile::remove(this->Path));
  }

  bool save(QIODevice& source, const QString& context, QString* error = nullptr)
  {
    if (!this->acquire())
    {
      if (error) *error = this->Lock.error() == QLockFile::LockFailedError
        ? QStringLiteral("Session checkpoint is locked.") : QStringLiteral("Could not lock checkpoint.");
      return false;
    }
    const QFileInfo base(this->BasePath);
    const QString next = base.dir().filePath(
      base.completeBaseName() + QLatin1Char('_') + contextSuffix(context) + QStringLiteral(".pvsm"));
    if (!pqSHYXAtomicFile::replaceFrom(source, next, error)) return false;
    // Publish a complete replacement before removing the old named checkpoint.
#ifdef Q_OS_WIN
    const bool samePath = next.compare(this->Path, Qt::CaseInsensitive) == 0;
#else
    const bool samePath = next == this->Path;
#endif
    if (!samePath) QFile::remove(this->Path);
    this->Path = next;
    return true;
  }

private:
  QString Path;
  QString BasePath;
  QLockFile Lock;
};

struct ClearResult
{
  int Removed = 0;
  QStringList Failed;
};

// Explicit user action: clear all states listed by Recovery, including manual
// files and active checkpoints. Keep session locks so future saves stay protected.
inline ClearResult clear(const QDir& directory)
{
  ClearResult result;
  const auto files = directory.entryInfoList(
    QStringList() << QStringLiteral("*.pvsm"), QDir::Files, QDir::NoSort);
  for (const QFileInfo& file : files)
  {
    if (QFile::remove(file.absoluteFilePath())) ++result.Removed;
    else result.Failed.append(file.fileName());
  }
  return result;
}

inline void prune(const QDir& directory)
{
  // Serialize cleanups so concurrent ParaView saves cannot over-prune.
  QLockFile cleanupLock(directory.filePath(QStringLiteral(".shyx_checkpoint_cleanup.lock")));
  cleanupLock.setStaleLockTime(0);
  if (!cleanupLock.tryLock(0))
  {
    return;
  }

  QFileInfoList files;
  const auto candidates = directory.entryInfoList(
    QStringList() << QStringLiteral("shyx_checkpoint*.pvsm"), QDir::Files, QDir::NoSort);
  for (const QFileInfo& info : candidates)
  {
    if (!info.isSymLink() && isCheckpoint(info.fileName()))
    {
      files.append(info);
    }
  }
  std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
    if (a.lastModified() != b.lastModified())
    {
      return a.lastModified() < b.lastModified();
    }
    return a.fileName() < b.fileName();
  });

  int remaining = files.size();
  for (const QFileInfo& info : files)
  {
    if (remaining <= MaximumFiles)
    {
      break;
    }
    QLockFile sessionLock(lockPath(info.absoluteFilePath()));
    sessionLock.setStaleLockTime(0);
    if (sessionLock.tryLock(0) && QFile::remove(info.absoluteFilePath()))
    {
      --remaining;
    }
  }
}
}

#endif
