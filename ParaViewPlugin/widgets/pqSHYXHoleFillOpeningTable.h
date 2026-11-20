#ifndef pqSHYXHoleFillOpeningTable_h
#define pqSHYXHoleFillOpeningTable_h

#include "pqPropertyWidget.h"
#include <QVariant>
#include <vtkSmartPointer.h>

class QTableWidget;
class QTimer;
class vtkSMSourceProxy;
class QWidget;
class vtkSMPropertyGroup;

class pqSHYXHoleFillOpeningTable : public pqPropertyWidget
{
  Q_OBJECT
  Q_PROPERTY(QVariant openingStatus READ openingStatus WRITE setOpeningStatus NOTIFY openingStatusChanged)
  typedef pqPropertyWidget Superclass;
public:
  pqSHYXHoleFillOpeningTable(vtkSMProxy*, vtkSMPropertyGroup*, QWidget* parent = nullptr);
  ~pqSHYXHoleFillOpeningTable() override;
  QVariant openingStatus() const { return this->Status; }
  void setOpeningStatus(const QVariant& value);
  void apply() override;
  void reset() override;
Q_SIGNALS:
  void openingStatusChanged();
private:
  void rebuild();
  void discoverOpenings(bool force = false);
  QString metadata();
  void writeChecks();
  void setAllChecks(bool checked);
  void alignCameraToOpening(const QString& name);
  QTableWidget* Table = nullptr;
  QWidget* FairingControls = nullptr;
  QTimer* RebuildTimer = nullptr;
  vtkSmartPointer<vtkSMSourceProxy> PreviewProbe;
  QVariant Status;
  bool Updating = false;
  bool HavePreview = false;
  QString PreviewMetadata;
};
#endif
