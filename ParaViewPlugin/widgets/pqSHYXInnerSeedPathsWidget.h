#ifndef pqSHYXInnerSeedPathsWidget_h
#define pqSHYXInnerSeedPathsWidget_h

#include "pqPropertyWidget.h"

#include <vtkSmartPointer.h>
#include <vtkWeakPointer.h>

#include <QVariantList>

#include <array>
#include <vector>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTableWidget;
class pqView;
class vtkActor;
class vtkCallbackCommand;
class vtkHandleWidget;
class vtkObject;
class vtkPointHandleRepresentation3D;
class vtkPolyData;
class vtkRenderer;
class vtkSMProperty;

/** List of fixed A/P/B guide paths. Ctrl+click toggles items and Shift+click
 * selects a range; every selected item owns three handles. A/B snap on release;
 * P remains free until server-side Voronoi solving on Apply.
 */
class pqSHYXInnerSeedPathsWidget : public pqPropertyWidget
{
  Q_OBJECT
  Q_PROPERTY(QVariantList paths READ paths WRITE setPaths NOTIFY pathsChanged)
  typedef pqPropertyWidget Superclass;

public:
  pqSHYXInnerSeedPathsWidget(vtkSMProxy*, vtkSMProperty*, QWidget* parent = nullptr);
  ~pqSHYXInnerSeedPathsWidget() override;
  QVariantList paths() const { return this->Packed; }
  void setPaths(const QVariantList& values);
  void select() override;
  void deselect() override;
  void setView(pqView*) override;
  void reset() override;

Q_SIGNALS:
  void pathsChanged();

protected:
  void showEvent(QShowEvent*) override;
  void hideEvent(QHideEvent*) override;
  void changeEvent(QEvent*) override;

private Q_SLOTS:
  void addPath();
  void removePath();
  void selectPath();
  void editCoordinate(int row, int column);
  void enabledChanged();
  void dataUpdated();
  void resultsChanged();

private:
  using Path = std::array<double, 9>;
  struct Result
  {
    QString Status;
    qlonglong Pole = -1;
    Path Requested{};
    Path Resolved{};
  };
  struct SeedHandle
  {
    int Path = -1;
    int Point = 0;
    vtkSmartPointer<vtkHandleWidget> Widget;
    vtkSmartPointer<vtkPointHandleRepresentation3D> Rep;
  };
  Path pathAt(int index) const;
  Path displayPath(int index) const;
  void replacePath(int index, const Path&, bool finished);
  const Result* resultAt(int index) const;
  std::vector<int> selectedIndices() const;
  int editIndex() const;
  void rebuildList();
  void syncEditor();
  void syncScene();
  void updatePreviews();
  void clearScene();
  void refreshAnchors();
  vtkSmartPointer<vtkPolyData> snapTargets(int exclusivePath) const;
  bool snapEndpoint(double xyz[3], int pathIndex, const int* displayPosition = nullptr) const;
  vtkPolyData* centerlineOutput() const;
  static void handleEvent(vtkObject*, unsigned long, void*, void*);
  void moveHandle(vtkObject*, unsigned long);

  QVariantList Packed;
  std::vector<Result> Results;
  QCheckBox* Enable = nullptr;
  QWidget* Editor = nullptr;
  QListWidget* List = nullptr;
  QTableWidget* Coordinates = nullptr;
  QPushButton* Add = nullptr;
  QPushButton* Remove = nullptr;
  QLabel* Status = nullptr;
  vtkSmartPointer<vtkPolyData> AnchorSource;
  vtkWeakPointer<vtkRenderer> SceneRenderer;
  vtkSmartPointer<vtkCallbackCommand> Callback;
  std::vector<SeedHandle> Handles;
  std::vector<vtkSmartPointer<vtkActor>> PreviewActors;
  bool Updating = false;
  bool MovingHandle = false;
};

#endif
