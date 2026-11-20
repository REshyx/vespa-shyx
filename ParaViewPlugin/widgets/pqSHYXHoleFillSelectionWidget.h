#ifndef pqSHYXHoleFillSelectionWidget_h
#define pqSHYXHoleFillSelectionWidget_h

#include "pqPropertyGroupWidget.h"

class pqSelectionInputWidget;
class vtkSMPropertyGroup;

/** Copy the active selection only when the user checks Remove selection. */
class pqSHYXHoleFillSelectionWidget : public pqPropertyGroupWidget
{
  Q_OBJECT
  typedef pqPropertyGroupWidget Superclass;
public:
  pqSHYXHoleFillSelectionWidget(
    vtkSMProxy* proxy, vtkSMPropertyGroup* group, QWidget* parent = nullptr);
  void apply() override;
private:
  pqSelectionInputWidget* SelectionWidget = nullptr;
  Q_DISABLE_COPY(pqSHYXHoleFillSelectionWidget)
};
#endif
