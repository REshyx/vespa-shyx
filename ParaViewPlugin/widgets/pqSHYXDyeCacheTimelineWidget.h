#ifndef pqSHYXDyeCacheTimelineWidget_h
#define pqSHYXDyeCacheTimelineWidget_h

#include "pqPropertyWidget.h"

class pqSHYXDyeCacheTimelineCanvas;
class QTimer;

/**
 * Timeline of the dye frame cache: a tick per frame, a green block per cached
 * frame, and a playhead at the current animation time. Reading it tells you
 * where scrubbing is free (green) and where it costs a forward integration.
 * A text row above the bar prints what the resident frames hold against the
 * budget ("412 / 4096 MB"), read from the information-only CachedFrameMB property
 * and the CacheBudgetMB the budget row already holds; it sits above the blocks so a
 * full cache -- green at every frame -- cannot make the labels unreadable.
 *
 * The cached times come from the information-only CachedFrameTimes property,
 * which vtkSIDyeCacheTimelineProperty fills by asking the filter
 * (vtkSHYXDyeTransport::GetCachedFrameTimes) rather than through a vtkInformation
 * key, which cannot cross two separately compiled modules. The frame grid and the
 * playhead are client-side: the TimestepValues the filter advertises (so a
 * time-varying input keeps its own non-uniform grid), and the active animation
 * scene's time.
 *
 * Both information-only properties are refreshed by the same pull: ParaView only
 * re-pulls them when the panel is rebuilt (selection change, Apply, Reset), and
 * driving the transport with the time controls -- the normal way -- never rebuilds
 * the panel, so the client copies would stay empty and the bar would read "0 cached"
 * forever. This widget therefore pulls the proxy itself, once per pipeline update.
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
