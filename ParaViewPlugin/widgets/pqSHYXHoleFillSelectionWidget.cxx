#include "pqSHYXHoleFillSelectionWidget.h"

#include "pqSelectionInputWidget.h"
#include "vtkSMPropertyGroup.h"

#include <QCheckBox>
#include <QVBoxLayout>

namespace
{
class SelectionInputWidget : public pqSelectionInputWidget
{
public:
  using pqSelectionInputWidget::pqSelectionInputWidget;
  using pqSelectionInputWidget::copyActiveSelection;
};
}

pqSHYXHoleFillSelectionWidget::pqSHYXHoleFillSelectionWidget(
  vtkSMProxy* proxy, vtkSMPropertyGroup* group, QWidget* parent)
  : Superclass(proxy, group, parent)
{
  this->setShowLabel(false);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* useSelection = new QCheckBox(tr("Remove selection"), this);
  useSelection->setObjectName("UseSelection");
  useSelection->setToolTip(tr("Remove selected cells or points before opening detection. Checking this option copies the active selection. With Detect all openings off, remove and fill only this selected region; other openings stay unchanged. With detection on, remove first, then fill checked openings."));
  layout->addWidget(useSelection);
  auto* selection = new SelectionInputWidget(this);
  selection->setObjectName("Selection");
  this->SelectionWidget = selection;
  layout->addWidget(selection);

  this->addPropertyLink(useSelection, "checked", SIGNAL(toggled(bool)),
    group->GetProperty("UseSelection"));
  this->addPropertyLink(selection, "selection", SIGNAL(selectionChanged(pqSMProxy)),
    group->GetProperty("Selection"));
  connect(selection, &pqSelectionInputWidget::selectionChanged,
    this, &pqPropertyWidget::changeAvailable);
  connect(selection, &pqSelectionInputWidget::selectionChanged,
    this, &pqPropertyWidget::changeFinished);
  connect(useSelection, &QCheckBox::toggled, selection, &QWidget::setVisible);
  selection->setVisible(useSelection->isChecked());

  // clicked is user-only: Reset, state loading and panel construction must not
  // replace a saved selection with whatever is currently selected in the view.
  connect(useSelection, &QCheckBox::clicked, selection, [selection](bool checked) {
    if (checked)
    {
      selection->copyActiveSelection();
    }
  });
  this->setChangeAvailableAsChangeFinished(true);
}

void pqSHYXHoleFillSelectionWidget::apply()
{
  this->SelectionWidget->preAccept();
  this->Superclass::apply();
  this->SelectionWidget->postAccept();
}
