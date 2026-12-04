#include "pqSHYXDyeSourceWidget.h"

#include "pqCoreUtilities.h"
#include "pqPropertiesPanel.h"
#include "pqRenderView.h"
#include "pqView.h"

#include "vtkCommand.h"
#include "vtkEventQtSlotConnect.h"
#include "vtkProperty.h"
#include "vtkRenderWindow.h"
#include "vtkRenderWindowInteractor.h"
#include "vtkSMRenderViewProxy.h"
#include "vtkSMProperty.h"
#include "vtkSMPropertyHelper.h"
#include "vtkSMProxy.h"
#include "vtkSphereRepresentation.h"
#include "vtkSphereWidget2.h"

#include <QCheckBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace
{
/// vtkSphereRepresentation draws three independent props; styling only one leaves
/// the others at their defaults, which reads as a half-drawn sphere.
void StyleRepresentation(vtkSphereRepresentation* representation)
{
  for (vtkProperty* property :
    { representation->GetSphereProperty(), representation->GetSelectedSphereProperty() })
  {
    if (property)
    {
      property->SetColor(0.95, 0.85, 0.25);
      property->SetOpacity(0.20);
    }
  }
  if (vtkProperty* handle = representation->GetHandleProperty())
  {
    handle->SetColor(1.0, 0.86, 0.20);
    handle->SetOpacity(1.0);
  }
}

/// SetCenter() rewrites the radius from the handle distance, so the radius has to
/// be restored afterwards.
void SetCenterKeepingRadius(vtkSphereRepresentation* representation, const double center[3],
  double radius)
{
  double value[3] = { center[0], center[1], center[2] };
  representation->SetCenter(value);
  representation->SetRadius(radius);
}

/// Reads the injection sphere out of the panel. `staged` picks the unchecked values,
/// which are the panel's draft slot: what a drag into the view or a number typed into
/// the Source Center / Source Radius rows stages until Apply. They mirror the checked
/// (applied) values while nothing is staged, so the staged read is always the sphere
/// the user sees, and neither read marks the node dirty.
void ReadSource(vtkSMProxy* proxy, bool staged, double center[3], double* radius)
{
  vtkSMPropertyHelper centerProperty(proxy, "SourceCenter");
  centerProperty.SetUseUnchecked(staged);
  if (centerProperty.GetNumberOfElements() == 3)
  {
    centerProperty.Get(center, 3);
  }
  vtkSMPropertyHelper radiusProperty(proxy, "SourceRadius");
  radiusProperty.SetUseUnchecked(staged);
  if (radiusProperty.GetNumberOfElements() > 0)
  {
    *radius = radiusProperty.GetAsDouble();
  }
}

/// A click on the ball that does not move it must not light Apply. Both spheres come
/// from this widget, so the tolerance only absorbs the centre/radius round trip inside
/// vtkSphereRepresentation (its radius is re-derived from the handle distance).
bool SameSphere(const double center[3], double radius, const double other[3], double otherRadius)
{
  const double epsilon = 1e-9 * std::max({ 1.0, std::fabs(radius), std::fabs(otherRadius) });
  return std::fabs(center[0] - other[0]) <= epsilon && std::fabs(center[1] - other[1]) <= epsilon &&
    std::fabs(center[2] - other[2]) <= epsilon && std::fabs(radius - otherRadius) <= epsilon;
}
}

//------------------------------------------------------------------------------
pqSHYXDyeSourceWidget::pqSHYXDyeSourceWidget(
  vtkSMProxy* proxy, vtkSMProperty* property, QWidget* parent)
  : Superclass(proxy, parent)
{
  (void)property;

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, pqPropertiesPanel::suggestedMargin(), 0);

  this->Visible = new QCheckBox(tr("Show injection sphere in the view"), this);
  this->Visible->setToolTip(
    tr("Drag the ball to move the injection point, right-drag to resize it.\n"
       "Letting go stages the new sphere and lights up Apply; the transport is only "
       "re-run when you press it."));
  layout->addWidget(this->Visible);

  this->Representation = vtkSphereRepresentation::New();
  this->Representation->SetThetaResolution(32);
  this->Representation->SetPhiResolution(16);
  // vtkSphereRepresentation draws three independent handle props: the ball on the
  // surface (HandleVisibility), the radius line from the centre to that ball
  // (RadialLine) and the "R = ... Theta = ... Phi = ..." label at it (HandleText).
  // RadialLine and HandleText default to ON, so switching off the ball alone still
  // leaves a radius line and a string of numbers lying over the mesh. Turn all three
  // off: a plain ball. The radius is edited in Source Radius, and right-drag still
  // scales the ball.
  this->Representation->HandleVisibilityOff();
  this->Representation->RadialLineOff();
  this->Representation->HandleTextOff();
  StyleRepresentation(this->Representation);

  this->Widget = vtkSphereWidget2::New();
  this->Widget->SetRepresentation(this->Representation);
  this->Widget->SetEnabled(false);

  this->Connections = vtkEventQtSlotConnect::New();
  this->Connections->Connect(this->Widget, vtkCommand::EndInteractionEvent, this, SLOT(pushToProperties()));
  this->Connections->Connect(this->Widget, vtkCommand::EnableEvent, this, SLOT(pullFromProperties()));

  this->connect(this->Visible, SIGNAL(toggled(bool)), this, SLOT(toggleWidget(bool)));

  // pqPropertyWidget has no propertyChanged() signal (connecting to it only printed
  // "No such signal"); follow the server-side values instead, so a value typed into
  // the panel -- or pushed by a script -- moves the sphere too. Both events matter:
  // a drag staged here and a number typed into the panel land in the unchecked
  // values, and only Apply (or a script) changes the checked ones.
  if (auto* center = proxy->GetProperty("SourceCenter"))
  {
    pqCoreUtilities::connect(center, vtkCommand::ModifiedEvent, this, SLOT(pullFromProperties()));
    pqCoreUtilities::connect(
      center, vtkCommand::UncheckedPropertyModifiedEvent, this, SLOT(pullFromProperties()));
  }
  if (auto* radius = proxy->GetProperty("SourceRadius"))
  {
    pqCoreUtilities::connect(radius, vtkCommand::ModifiedEvent, this, SLOT(pullFromProperties()));
    pqCoreUtilities::connect(
      radius, vtkCommand::UncheckedPropertyModifiedEvent, this, SLOT(pullFromProperties()));
  }

  this->pullFromProperties();
}

//------------------------------------------------------------------------------
pqSHYXDyeSourceWidget::~pqSHYXDyeSourceWidget()
{
  if (this->Widget)
  {
    this->Widget->SetEnabled(false);
  }
  if (this->Connections)
  {
    this->Connections->Delete();
  }
  if (this->Widget)
  {
    this->Widget->Delete();
  }
  if (this->Representation)
  {
    this->Representation->Delete();
  }
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::setView(pqView* view)
{
  this->Superclass::setView(view);
  this->attachInteractor();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::select()
{
  this->Superclass::select();
  // pullFromProperties() ends in updateWidgetEnabled(): the ball appears with the
  // panel, whatever the node's own visibility is.
  this->pullFromProperties();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::deselect()
{
  this->Superclass::deselect();
  this->updateWidgetEnabled();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::updateWidgetEnabled()
{
  if (!this->Widget || !this->Visible)
  {
    return;
  }
  // Same rule as ParaView's interactive widgets: the panel is active, the widget's
  // own toggle is on, and there is a view to draw in. The node's output being hidden
  // deliberately does not enter here -- that is exactly when the sphere is needed.
  // SetEnabled(1) reports an error and stays disabled without an interactor, so that
  // case is folded into the condition rather than discovered by VTK.
  const bool enabled = this->isSelected() && this->Visible->isChecked() &&
    this->Widget->GetInteractor() != nullptr;
  if ((this->Widget->GetEnabled() != 0) == enabled)
  {
    return;
  }
  this->Widget->SetEnabled(enabled ? 1 : 0);
  // pqView::render() only schedules the render, so this is safe to reach from
  // select()/deselect() as the panel switches between pipeline objects.
  if (pqView* view = this->view())
  {
    view->render();
  }
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::attachInteractor()
{
  if (!this->Widget)
  {
    return;
  }
  vtkRenderWindowInteractor* interactor = nullptr;
  if (auto* renderView = qobject_cast<pqRenderView*>(this->view()))
  {
    if (auto* viewProxy = renderView->getRenderViewProxy())
    {
      if (vtkRenderWindow* window = viewProxy->GetRenderWindow())
      {
        interactor = window->GetInteractor();
      }
    }
  }
  this->Widget->SetInteractor(interactor);
  this->toggleWidget(this->Visible->isChecked());
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::toggleWidget(bool visible)
{
  if (!this->Widget)
  {
    return;
  }
  vtkSMPropertyHelper visibleProperty(this->proxy(), "SourceWidgetVisible");
  if (visibleProperty.GetNumberOfElements() > 0 && visibleProperty.GetAsInt() != (visible ? 1 : 0))
  {
    visibleProperty.Set(visible ? 1 : 0);
    this->proxy()->UpdateVTKObjects();
  }
  // pullFromProperties() ends in updateWidgetEnabled(), which renders if the
  // widget actually turned on or off.
  this->pullFromProperties();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::pullFromProperties()
{
  if (!this->Representation)
  {
    return;
  }
  double center[3] = { 0.0, 0.0, 0.0 };
  double radius    = 1.0;
  ReadSource(this->proxy(), /*staged=*/true, center, &radius);
  SetCenterKeepingRadius(this->Representation, center, radius);

  vtkSMPropertyHelper visibleProperty(this->proxy(), "SourceWidgetVisible");
  const bool visible = visibleProperty.GetNumberOfElements() == 0 || visibleProperty.GetAsInt() != 0;
  if (this->Visible->isChecked() != visible)
  {
    const QSignalBlocker blocker(this->Visible);
    this->Visible->setChecked(visible);
  }
  this->updateWidgetEnabled();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::pushToProperties()
{
  if (!this->Representation || !this->Widget || !this->Widget->GetEnabled())
  {
    return;
  }
  double center[3] = { 0.0, 0.0, 0.0 };
  this->Representation->GetCenter(center);
  const double radius = this->Representation->GetRadius();

  double stagedCenter[3] = { 0.0, 0.0, 0.0 };
  double stagedRadius    = 1.0;
  ReadSource(this->proxy(), /*staged=*/true, stagedCenter, &stagedRadius);

  if (!SameSphere(center, radius, stagedCenter, stagedRadius))
  {
    // Stage the move for Apply instead of pushing it. UpdateVTKObjects() is what runs
    // the node: it marks this proxy modified, the render below then updates the node's
    // representation, and that re-executes the transport -- and a new source sphere
    // changes the parameter signature, so the whole frame cache is dropped and the
    // integration restarts. Writing the panel's draft (unchecked) values only lights
    // Apply; commitStagedSource() pushes them when Apply is pressed.
    vtkSMPropertyHelper centerOut(this->proxy(), "SourceCenter");
    centerOut.SetUseUnchecked(true);
    centerOut.Set(center, 3);
    vtkSMPropertyHelper radiusOut(this->proxy(), "SourceRadius");
    radiusOut.SetUseUnchecked(true);
    radiusOut.Set(radius);

    // Same signals ParaView's 3D widgets emit: changeAvailable marks the node MODIFIED
    // so the panel enables Apply (and Reset), changeFinished ends the edit.
    Q_EMIT this->changeAvailable();
    Q_EMIT this->changeFinished();
  }

  // Same move the streamline seed sphere, the End Clipper plane handles and the
  // vmtkcenterline extra inner seed point make: re-centre this view's rotation point on
  // what was just moved, so the next orbit/zoom turns around the injection sphere
  // instead of the old pivot. The camera is not touched -- pqRenderView's
  // CenterOfRotation only drives the camera manipulators and the centre-axes marker --
  // but synchronize the camera first: the proxy can still hold a camera from before the
  // last interactive orbit, and pushing that along with the pivot would move the view.
  if (auto* renderView = qobject_cast<pqRenderView*>(this->view()))
  {
    if (auto* viewProxy = renderView->getRenderViewProxy())
    {
      viewProxy->SynchronizeCameraProperties();
    }
    renderView->setCenterOfRotation(center);
    renderView->render();
  }
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::apply()
{
  this->commitStagedSource();
  this->Superclass::apply();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::reset()
{
  // Reset drops the panel's drafts; the ball has to go back with them.
  for (const char* name : { "SourceCenter", "SourceRadius" })
  {
    if (vtkSMProperty* property = this->proxy()->GetProperty(name))
    {
      property->ClearUncheckedElements();
    }
  }
  this->Superclass::reset();
  this->pullFromProperties();
}

//------------------------------------------------------------------------------
void pqSHYXDyeSourceWidget::commitStagedSource()
{
  // The panel's Source Center / Source Radius rows reach the node through their own
  // property links; copying the draft here as well keeps the placement independent of
  // those rows. UpdateVTKObjects() is the one call that re-runs the node, and Apply is
  // where it happens -- never on release.
  double stagedCenter[3] = { 0.0, 0.0, 0.0 };
  double stagedRadius    = 1.0;
  ReadSource(this->proxy(), /*staged=*/true, stagedCenter, &stagedRadius);

  double appliedCenter[3] = { 0.0, 0.0, 0.0 };
  double appliedRadius    = 1.0;
  ReadSource(this->proxy(), /*staged=*/false, appliedCenter, &appliedRadius);
  if (SameSphere(stagedCenter, stagedRadius, appliedCenter, appliedRadius))
  {
    return;
  }

  vtkSMPropertyHelper centerProperty(this->proxy(), "SourceCenter");
  centerProperty.Set(stagedCenter, 3);
  vtkSMPropertyHelper radiusProperty(this->proxy(), "SourceRadius");
  radiusProperty.Set(stagedRadius);
  this->proxy()->UpdateVTKObjects();
}
