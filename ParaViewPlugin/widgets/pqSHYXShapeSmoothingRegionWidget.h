#ifndef pqSHYXShapeSmoothingRegionWidget_h
#define pqSHYXShapeSmoothingRegionWidget_h

#include "pqPropertyGroupWidget.h"

class pqSelectionInputWidget;
class vtkSMPropertyGroup;

/** Smoothing region controls that copy the active selection on user activation. */
class pqSHYXShapeSmoothingRegionWidget : public pqPropertyGroupWidget
{
  Q_OBJECT
  typedef pqPropertyGroupWidget Superclass;

public:
  pqSHYXShapeSmoothingRegionWidget(
    vtkSMProxy* proxy, vtkSMPropertyGroup* group, QWidget* parent = nullptr);
  void apply() override;

private:
  pqSelectionInputWidget* SelectionWidget = nullptr;

  Q_DISABLE_COPY(pqSHYXShapeSmoothingRegionWidget)
};

#endif
