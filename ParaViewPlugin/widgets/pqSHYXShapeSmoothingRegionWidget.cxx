#include "pqSHYXShapeSmoothingRegionWidget.h"

#include "pqSelectionInputWidget.h"
#include "vtkSMPropertyGroup.h"

#include <QComboBox>
#include <QFormLayout>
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

pqSHYXShapeSmoothingRegionWidget::pqSHYXShapeSmoothingRegionWidget(
  vtkSMProxy* proxy, vtkSMPropertyGroup* group, QWidget* parent)
  : Superclass(proxy, group, parent)
{
  this->setShowLabel(false);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  auto* region = new QComboBox(this);
  region->setObjectName("SmoothingRegion");
  auto* form = new QFormLayout;
  form->addRow(tr("Smoothing Region"), region);
  layout->addLayout(form);

  auto* selection = new SelectionInputWidget(this);
  selection->setObjectName("Selection");
  this->SelectionWidget = selection;
  layout->addWidget(selection);

  this->addPropertyLink(region, "SmoothingRegion");
  this->addPropertyLink(selection, "selection", SIGNAL(selectionChanged(pqSMProxy)),
    this->propertyGroup()->GetProperty("Selection"));
  QObject::connect(selection, &pqSelectionInputWidget::selectionChanged,
    this, &pqPropertyWidget::changeAvailable);
  QObject::connect(selection, &pqSelectionInputWidget::selectionChanged,
    this, &pqPropertyWidget::changeFinished);

  QObject::connect(region, QOverload<int>::of(&QComboBox::currentIndexChanged),
    selection, [selection](int index) { selection->setVisible(index == 1); });
  selection->setVisible(region->currentIndex() == 1);

  // activated is emitted only for user interaction. Property links updating the
  // combo during Reset, panel reconstruction, or state loading must not recopy.
  QObject::connect(region, QOverload<int>::of(&QComboBox::activated),
    selection, [selection](int index) {
      if (index == 1)
      {
        selection->copyActiveSelection();
      }
    });
}

void pqSHYXShapeSmoothingRegionWidget::apply()
{
  this->SelectionWidget->preAccept();
  this->Superclass::apply();
  this->SelectionWidget->postAccept();
}
