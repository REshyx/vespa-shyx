#ifndef pqSHYXAtomicFile_h
#define pqSHYXAtomicFile_h

#include <QIODevice>
#include <QSaveFile>
#include <QString>

namespace pqSHYXAtomicFile
{
// QSaveFile commits by replacing the destination with a sibling temporary
// file. Disabling its direct-write fallback preserves the old checkpoint on
// open, read, write, or commit failure.
inline bool replaceFrom(QIODevice& source, const QString& path, QString* error = nullptr)
{
  QSaveFile destination(path);
  destination.setDirectWriteFallback(false);
  if (!destination.open(QIODevice::WriteOnly))
  {
    if (error) *error = destination.errorString();
    return false;
  }
  char buffer[64 * 1024];
  for (;;)
  {
    const qint64 count = source.read(buffer, sizeof(buffer));
    if (count < 0 || (count == 0 && !source.atEnd()))
    {
      if (error) *error = source.errorString();
      destination.cancelWriting();
      return false;
    }
    if (count == 0) break;
    qint64 offset = 0;
    while (offset < count)
    {
      const qint64 written = destination.write(buffer + offset, count - offset);
      if (written <= 0)
      {
        if (error) *error = destination.errorString();
        destination.cancelWriting();
        return false;
      }
      offset += written;
    }
  }
  if (!destination.commit())
  {
    if (error) *error = destination.errorString();
    return false;
  }
  return true;
}
}
#endif
