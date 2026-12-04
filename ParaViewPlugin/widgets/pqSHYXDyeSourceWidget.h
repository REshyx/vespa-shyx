#ifndef pqSHYXDyeSourceWidget_h
#define pqSHYXDyeSourceWidget_h

#include "pqPropertyWidget.h"

#include <QPointer>

class QCheckBox;
class pqView;
class vtkEventQtSlotConnect;
class vtkSphereRepresentation;
class vtkSphereWidget2;

/**
 * Interactive injection sphere for SHYX Dye Transport.
 *
 * Mirrors the sphere branch of pqSHYXStreamlineSeedWidget: a client-side
 * vtkSphereWidget2 / vtkSphereRepresentation is created here (no server-manager
 * 3d_widget_representations proxy), attached to the active render view's
 * interactor, and its centre / radius are written into the node's SourceCenter /
 * SourceRadius on EndInteraction as *pending* (unchecked) values, so a drag only
 * lights up Apply. Pushing them (UpdateVTKObjects) is what re-runs the node -- the
 * render that follows the release would update the node's representation, and a
 * new source sphere changes the parameter signature, which drops the whole frame
 * cache and restarts the integration -- so apply() commits them instead, once, when
 * Apply is pressed. pullFromProperties reads the same pending values, so the ball
 * also follows a number typed into the panel before Apply.
 *
 * The release also moves the view's centre of rotation onto the ball, so the next
 * orbit turns around the injection point; the camera itself (position, focal point)
 * is left untouched, so the view does not jump.
 *
 * Visibility copies ParaView's own interactive widgets, whose rule is
 * `isSelected() && isWidgetVisible() && view()` (pqInteractivePropertyWidgetAbstract):
 * the ball is drawn while this node's panel is active and the checkbox is on, and it
 * does NOT depend on whether this node's output is displayed. A hidden dye result is
 * exactly when the sphere is needed to drag the source region into place; selecting
 * another pipeline object hides it through deselect().
 *
 * Attached through panel_widget="shyx_dye_source" on the SourceWidgetVisible
 * property, which is the checkbox state and keeps SourceCenter / SourceRadius
 * editable as ordinary rows.
 */
class pqSHYXDyeSourceWidget : public pqPropertyWidget
{
  Q_OBJECT
  typedef pqPropertyWidget Superclass;

public:
  pqSHYXDyeSourceWidget(vtkSMProxy* proxy, vtkSMProperty* property, QWidget* parent = nullptr);
  ~pqSHYXDyeSourceWidget() override;

  void setView(pqView* view) override;
  /// Called when this node's panel becomes active; shows the ball again.
  void select() override;
  /// Called when another pipeline object takes the panel; hides the ball.
  void deselect() override;
  /// Called by the panel's Apply: commits the staged sphere to the node.
  void apply() override;
  /// Called by the panel's Reset: drops the staged sphere.
  void reset() override;

private Q_SLOTS:
  void toggleWidget(bool visible);
  void pushToProperties();
  void pullFromProperties();

private:
  void attachInteractor();
  /// Enable the widget only when the panel is active, the checkbox is on and an
  /// interactor exists.
  void updateWidgetEnabled();
  /// Copies the staged (unchecked) centre / radius into the properties and pushes
  /// them, which is what makes the node re-run.
  void commitStagedSource();

  QCheckBox*               Visible = nullptr;
  vtkSphereRepresentation* Representation = nullptr;
  vtkSphereWidget2*        Widget = nullptr;
  vtkEventQtSlotConnect*   Connections = nullptr;
};

#endif
