#ifndef pqSHYXRenderFramesViewFrameActions_h
#define pqSHYXRenderFramesViewFrameActions_h

#include "pqViewFrameActionsInterface.h"

#include <QObject>

class pqViewFrame;
class pqView;

/**
 * Adds a "Render time steps" button to every RenderView title bar, placed just
 * before the interaction-mode button.
 *
 * The button saves the current state to a temporary .pvsm and starts N headless
 * pvpython workers that replay that state and write PNG frames in parallel
 * (scripts/render_state_frames.py, embedded in the plugin resources).
 */
class pqSHYXRenderFramesViewFrameActions : public QObject, public pqViewFrameActionsInterface
{
  Q_OBJECT
  Q_INTERFACES(pqViewFrameActionsInterface)
  typedef QObject Superclass;

public:
  explicit pqSHYXRenderFramesViewFrameActions(QObject* parent = nullptr);
  ~pqSHYXRenderFramesViewFrameActions() override;

  void frameConnected(pqViewFrame* frame, pqView* view) override;

  /** Patch RenderViews whose frames were created before this interface was registered. */
  void installOnExistingViews();

private:
  Q_DISABLE_COPY(pqSHYXRenderFramesViewFrameActions)
};

#endif
