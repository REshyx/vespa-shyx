#ifndef pqSHYXDyeCacheTimelineWidget_h
#define pqSHYXDyeCacheTimelineWidget_h

#include "pqPropertyWidget.h"

class pqSHYXDyeCacheTimelineCanvas;
class QTimer;

/**
 * Timeline of the dye frame cache: a tick per frame, a green block per cached
 * frame, and a playhead at the current animation time. Reading it tells you
 * where scrubbing is free (green) and where it costs a forward integration.
 *
 * The cached times come from the information-only CachedFrameTimes property,
 * which vtkSIDyeCacheTimelineProperty fills from the DyeCachedTimes output
 * information key. The frame grid and the playhead are client-side: the
 * TimestepValues the filter advertises (so a time-varying input keeps its own
 * non-uniform grid), and the active animation scene's time.
 *
 * CachedFrameTimes is information-only, and ParaView only re-pulls those when the
 * panel is rebuilt (selection change, Apply, Reset). Driving the transport with
 * the time controls -- the normal way -- never rebuilds the panel, so the client
 * copy would stay empty and the bar would read "0 cached" forever. This widget
 * therefore pulls the property itself, once per pipeline update.
 *
 * Attached through panel_widget="shyx_dye_cache_timeline" on that property.
 */
class pqSHYXDyeCacheTimelineWidget : public pqPropertyWidget
{
  Q_OBJECT
  typedef pqPropertyWidget Superclass;

public:
  pqSHYXDyeCacheTimelineWidget(vtkSMProxy* proxy, vtkSMProperty* property, QWidget* parent = nullptr);
  ~pqSHYXDyeCacheTimelineWidget() override;

private Q_SLOTS:
  /// Coalesce the many "something may have changed" signals into one pull.
  void scheduleRefresh();
  /// Pull CachedFrameTimes from the server, then repaint.
  void pull();
  /// Repaint from the client-side property values.
  void refresh();

private:
  pqSHYXDyeCacheTimelineCanvas* Canvas = nullptr;
  QTimer*                       RefreshTimer = nullptr;
  bool                          Pulling = false;
};

#endif
