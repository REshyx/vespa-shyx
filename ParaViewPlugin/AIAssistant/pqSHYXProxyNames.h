#ifndef pqSHYXProxyNames_h
#define pqSHYXProxyNames_h

#include <QString>
#include <vtkSMPropertyIterator.h>
#include <vtkSMProxy.h>

namespace pqSHYXProxyNames
{
// Match paraview.make_name_valid for the modern (>=3.5) Python API.
inline QString pythonIdentifier(const QString& label)
{
  QString result;
  for (const QChar c : label)
  {
    const auto u = c.unicode();
    if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
        (u >= '0' && u <= '9') || u == '_')
    {
      result += c;
    }
  }
  if (!result.isEmpty())
  {
    const auto first = result.front().unicode();
    if (!((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z')))
    {
      result.prepend(QLatin1Char('a'));
    }
  }
  return result;
}

inline QString constructor(vtkSMProxy* proxy)
{
  if (!proxy)
  {
    return {};
  }
  const char* name = proxy->GetXMLLabel();
  if (!name || !name[0])
  {
    name = proxy->GetXMLName();
  }
  return pythonIdentifier(QString::fromUtf8(name ? name : ""));
}

inline QString property(vtkSMPropertyIterator* iterator)
{
  // GetPropertyLabel preserves exposed names on representation subproxies.
  const char* label = iterator ? iterator->GetPropertyLabel() : nullptr;
  return pythonIdentifier(QString::fromUtf8(label ? label : ""));
}

inline QString displayName(const QString& xml)
{
  if (xml == QLatin1String("PulseGlyphRepresentation")) return QStringLiteral("Pulse Glyphs");
  if (xml == QLatin1String("AnimatedStreamlineRepresentation")) return QStringLiteral("Animated Streamline");
  if (xml == QLatin1String("PointLabelRepresentation")) return QStringLiteral("Point Label");
  if (xml == QLatin1String("HologramRepresentation")) return QStringLiteral("Hologram");
  if (xml == QLatin1String("SHYXGraphRepresentation")) return QStringLiteral("Graph");
  return {};
}

inline bool isDisplayProperty(const QString& name)
{
  return name.startsWith(QLatin1String("PG_")) || name.startsWith(QLatin1String("AS_")) ||
    name.startsWith(QLatin1String("PL_")) || name.startsWith(QLatin1String("HG_")) ||
    name.startsWith(QLatin1String("GR_"));
}
}
#endif
