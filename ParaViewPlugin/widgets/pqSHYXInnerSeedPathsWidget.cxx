#include "pqSHYXInnerSeedPathsWidget.h"

#include "vtkSHYXVmtkOpeningCenterlines.h"

#include <pqApplicationCore.h>
#include <pqActiveObjects.h>
#include <pqCoreUtilities.h>
#include <pqPipelineSource.h>
#include <pqRenderView.h>
#include <pqServerManagerModel.h>

#include <vtkActor.h>
#include <vtkCallbackCommand.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkCommand.h>
#include <vtkDataArray.h>
#include <vtkHandleWidget.h>
#include <vtkIdList.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkPointHandleRepresentation3D.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkPVRenderView.h>
#include <vtkRenderer.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkSMProperty.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMRenderViewProxy.h>
#include <vtkSMSourceProxy.h>

#include <QCheckBox>
#include <QEvent>
#include <QHeaderView>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

namespace
{
vtkSHYXVmtkOpeningCenterlines* algorithm(vtkSMProxy* proxy)
{
  return proxy ? vtkSHYXVmtkOpeningCenterlines::SafeDownCast(proxy->GetClientSideObject()) : nullptr;
}

QString coordinateText(const double* point)
{
  return QString("(%1, %2, %3)").arg(point[0], 0, 'g', 7)
    .arg(point[1], 0, 'g', 7).arg(point[2], 0, 'g', 7);
}

QString pathFailure(const QString& status)
{
  if (status == "same_endpoints") return QObject::tr("A and B select the same point. Move an endpoint.");
  if (status == "unreachable_or_stalled")
    return QObject::tr("Could not reach both endpoints from P. Move P within the intended branch.");
  if (status == "invalid_coordinates") return QObject::tr("Enter finite coordinates for A, P and B.");
  if (status == "no_centerlines") return QObject::tr("Calculate Voronoi centerlines before adding a path.");
  if (status == "collapsed_path") return QObject::tr("The path collapsed. Move A, P or B farther apart.");
  return QObject::tr("No usable Voronoi connection was found. Recalculate the centerlines and adjust the path.");
}

bool placePathInView(vtkPolyData* anchors, vtkRenderer* renderer, std::array<double, 9>& path)
{
  if (!renderer || renderer->GetSize()[0] <= 0 || renderer->GetSize()[1] <= 0) return false;
  const auto* origin = renderer->GetOrigin();
  const auto* size = renderer->GetSize();
  struct VisiblePoint { vtkIdType Id; std::array<double, 3> Display; };
  std::vector<VisiblePoint> visible;
  double bounds[4] = { std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
    std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity() };
  for (vtkIdType id = 0; id < anchors->GetNumberOfPoints(); ++id)
  {
    double world[3], display[3]; anchors->GetPoint(id, world);
    renderer->SetWorldPoint(world[0], world[1], world[2], 1);
    renderer->WorldToDisplay(); renderer->GetDisplayPoint(display);
    if (!std::isfinite(display[0]) || !std::isfinite(display[1]) || !std::isfinite(display[2]) ||
      display[2] < 0 || display[2] > 1 || display[0] < origin[0] || display[0] > origin[0] + size[0] ||
      display[1] < origin[1] || display[1] > origin[1] + size[1]) continue;
    visible.push_back({ id, { display[0], display[1], display[2] } });
    for (int axis = 0; axis < 2; ++axis)
    {
      bounds[axis * 2] = std::min(bounds[axis * 2], display[axis]);
      bounds[axis * 2 + 1] = std::max(bounds[axis * 2 + 1], display[axis]);
    }
  }
  const int axis = bounds[1] - bounds[0] >= bounds[3] - bounds[2] ? 0 : 1;
  if (visible.size() >= 2 && bounds[axis * 2 + 1] - bounds[axis * 2] > 2)
  {
    vtkIdType chosen[2] = {-1, -1};
    for (int end = 0; end < 2; ++end)
    {
      double target[2] = { (bounds[0] + bounds[1]) * 0.5, (bounds[2] + bounds[3]) * 0.5 };
      target[axis] = bounds[axis * 2] + (end + 1) / 3.0 * (bounds[axis * 2 + 1] - bounds[axis * 2]);
      double best = std::numeric_limits<double>::infinity(), depth = best;
      for (const auto& candidate : visible)
      {
        if (candidate.Id == chosen[0]) continue;
        const double d = std::pow(candidate.Display[0] - target[0], 2) +
          std::pow(candidate.Display[1] - target[1], 2);
        if (d < best - 1e-9 || (std::abs(d - best) <= 1e-9 && candidate.Display[2] < depth))
        { best = d; depth = candidate.Display[2]; chosen[end] = candidate.Id; }
      }
      anchors->GetPoint(chosen[end], path.data() + end * 6);
    }
  }
  else
  {
    // A panned-away model cannot supply two visible anchors. Keep the new
    // handles in view on the focal plane; endpoint drags can snap them later.
    double focal[3], display[3]; renderer->GetActiveCamera()->GetFocalPoint(focal);
    renderer->SetWorldPoint(focal[0], focal[1], focal[2], 1);
    renderer->WorldToDisplay(); renderer->GetDisplayPoint(display);
    for (int end = 0; end < 2; ++end)
    {
      renderer->SetDisplayPoint(origin[0] + size[0] * (end + 1) / 3.0,
        origin[1] + size[1] * 0.5, display[2]);
      renderer->DisplayToWorld();
      double world[4]; renderer->GetWorldPoint(world);
      if (!std::isfinite(world[3]) || std::abs(world[3]) < 1e-12) return false;
      for (int component = 0; component < 3; ++component)
        path[end * 6 + component] = world[component] / world[3];
    }
  }
  for (int component = 0; component < 3; ++component)
    path[3 + component] = (path[component] + path[6 + component]) * 0.5;
  return true;
}
}

pqSHYXInnerSeedPathsWidget::pqSHYXInnerSeedPathsWidget(
  vtkSMProxy* proxy, vtkSMProperty*, QWidget* parent)
  : Superclass(proxy, parent)
{
  this->setShowLabel(false);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(5);
  this->Enable = new QCheckBox(tr("Add extra inner seed point"), this);
  this->Enable->setObjectName("SHYXAddExtraInnerSeedPoint");
  layout->addWidget(this->Enable);
  this->Editor = new QWidget(this);
  this->Editor->setObjectName("SHYXInnerSeedEditor");
  auto* editorLayout = new QVBoxLayout(this->Editor);
  editorLayout->setContentsMargins(0, 0, 0, 0);
  editorLayout->setSpacing(5);
  auto* tip = new QLabel(tr("Each path has three points: A → P → B. A/B snap to the existing "
    "centerline in screen space on release. P moves freely and snaps to a Voronoi node on Apply. "
    "Select a path to highlight it and adjust its three handles."), this->Editor);
  tip->setWordWrap(true);
  editorLayout->addWidget(tip);
  this->List = new QListWidget(this->Editor);
  this->List->setObjectName("SHYXInnerSeedPathList");
  this->List->setSelectionMode(QAbstractItemView::SingleSelection);
  this->List->setMaximumHeight(130);
  this->List->setMinimumHeight(64);
  editorLayout->addWidget(this->List);
  auto* buttons = new QHBoxLayout();
  this->Add = new QPushButton(tr("Add path"), this->Editor);
  this->Add->setObjectName("SHYXAddInnerSeedPath");
  this->Remove = new QPushButton(tr("Remove path"), this->Editor);
  this->Remove->setObjectName("SHYXRemoveInnerSeedPath");
  buttons->addWidget(this->Add);
  buttons->addWidget(this->Remove);
  buttons->addStretch();
  editorLayout->addLayout(buttons);
  this->Coordinates = new QTableWidget(3, 3, this->Editor);
  this->Coordinates->setObjectName("SHYXInnerSeedCoordinates");
  this->Coordinates->setHorizontalHeaderLabels({ "X", "Y", "Z" });
  this->Coordinates->setVerticalHeaderLabels({ "A", "P", "B" });
  this->Coordinates->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  this->Coordinates->setMaximumHeight(135);
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column)
      this->Coordinates->setItem(row, column, new QTableWidgetItem());
  editorLayout->addWidget(this->Coordinates);
  this->Status = new QLabel(this->Editor);
  this->Status->setObjectName("SHYXInnerSeedPathStatus");
  this->Status->setWordWrap(true);
  this->Status->setTextInteractionFlags(Qt::TextSelectableByMouse);
  editorLayout->addWidget(this->Status);
  layout->addWidget(this->Editor);

  this->addPropertyLink(this->Enable, "checked", SIGNAL(toggled(bool)),
    proxy->GetProperty("AddExtraInnerSeedPoint"));
  this->addPropertyLink(this, "paths", SIGNAL(pathsChanged()), proxy->GetProperty("InnerSeedPaths"));
  QObject::connect(this->Enable, &QCheckBox::toggled, this, &pqSHYXInnerSeedPathsWidget::enabledChanged);
  QObject::connect(this->Add, &QPushButton::clicked, this, &pqSHYXInnerSeedPathsWidget::addPath);
  QObject::connect(this->Remove, &QPushButton::clicked, this, &pqSHYXInnerSeedPathsWidget::removePath);
  QObject::connect(this->List, &QListWidget::currentRowChanged, this, &pqSHYXInnerSeedPathsWidget::selectPath);
  QObject::connect(this->Coordinates, &QTableWidget::cellChanged, this,
    &pqSHYXInnerSeedPathsWidget::editCoordinate);
  if (auto* source = pqApplicationCore::instance()->getServerManagerModel()
      ->findItem<pqPipelineSource*>(proxy))
  {
    QObject::connect(source, SIGNAL(dataUpdated(pqPipelineSource*)), this, SLOT(dataUpdated()));
  }
  if (auto* info = proxy->GetProperty("InnerSeedPathResults"))
    pqCoreUtilities::connect(info, vtkCommand::ModifiedEvent, this, SLOT(resultsChanged()));
  this->refreshAnchors();
  this->resultsChanged();
  this->rebuildList();
  this->enabledChanged();
}

pqSHYXInnerSeedPathsWidget::~pqSHYXInnerSeedPathsWidget()
{
  this->clearScene();
}

void pqSHYXInnerSeedPathsWidget::setPaths(const QVariantList& values)
{
  if (this->Packed == values) return;
  this->Packed = values.mid(0, (values.size() / 9) * 9);
  if (!this->MovingHandle) this->rebuildList();
}

pqSHYXInnerSeedPathsWidget::Path pqSHYXInnerSeedPathsWidget::pathAt(int index) const
{
  Path path{};
  for (int i = 0; i < 9; ++i) path[i] = this->Packed[index * 9 + i].toDouble();
  return path;
}

pqSHYXInnerSeedPathsWidget::Path pqSHYXInnerSeedPathsWidget::displayPath(int index) const
{
  auto path = this->pathAt(index);
  if (index < static_cast<int>(this->Results.size()) && this->Results[index].Pole >= 0)
  {
    const auto& result = this->Results[index];
    // Editing A must not send an unchanged P back to its pre-Apply position.
    // Resolve each point independently, while retaining the requested values.
    for (int point = 0; point < 3; ++point)
    {
      const int offset = point * 3;
      if (std::equal(path.begin() + offset, path.begin() + offset + 3,
          result.Requested.begin() + offset))
        std::copy_n(result.Resolved.begin() + offset, 3, path.begin() + offset);
    }
  }
  return path;
}

void pqSHYXInnerSeedPathsWidget::replacePath(int index, const Path& path, bool finished)
{
  for (int i = 0; i < 9; ++i) this->Packed[index * 9 + i] = path[i];
  Q_EMIT this->pathsChanged();
  if (finished) Q_EMIT this->changeFinished();
  this->syncEditor();
}

const pqSHYXInnerSeedPathsWidget::Result* pqSHYXInnerSeedPathsWidget::resultAt(int index) const
{
  if (index < 0 || index >= static_cast<int>(this->Results.size())) return nullptr;
  const auto requested = this->pathAt(index);
  const auto& result = this->Results[index];
  return result.Requested == requested ? &result : nullptr;
}

void pqSHYXInnerSeedPathsWidget::rebuildList()
{
  const int previous = this->List->currentRow();
  QSignalBlocker blocker(this->List);
  this->List->clear();
  for (int i = 0; i < this->Packed.size() / 9; ++i)
    this->List->addItem(tr("Path %1  ·  A → P → B").arg(i + 1));
  this->List->setCurrentRow(this->List->count() ? std::clamp(previous, 0, this->List->count() - 1) : -1);
  this->refreshAnchors();
  this->syncEditor();
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::syncEditor()
{
  const int index = this->List->currentRow();
  const bool selected = index >= 0 && index < this->Packed.size() / 9;
  this->Remove->setEnabled(selected);
  this->Coordinates->setEnabled(selected);
  QSignalBlocker blocker(this->Coordinates);
  if (!selected)
  {
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 3; ++column)
        this->Coordinates->item(row, column)->setText(QString());
    this->Status->setText(tr("Apply Voronoi centerlines first, then add a path."));
    return;
  }
  const Path path = this->pathAt(index);
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column)
    {
      auto* item = this->Coordinates->item(row, column);
      item->setText(QString::number(path[row * 3 + column], 'g', 8));
      item->setToolTip(QString::number(path[row * 3 + column], 'g', 17));
    }
  if (const auto* result = this->resultAt(index))
  {
    if (result->Status == "ok")
      this->Status->setText(tr("Applied. P → Voronoi node %1: %2. Coordinates above retain your "
        "requested position.").arg(result->Pole).arg(coordinateText(result->Resolved.data() + 3)));
    else
    {
      QString message = pathFailure(result->Status);
      if (result->Pole >= 0)
        message += tr(" P snapped to %1.").arg(coordinateText(result->Resolved.data() + 3));
      this->Status->setText(message);
    }
  }
  else
    this->Status->setText(tr("Pending. Move P into the missing branch, then Apply."));
}

void pqSHYXInnerSeedPathsWidget::refreshAnchors(bool addingPath)
{
  this->Anchors = nullptr;
  if (auto* filter = algorithm(this->proxy()))
  {
    auto* source = filter->GetInnerSeedPreviewCenterlines();
    if (!source) source = filter->GetInnerSeedAnchorCenterlines();
    if (source)
    {
      const int limit = addingPath ? static_cast<int>(this->Packed.size() / 9) :
        std::max(0, this->List->currentRow());
      auto* ids = source->GetCellData()->GetArray("InnerSeedPathId");
      vtkNew<vtkCellArray> lines;
      vtkNew<vtkIdList> points;
      for (vtkIdType cell = 0; cell < source->GetNumberOfCells(); ++cell)
      {
        const int id = ids ? static_cast<int>(ids->GetTuple1(cell)) : -1;
        if (id >= 0 && (id >= limit || id >= this->Packed.size() / 9 || !this->resultAt(id))) continue;
        source->GetCellPoints(cell, points);
        lines->InsertNextCell(points);
      }
      vtkNew<vtkPolyData> eligible;
      eligible->SetPoints(source->GetPoints());
      eligible->SetLines(lines);
      // Remove unused points as well, so neither FindPoint nor screen-space
      // picking can select the current item or a later/deleted item.
      vtkNew<vtkCleanPolyData> compact;
      compact->SetInputData(eligible);
      compact->ToleranceIsAbsoluteOn();
      compact->SetAbsoluteTolerance(0);
      compact->ConvertLinesToPointsOff();
      compact->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
      compact->Update();
      this->Anchors = vtkSmartPointer<vtkPolyData>::New();
      this->Anchors->ShallowCopy(compact->GetOutput());
    }
  }
  const bool available = this->Anchors && this->Anchors->GetNumberOfLines() > 0;
  this->Add->setEnabled(available);
  this->Add->setToolTip(available ? tr("Add a three-point guide path") :
    tr("Calculate Voronoi centerlines and Apply before adding a path"));
}

bool pqSHYXInnerSeedPathsWidget::snapEndpoint(double xyz[3], const int* displayPosition) const
{
  if (!this->Anchors || this->Anchors->GetNumberOfPoints() == 0) return false;
  vtkIdType nearest = -1;
  if (displayPosition && this->SceneRenderer)
  {
    double bestDistance = std::numeric_limits<double>::infinity();
    double bestDepth = std::numeric_limits<double>::infinity();
    for (vtkIdType id = 0; id < this->Anchors->GetNumberOfPoints(); ++id)
    {
      double world[3], display[3];
      this->Anchors->GetPoint(id, world);
      this->SceneRenderer->SetWorldPoint(world[0], world[1], world[2], 1);
      this->SceneRenderer->WorldToDisplay();
      this->SceneRenderer->GetDisplayPoint(display);
      if (!std::isfinite(display[0]) || !std::isfinite(display[1]) ||
        !std::isfinite(display[2]) || display[2] < 0 || display[2] > 1) continue;
      const double dx = display[0] - displayPosition[0];
      const double dy = display[1] - displayPosition[1];
      const double distance = dx * dx + dy * dy;
      if (distance < bestDistance - 1e-9 ||
        (std::abs(distance - bestDistance) <= 1e-9 && display[2] < bestDepth))
      {
        bestDistance = distance;
        bestDepth = display[2];
        nearest = id;
      }
    }
  }
  // Numeric world-coordinate edits (or unavailable projection) use 3D distance.
  if (nearest < 0) nearest = this->Anchors->FindPoint(xyz);
  if (nearest < 0) return false;
  this->Anchors->GetPoint(nearest, xyz);
  return true;
}

void pqSHYXInnerSeedPathsWidget::addPath()
{
  this->refreshAnchors(true);
  if (!this->Anchors || this->Anchors->GetNumberOfLines() == 0) return;
  Path path{};
  auto* view = qobject_cast<pqRenderView*>(this->view() ? this->view() : pqActiveObjects::instance().activeView());
  auto* renderer = view && view->getRenderViewProxy() ? view->getRenderViewProxy()->GetRenderer() : nullptr;
  if (!placePathInView(this->Anchors, renderer, path))
  {
    this->Status->setText(tr("Open a 3D view before adding a path."));
    return;
  }
  for (double value : path) this->Packed.push_back(value);
  Q_EMIT this->pathsChanged();
  Q_EMIT this->changeFinished();
  this->rebuildList();
  this->List->setCurrentRow(this->List->count() - 1);
}

void pqSHYXInnerSeedPathsWidget::removePath()
{
  const int row = this->List->currentRow();
  if (row < 0) return;
  this->Packed.erase(this->Packed.begin() + row * 9, this->Packed.begin() + (row + 1) * 9);
  Q_EMIT this->pathsChanged();
  Q_EMIT this->changeFinished();
  this->rebuildList();
}

void pqSHYXInnerSeedPathsWidget::selectPath()
{
  this->refreshAnchors();
  this->syncEditor();
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::editCoordinate(int row, int column)
{
  if (this->Updating || this->List->currentRow() < 0) return;
  bool ok;
  const double value = this->Coordinates->item(row, column)->text().toDouble(&ok);
  if (!ok || !std::isfinite(value)) { this->syncEditor(); return; }
  Path path = this->pathAt(this->List->currentRow());
  path[row * 3 + column] = value;
  if (row != 1) this->snapEndpoint(path.data() + row * 3);
  this->replacePath(this->List->currentRow(), path, true);
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::enabledChanged()
{
  this->Editor->setVisible(this->Enable->isChecked());
  this->Editor->updateGeometry();
  this->updateGeometry();
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::dataUpdated()
{
  this->refreshAnchors();
  this->proxy()->UpdatePropertyInformation(this->proxy()->GetProperty("InnerSeedPathResults"));
  this->resultsChanged();
}

void pqSHYXInnerSeedPathsWidget::resultsChanged()
{
  this->Results.clear();
  const char* text = vtkSMPropertyHelper(this->proxy(), "InnerSeedPathResults").GetAsString();
  std::istringstream input(text ? text : "");
  input.imbue(std::locale::classic());
  std::string line;
  while (std::getline(input, line))
  {
    std::istringstream record(line);
    record.imbue(std::locale::classic());
    Result result;
    std::string status;
    record >> status >> result.Pole;
    for (double& value : result.Requested) record >> value;
    for (double& value : result.Resolved) record >> value;
    if (record.fail()) continue;
    result.Status = QString::fromStdString(status);
    this->Results.push_back(result);
  }
  this->refreshAnchors();
  this->syncEditor();
  this->syncScene();
}

vtkPolyData* pqSHYXInnerSeedPathsWidget::centerlineOutput() const
{
  auto* filter = algorithm(this->proxy());
  return filter ? filter->GetInnerSeedPreviewCenterlines() : nullptr;
}

void pqSHYXInnerSeedPathsWidget::syncScene()
{
  if (this->MovingHandle) return;
  this->clearScene();
  auto* view = qobject_cast<pqRenderView*>(this->view());
  if (!this->isSelected() || !this->isEnabled() || !this->isVisible() ||
    !this->Enable->isChecked() || !view || !view->getRenderViewProxy()) return;
  auto* proxy = view->getRenderViewProxy();
  auto* pvview = vtkPVRenderView::SafeDownCast(proxy->GetClientSideObject());
  auto* renderer = pvview ? pvview->GetNonCompositedRenderer() : nullptr;
  auto* interactor = proxy->GetInteractor();
  if (!renderer || !interactor) return;
  this->SceneRenderer = renderer;
  if (!this->Callback)
  {
    this->Callback = vtkSmartPointer<vtkCallbackCommand>::New();
    this->Callback->SetClientData(this);
    this->Callback->SetCallback(&pqSHYXInnerSeedPathsWidget::handleEvent);
  }
  const int selected = this->List->currentRow();
  if (selected >= 0)
  {
    Path path = this->displayPath(selected);
    const double colors[3][3] = { {0.2, 0.95, 0.7}, {1, 0.8, 0.1}, {0.3, 0.7, 1} };
    for (int point = 0; point < 3; ++point)
    {
      auto rep = vtkSmartPointer<vtkPointHandleRepresentation3D>::New();
      rep->SetWorldPosition(path.data() + point * 3);
      rep->SetPointPlacer(nullptr);
      rep->TranslationModeOn();
      rep->SetHandleSize(18);
      rep->GetProperty()->SetColor(colors[point][0], colors[point][1], colors[point][2]);
      rep->GetProperty()->SetLineWidth(2);
      rep->GetSelectedProperty()->SetColor(1, 1, 0);
      rep->GetSelectedProperty()->SetLineWidth(3);
      auto handle = vtkSmartPointer<vtkHandleWidget>::New();
      handle->SetRepresentation(rep);
      handle->SetInteractor(interactor);
      handle->SetDefaultRenderer(renderer);
      handle->SetCurrentRenderer(renderer);
      handle->SetPriority(0.95);
      handle->AllowHandleResizeOff();
      handle->AddObserver(vtkCommand::InteractionEvent, this->Callback);
      handle->AddObserver(vtkCommand::EndInteractionEvent, this->Callback);
      this->HandleReps[point] = rep;
      this->Handles[point] = handle;
      handle->On();
    }
  }
  this->updatePreviews();
}

void pqSHYXInnerSeedPathsWidget::updatePreviews()
{
  if (!this->SceneRenderer) return;
  for (auto& actor : this->PreviewActors) this->SceneRenderer->RemoveActor(actor);
  this->PreviewActors.clear();
  auto* output = this->centerlineOutput();
  auto* ids = output ? output->GetCellData()->GetArray("InnerSeedPathId") : nullptr;
  for (int index = 0; index < this->Packed.size() / 9; ++index)
  {
    vtkNew<vtkPolyData> preview;
    vtkNew<vtkCellArray> lines;
    const auto* result = this->resultAt(index);
    if (ids && result && result->Status == "ok")
    {
      preview->SetPoints(output->GetPoints());
      vtkNew<vtkIdList> line;
      for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
        if (ids->GetTuple1(cell) == index)
        {
          output->GetCellPoints(cell, line);
          lines->InsertNextCell(line);
        }
    }
    if (lines->GetNumberOfCells() == 0)
    {
      auto path = this->displayPath(index);
      if (index == this->List->currentRow())
        for (int point = 0; point < 3; ++point)
          if (this->HandleReps[point])
            this->HandleReps[point]->GetWorldPosition(path.data() + point * 3);
      vtkNew<vtkPoints> points;
      points->SetDataTypeToDouble();
      for (int p = 0; p < 3; ++p) points->InsertNextPoint(path.data() + p * 3);
      preview->SetPoints(points);
      const vtkIdType pointsOnLine[] = { 0, 1, 2 };
      lines->InsertNextCell(3, pointsOnLine);
    }
    preview->SetLines(lines);
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputData(preview);
    mapper->ScalarVisibilityOff();
    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->UseBoundsOff();
    const bool selected = index == this->List->currentRow();
    actor->GetProperty()->SetColor(selected ? 1.0 : 0.55, selected ? 0.8 : 0.65, selected ? 0.1 : 0.7);
    actor->GetProperty()->SetLineWidth(selected ? 3 : 1);
    actor->GetProperty()->SetOpacity(selected ? 1 : 0.5);
    actor->GetProperty()->LightingOff();
    this->SceneRenderer->AddActor(actor);
    this->PreviewActors.push_back(actor);
  }
  if (this->view()) this->view()->render();
}

void pqSHYXInnerSeedPathsWidget::clearScene()
{
  for (auto& handle : this->Handles)
  {
    if (handle)
    {
      handle->RemoveObserver(this->Callback);
      handle->Off();
      handle->SetInteractor(nullptr);
      handle = nullptr;
    }
  }
  for (auto& rep : this->HandleReps) rep = nullptr;
  if (this->SceneRenderer)
    for (auto& actor : this->PreviewActors) this->SceneRenderer->RemoveActor(actor);
  this->PreviewActors.clear();
  this->SceneRenderer = nullptr;
  if (this->view()) this->view()->render();
}

void pqSHYXInnerSeedPathsWidget::handleEvent(vtkObject* caller, unsigned long event, void* self, void*)
{
  static_cast<pqSHYXInnerSeedPathsWidget*>(self)->moveHandle(caller, event);
}

void pqSHYXInnerSeedPathsWidget::moveHandle(vtkObject* caller, unsigned long event)
{
  if (this->Updating || this->List->currentRow() < 0) return;
  for (int point = 0; point < 3; ++point)
  {
    if (caller != this->Handles[point]) continue;
    Path path = this->pathAt(this->List->currentRow());
    this->HandleReps[point]->GetWorldPosition(path.data() + point * 3);
    const bool finished = event == vtkCommand::EndInteractionEvent;
    if (finished && point != 1)
    {
      auto* handle = this->Handles[point].GetPointer();
      this->snapEndpoint(path.data() + point * 3,
        handle->GetInteractor() ? handle->GetInteractor()->GetEventPosition() : nullptr);
      this->HandleReps[point]->SetWorldPosition(path.data() + point * 3);
    }
    this->MovingHandle = true;
    this->replacePath(this->List->currentRow(), path, finished);
    this->MovingHandle = false;
    if (finished && point == 1)
    {
      if (auto* view = qobject_cast<pqRenderView*>(this->view()))
      {
        if (auto* camera = view->getRenderViewProxy())
        {
          // Preserve the current view, including camera changes from a prior
          // interactive orbit. Only the pivot for future rotations changes.
          camera->SynchronizeCameraProperties();
          vtkSMPropertyHelper(camera, "CenterOfRotation").Set(path.data() + 3, 3);
          camera->UpdateVTKObjects();
        }
      }
    }
    this->updatePreviews();
    break;
  }
}

void pqSHYXInnerSeedPathsWidget::select()
{
  this->Superclass::select();
  this->refreshAnchors();
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::deselect()
{
  this->Superclass::deselect();
  this->clearScene();
}

void pqSHYXInnerSeedPathsWidget::setView(pqView* view)
{
  this->clearScene();
  this->Superclass::setView(view);
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::reset()
{
  this->Superclass::reset();
  this->rebuildList();
  this->enabledChanged();
}

void pqSHYXInnerSeedPathsWidget::showEvent(QShowEvent* event)
{
  this->Superclass::showEvent(event);
  this->syncScene();
}

void pqSHYXInnerSeedPathsWidget::hideEvent(QHideEvent* event)
{
  this->clearScene();
  this->Superclass::hideEvent(event);
}

void pqSHYXInnerSeedPathsWidget::changeEvent(QEvent* event)
{
  this->Superclass::changeEvent(event);
  if (event->type() == QEvent::EnabledChange) this->syncScene();
}
