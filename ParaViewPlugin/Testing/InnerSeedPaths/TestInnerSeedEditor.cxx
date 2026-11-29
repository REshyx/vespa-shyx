#include <pqActiveObjects.h>
#include <pqApplicationCore.h>
#include <pqDataRepresentation.h>
#include <pqInterfaceTracker.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqPropertyWidget.h>
#include <pqProxyWidget.h>
#include <pqRenderView.h>
#include <pqServerResource.h>
#include <pqStandardPropertyWidgetInterface.h>

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QTreeView>
#include <QVTKRenderWindowAdapter.h>

#include <vtkActor.h>
#include <vtkAlgorithm.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkCommand.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPointHandleRepresentation3D.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkPropCollection.h>
#include <vtkProperty.h>
#include <vtkPVRenderView.h>
#include <vtkRenderer.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkSMDoubleVectorProperty.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMRenderViewProxy.h>
#include <vtkSMSourceProxy.h>
#include <vtkTrivialProducer.h>

#include <cmath>
#include <limits>
#include <iostream>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

void events()
{
  for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

vtkSmartPointer<vtkPolyData> vessel()
{
  auto mesh = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  const int rings = 11, segments = 24;
  for (int ring = 0; ring < rings; ++ring)
    for (int i = 0; i < segments; ++i)
    {
      const double y = ring - 5.0, angle = i * 2 * std::acos(-1.0) / segments;
      const double radius = 1.5 + 0.1 * std::sin(y * 0.3);
      points->InsertNextPoint(0.15 * std::sin(y * 0.5) + radius * std::cos(angle),
        y, radius * std::sin(angle));
    }
  const auto lower = points->InsertNextPoint(0.15 * std::sin(-2.5), -5, 0);
  const auto upper = points->InsertNextPoint(0.15 * std::sin(2.5), 5, 0);
  vtkNew<vtkCellArray> triangles;
  vtkNew<vtkIntArray> caps;
  caps->SetName("EndpointIndex");
  const auto triangle = [&](vtkIdType a, vtkIdType b, vtkIdType c, int cap)
  {
    const vtkIdType ids[] = {a, b, c};
    triangles->InsertNextCell(3, ids); caps->InsertNextValue(cap);
  };
  for (int ring = 0; ring + 1 < rings; ++ring)
    for (int i = 0; i < segments; ++i)
    {
      const auto a = ring * segments + i, b = ring * segments + (i + 1) % segments;
      triangle(a, a + segments, b + segments, 0);
      triangle(a, b + segments, b, 0);
    }
  for (int i = 0; i < segments; ++i)
  {
    triangle(lower, i, (i + 1) % segments, 1);
    triangle(upper, (rings - 1) * segments + (i + 1) % segments, (rings - 1) * segments + i, 2);
  }
  mesh->SetPoints(points); mesh->SetPolys(triangles); mesh->GetCellData()->AddArray(caps);
  return mesh;
}
}

int main(int argc, char** argv)
{
  if (argc != 2) return 2;
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPAInnerSeedTest");
  QCoreApplication::setApplicationName("InnerSeedEditorTest");
  try
  {
    pqApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) != pqPluginManager::NOTLOADED,
      qPrintable(error));
    auto* input = builder->createSource("sources", "TrivialProducer", server);
    vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject())->SetOutput(vessel());
    input->getSourceProxy()->UpdatePipeline();
    auto* filter = builder->createFilter("filters", "SHYXVmtkOpeningCenterlines", input);
    auto* proxy = filter->getSourceProxy();
    {
      pqProxyWidget subset(proxy, QStringList{ "AddExtraInnerSeedPoint" });
      subset.filterWidgets();
      require(subset.findChild<QListWidget*>("SHYXInnerSeedPathList") != nullptr,
        "A property-subset panel replaced the inner-seed editor with a plain checkbox");
    }
    vtkSMPropertyHelper(proxy, "DelaunayBackend").Set(0);
    proxy->UpdateVTKObjects();
    auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    auto* view = qobject_cast<pqRenderView*>(builder->createView("RenderView", server));
    pqActiveObjects::instance().setActiveView(view);
    QWidget window;
    auto* layout = new QHBoxLayout(&window);
    auto* scroll = new QScrollArea(&window);
    scroll->setWidgetResizable(true);
    auto* panel = new pqProxyWidget(proxy, scroll);
    scroll->setWidget(panel);
    scroll->setMinimumWidth(440);
    layout->addWidget(scroll);
    layout->addWidget(view->widget(), 1);
    panel->setView(view);
    panel->filterWidgets();
    window.resize(1180, 880); window.show(); events();
    auto* openings = panel->findChild<QTreeView*>("SHYXOpeningTable");
    require(openings && openings->model()->rowCount() == 2, "Tube openings were not detected");
    openings->model()->setData(openings->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole);
    for (auto* check : panel->findChildren<QCheckBox*>())
      if (check->text() == "Calculate centerline") check->setChecked(true);
    panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    auto* output = vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0));
    require(output->GetNumberOfLines() > 0 && output->GetPointData()->GetArray("EdgeArray") &&
      output->GetPointData()->GetArray("EdgePCoordArray"), "Default endpoint extension lost Voronoi mapping");
    const auto baseLines = output->GetNumberOfLines();
    {
      pqProxyWidget subset(proxy, QStringList{ "AddExtraInnerSeedPoint" });
      subset.filterWidgets();
      subset.resize(360, 600);
      subset.show(); events();
      auto* subsetEnable = subset.findChild<QCheckBox*>("SHYXAddExtraInnerSeedPoint");
      auto* subsetList = subset.findChild<QListWidget*>("SHYXInnerSeedPathList");
      require(subsetEnable && subsetList, "Filtered panel lost the inner-seed editor");
      const auto beforeToggle = output->GetMTime();
      subsetEnable->click(); events();
      require(subsetList->isVisible() && subsetList->height() >= 64 &&
        output->GetMTime() == beforeToggle, "Clicking in a filtered panel did not reveal the list without Apply");
      subset.reset(); subset.hide(); events();
    }
    vtkNew<vtkPolyData> baseSnapshot;
    baseSnapshot->DeepCopy(output);
    auto* vesselDisplay = builder->createDataRepresentation(input->getOutputPort(0), view);
    vtkSMPropertyHelper(vesselDisplay->getProxy(), "Opacity").Set(0.25);
    vesselDisplay->getProxy()->UpdateVTKObjects();
    auto* lineDisplay = builder->createDataRepresentation(filter->getOutputPort(0), view);
    vtkSMPropertyHelper(lineDisplay->getProxy(), "LineWidth").Set(2.0);
    lineDisplay->getProxy()->UpdateVTKObjects();
    view->resetCamera(); view->render(); events();
    auto* enable = panel->findChild<QCheckBox*>("SHYXAddExtraInnerSeedPoint");
    auto* list = panel->findChild<QListWidget*>("SHYXInnerSeedPathList");
    auto* add = panel->findChild<QPushButton*>("SHYXAddInnerSeedPath");
    auto* remove = panel->findChild<QPushButton*>("SHYXRemoveInnerSeedPath");
    auto* coordinates = panel->findChild<QTableWidget*>("SHYXInnerSeedCoordinates");
    require(enable && list && add && remove && coordinates, "Inner path controls missing");
    require(!enable->isChecked() && list->isHidden() == false && !list->isVisible(), "List should start hidden");
    enable->click(); events();
    require(list->isVisible() && add->isEnabled(), "Enabling did not show a usable list");
    // Zoom and pan to a small end of the vessel: the old whole-line thirds
    // were outside this viewport. Also cover a view aimed away from the model.
    auto* placementCamera = view->getRenderViewProxy();
    placementCamera->SynchronizeCameraProperties();
    double savedPosition[3], savedFocal[3];
    vtkSMPropertyHelper(placementCamera, "CameraPosition").Get(savedPosition, 3);
    vtkSMPropertyHelper(placementCamera, "CameraFocalPoint").Get(savedFocal, 3);
    const int savedProjection = vtkSMPropertyHelper(placementCamera, "CameraParallelProjection").GetAsInt();
    const double savedScale = vtkSMPropertyHelper(placementCamera, "CameraParallelScale").GetAsDouble();
    for (double panX : {0.0, 100.0})
    {
      double position[3], focal[3] = {panX, 2.5, 0};
      for (int axis = 0; axis < 3; ++axis) position[axis] = savedPosition[axis] + focal[axis] - savedFocal[axis];
      vtkSMPropertyHelper(placementCamera, "CameraPosition").Set(position, 3);
      vtkSMPropertyHelper(placementCamera, "CameraFocalPoint").Set(focal, 3);
      vtkSMPropertyHelper(placementCamera, "CameraParallelProjection").Set(1);
      vtkSMPropertyHelper(placementCamera, "CameraParallelScale").Set(1.5);
      placementCamera->UpdateVTKObjects(); view->render(); events();
      const auto beforePlacement = output->GetMTime();
      add->click(); events();
      require(list->count() == 1, "Viewport placement did not add a path");
      auto* pending = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("InnerSeedPaths"));
      auto* renderer = placementCamera->GetRenderer();
      for (int point : {0, 1, 2})
      {
        double world[3], projected[3];
        for (int axis = 0; axis < 3; ++axis) world[axis] = pending->GetUncheckedElement(point * 3 + axis);
        renderer->SetWorldPoint(world[0], world[1], world[2], 1);
        renderer->WorldToDisplay(); renderer->GetDisplayPoint(projected);
        require(projected[0] >= 0 && projected[0] <= renderer->GetSize()[0] &&
          projected[1] >= 0 && projected[1] <= renderer->GetSize()[1] && projected[2] >= 0 && projected[2] <= 1,
          "New path handles initialized outside the current viewport");
        if (panX == 0 && point != 1)
        {
          double nearest[3]; baseSnapshot->GetPoint(baseSnapshot->FindPoint(world), nearest);
          require(std::equal(world, world + 3, nearest), "Visible endpoints did not initialize on centerline samples");
        }
      }
      require(output->GetMTime() == beforePlacement, "Adding an in-view path calculated centerlines");
      remove->click(); events();
    }
    vtkSMPropertyHelper(placementCamera, "CameraPosition").Set(savedPosition, 3);
    vtkSMPropertyHelper(placementCamera, "CameraFocalPoint").Set(savedFocal, 3);
    vtkSMPropertyHelper(placementCamera, "CameraParallelProjection").Set(savedProjection);
    vtkSMPropertyHelper(placementCamera, "CameraParallelScale").Set(savedScale);
    placementCamera->UpdateVTKObjects(); view->render(); events();
    const auto beforeEdit = output->GetMTime();
    add->click();
    coordinates->item(1, 2)->setText("0.42");
    add->click(); events();
    require(list->count() == 2 && coordinates->rowCount() == 3, "Add did not create two fixed three-point paths");
    auto* property = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("InnerSeedPaths"));
    require(property->GetNumberOfUncheckedElements() == 18, "List edits did not reach pending properties");
    // P stays off the computed diagram until Apply, including after editor selection changes.
    coordinates->item(1, 2)->setText("0.37"); events();
    require(std::abs(property->GetUncheckedElement(14) - 0.37) < 1e-12, "Free P edit was snapped early");
    list->setCurrentRow(0); events();
    require(coordinates->item(1, 2)->text().toDouble() == 0.42, "Selecting another item did not change its coordinates");
    list->setCurrentRow(1); events();
    require(coordinates->item(1, 2)->text().toDouble() == 0.37 && output->GetMTime() == beforeEdit,
      "Selection/edit ran centerlines or lost the free P position");
    panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    proxy->UpdatePropertyInformation(); events();
    require(property->GetNumberOfElements() == 18 && property->GetElement(14) == 0.37,
      "Apply did not preserve requested coordinates");
    const std::string result = vtkSMPropertyHelper(proxy, "InnerSeedPathResults").GetAsString();
    std::cerr << "INNER_SEED_EDITOR_RESULTS: " << result << '\n';
    require(result.find("ok ") != std::string::npos && output->GetNumberOfLines() == baseLines + 2,
      "Apply did not solve both guided paths");
    require(output->GetCellData()->GetArray("InnerSeedPathId") != nullptr, "Path identity missing");
    // Select a point that exists only on an applied inner path, then attach a
    // newly appended item to it through the actual coordinate editor.
    double innerAnchor[3] = {};
    double farthest = -1;
    auto* pathIds = output->GetCellData()->GetArray("InnerSeedPathId");
    vtkNew<vtkIdList> candidateLine;
    for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
    {
      if (pathIds->GetTuple1(cell) != 0) continue;
      output->GetCellPoints(cell, candidateLine);
      for (vtkIdType i = 0; i < candidateLine->GetNumberOfIds(); ++i)
      {
        double p[3], nearest[3]; output->GetPoint(candidateLine->GetId(i), p);
        baseSnapshot->GetPoint(baseSnapshot->FindPoint(p), nearest);
        double d = 0;
        for (int axis = 0; axis < 3; ++axis) d += std::pow(p[axis] - nearest[axis], 2);
        if (d > farthest) { farthest = d; std::copy_n(p, 3, innerAnchor); }
      }
    }
    require(farthest > 1e-6, "No distinct inner-path point available for chaining");
    add->click(); events();
    std::vector<double> packed(27);
    for (int i = 0; i < 27; ++i) packed[i] = property->GetUncheckedElement(i);
    std::copy_n(innerAnchor, 3, packed.begin() + 18);
    packed[21] = packed[12]; packed[22] = packed[13]; packed[23] = packed[14];
    property->SetUncheckedElements(packed.data(), 27); events();
    coordinates->item(0, 2)->setText(QString::number(innerAnchor[2], 'g', 17)); events();
    for (int axis = 0; axis < 3; ++axis)
      require(property->GetUncheckedElement(18 + axis) == innerAnchor[axis],
        "Editor could not snap to a previously generated inner path");
    panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    pathIds = output->GetCellData()->GetArray("InnerSeedPathId");
    bool chained = false;
    for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
      if (pathIds && pathIds->GetTuple1(cell) == 2)
      {
        output->GetCellPoints(cell, candidateLine);
        double actual[3]; output->GetPoint(candidateLine->GetId(0), actual);
        chained = std::equal(actual, actual + 3, innerAnchor);
      }
    require(chained, "Apply moved the chained endpoint back onto the main tree");
    remove->click(); panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    list->setCurrentRow(1); events();
    // The selected second item may pick the main lines and the earlier item,
    // but must not pick itself. Build that reference set for projection tests.
    vtkNew<vtkPolyData> pickable;
    vtkNew<vtkCellArray> pickableLines;
    pathIds = output->GetCellData()->GetArray("InnerSeedPathId");
    for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
      if (pathIds->GetTuple1(cell) < 1)
      { output->GetCellPoints(cell, candidateLine); pickableLines->InsertNextCell(candidateLine); }
    pickable->SetPoints(output->GetPoints()); pickable->SetLines(pickableLines);
    vtkNew<vtkCleanPolyData> compact;
    compact->SetInputData(pickable); compact->SetTolerance(0);
    compact->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION); compact->Update();
    baseSnapshot->DeepCopy(compact->GetOutput());
    auto* pvview = vtkPVRenderView::SafeDownCast(view->getProxy()->GetClientSideObject());
    auto* props = pvview->GetNonCompositedRenderer()->GetViewProps();
    int handles = 0;
    props->InitTraversal();
    while (auto* prop = props->GetNextProp()) handles += vtkPointHandleRepresentation3D::SafeDownCast(prop) ? 1 : 0;
    require(handles == 3, "Selected item must show exactly three handles");
    list->item(0)->setSelected(true); events();
    int multiHandles = 0;
    props->InitTraversal();
    while (auto* prop = props->GetNextProp())
      multiHandles += vtkPointHandleRepresentation3D::SafeDownCast(prop) ? 1 : 0;
    require(list->item(0)->isSelected() && list->item(1)->isSelected() && multiHandles == 6,
      "Selecting two paths did not show three handles for each");
    list->item(0)->setSelected(false);
    list->setCurrentRow(1); events();
    handles = 0;
    props->InitTraversal();
    while (auto* prop = props->GetNextProp())
      handles += vtkPointHandleRepresentation3D::SafeDownCast(prop) ? 1 : 0;
    require(handles == 3 && !list->item(0)->isSelected(),
      "Returning to one path left the other path's handles visible");
    const auto checkHandlesOnPreview = [&](const char* stage)
    {
      vtkPolyData* selected = nullptr;
      props->InitTraversal();
      while (auto* prop = props->GetNextProp())
      {
        auto* actor = vtkActor::SafeDownCast(prop);
        auto* mapper = actor ? vtkPolyDataMapper::SafeDownCast(actor->GetMapper()) : nullptr;
        if (mapper && actor->GetProperty()->GetColor()[0] > 0.9) selected = mapper->GetInput();
      }
      require(selected && selected->GetNumberOfPoints() > 0, "Selected preview missing");
      props->InitTraversal();
      while (auto* prop = props->GetNextProp())
      {
        auto* rep = vtkPointHandleRepresentation3D::SafeDownCast(prop);
        if (!rep) continue;
        double world[3], onLine[3]; rep->GetWorldPosition(world);
        selected->GetPoint(selected->FindPoint(world), onLine);
        double distance = 0;
        for (int axis = 0; axis < 3; ++axis) distance += std::pow(world[axis] - onLine[axis], 2);
        if (distance >= 1e-14)
          std::cerr << "HANDLE_MISMATCH " << stage << " world=" << world[0] << ',' << world[1] << ',' << world[2]
            << " line=" << onLine[0] << ',' << onLine[1] << ',' << onLine[2] << '\n';
        require(distance < 1e-14, "A handle detached from the widget preview line");
      }
    };
    checkHandlesOnPreview("applied");
    // Exercise the actual VTK mouse bindings, rather than moving only table values.
    const auto dragHandle = [&](int which, int dx, int dy)
    {
      auto* renderer = pvview->GetNonCompositedRenderer();
      auto* interactor = view->getRenderViewProxy()->GetInteractor();
      vtkPointHandleRepresentation3D* target = nullptr;
      props->InitTraversal();
      while (auto* prop = props->GetNextProp())
      {
        auto* rep = vtkPointHandleRepresentation3D::SafeDownCast(prop);
        if (!rep) continue;
        const double* color = rep->GetProperty()->GetColor();
        if ((which == 1 && color[0] > 0.9) || (which == 0 && color[1] > 0.9)) target = rep;
      }
      require(target != nullptr, "Handle for dragging not found");
      double world[3], display[3]; target->GetWorldPosition(world);
      renderer->SetWorldPoint(world[0], world[1], world[2], 1); renderer->WorldToDisplay();
      renderer->GetDisplayPoint(display);
      const int x = static_cast<int>(std::lround(display[0]));
      const int y = static_cast<int>(std::lround(display[1]));
      vtkIdType expected = -1;
      double best = std::numeric_limits<double>::infinity(), depth = best;
      for (vtkIdType id = 0; id < baseSnapshot->GetNumberOfPoints(); ++id)
      {
        double candidate[3], projected[3]; baseSnapshot->GetPoint(id, candidate);
        renderer->SetWorldPoint(candidate[0], candidate[1], candidate[2], 1);
        renderer->WorldToDisplay(); renderer->GetDisplayPoint(projected);
        if (projected[2] < 0 || projected[2] > 1) continue;
        const double distance = std::pow(projected[0] - x - dx, 2) + std::pow(projected[1] - y - dy, 2);
        if (distance < best - 1e-9 || (std::abs(distance - best) <= 1e-9 && projected[2] < depth))
        { expected = id; best = distance; depth = projected[2]; }
      }
      interactor->SetEventInformation(x, y);
      interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
      interactor->InvokeEvent(vtkCommand::LeftButtonPressEvent);
      interactor->SetEventInformation(x + dx, y + dy);
      interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
      interactor->InvokeEvent(vtkCommand::LeftButtonReleaseEvent);
      events();
      return expected;
    };
    for (int parallel : {0, 1})
    {
      vtkSMPropertyHelper(view->getProxy(), "CameraParallelProjection").Set(parallel);
      view->getProxy()->UpdateVTKObjects(); view->render(); events();
      const auto expectedA = dragHandle(0, 24, -12);
      double screenPicked[3]; baseSnapshot->GetPoint(expectedA, screenPicked);
      for (int axis = 0; axis < 3; ++axis)
        require(property->GetUncheckedElement(9 + axis) == screenPicked[axis],
          "Endpoint did not choose the nearest screen-space centerline sample");
      // A changed while P still displays its resolved position from Apply.
      checkHandlesOnPreview("A after Apply");
      panel->reset(); events();
    }
    const auto beforeDrag = output->GetMTime();
    for (int parallel : {0, 1})
    {
      auto* camera = view->getRenderViewProxy();
      vtkSMPropertyHelper(camera, "CameraParallelProjection").Set(parallel);
      camera->UpdateVTKObjects(); view->render(); events();
      camera->SynchronizeCameraProperties();
      double oldPosition[3], oldFocal[3], oldUp[3];
      vtkSMPropertyHelper(camera, "CameraPosition").Get(oldPosition, 3);
      vtkSMPropertyHelper(camera, "CameraFocalPoint").Get(oldFocal, 3);
      vtkSMPropertyHelper(camera, "CameraViewUp").Get(oldUp, 3);
      const double oldScale = vtkSMPropertyHelper(camera, "CameraParallelScale").GetAsDouble();
      const double beforeP = property->GetUncheckedElement(12);
      dragHandle(1, 22, 9);
      require(std::abs(property->GetUncheckedElement(12) - beforeP) > 1e-5 && output->GetMTime() == beforeDrag,
        "P handle did not move freely without calculating centerlines");
      double position[3], focal[3], center[3], up[3];
      vtkSMPropertyHelper(camera, "CameraPosition").Get(position, 3);
      vtkSMPropertyHelper(camera, "CameraFocalPoint").Get(focal, 3);
      vtkSMPropertyHelper(camera, "CenterOfRotation").Get(center, 3);
      vtkSMPropertyHelper(camera, "CameraViewUp").Get(up, 3);
      for (int axis = 0; axis < 3; ++axis)
      {
        const double p = property->GetUncheckedElement(12 + axis);
        require(std::abs(center[axis] - p) < 1e-9,
          "P release did not set the orbit center");
        require(std::abs(position[axis] - oldPosition[axis]) < 1e-9 &&
          std::abs(focal[axis] - oldFocal[axis]) < 1e-9 &&
          std::abs(up[axis] - oldUp[axis]) < 1e-9, "P release moved the camera or focal point");
      }
      require(std::abs(vtkSMPropertyHelper(camera, "CameraParallelScale").GetAsDouble() - oldScale) < 1e-9,
        "P centering changed camera scale");
      checkHandlesOnPreview("P drag");
    }
    dragHandle(0, 24, -12);
    double anchor[3];
    for (int axis = 0; axis < 3; ++axis) anchor[axis] = property->GetUncheckedElement(9 + axis);
    const auto picked = baseSnapshot->FindPoint(anchor);
    double snapped[3]; baseSnapshot->GetPoint(picked, snapped);
    require(anchor[0] == snapped[0] && anchor[1] == snapped[1] && anchor[2] == snapped[2],
      "A handle did not snap back to an existing centerline sample on release");
    checkHandlesOnPreview("A drag");
    panel->reset(); events();
    // Optional downstream branch processing must not erase editor path identity.
    for (auto* check : panel->findChildren<QCheckBox*>())
      if (check->text() == "Compute attributes" || check->text() == "Extract branches" ||
        check->text() == "Compute geometry") check->setChecked(true);
    panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    require(output->GetPointData()->GetArray("Abscissas") &&
      output->GetCellData()->GetArray("GroupIds") && output->GetCellData()->GetArray("Length"),
      "Optional centerline post-processing failed");
    bool highlighted = false;
    props->InitTraversal();
    while (auto* prop = props->GetNextProp())
    {
      auto* actor = vtkActor::SafeDownCast(prop);
      auto* mapper = actor ? vtkPolyDataMapper::SafeDownCast(actor->GetMapper()) : nullptr;
      if (mapper && actor->GetProperty()->GetColor()[0] > 0.9)
        highlighted |= mapper->GetInput()->GetNumberOfLines() > 0;
    }
    require(highlighted, "Post-processing lost the selected path highlight");
    // A rebuilt property panel reads saved paths; disabling omits paths but keeps the list.
    {
      pqProxyWidget restored(proxy); restored.filterWidgets(); events();
      auto* saved = restored.findChild<QListWidget*>("SHYXInnerSeedPathList");
      require(saved && saved->count() == 2, "Reopening the panel lost saved items");
    }
    enable->setChecked(false); panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    require(output->GetNumberOfLines() == baseLines && property->GetNumberOfElements() == 18,
      "Disabling did not omit paths while preserving items");
    enable->setChecked(true); events();
    list->setCurrentRow(1); remove->click(); events();
    require(list->count() == 1, "Remove did not delete the selected item");
    panel->reset(); events();
    require(list->count() == 2 && !enable->isChecked(), "Reset did not restore saved enable/list state");
    enable->setChecked(true); panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    scroll->ensureWidgetVisible(list); events();
    require(window.grab().save("inner-seed-editor.png"), "Panel screenshot failed");
    list->setCurrentRow(1); remove->click(); list->setCurrentRow(0); remove->click();
    panel->apply(); proxy->UpdatePipeline(); filter->updatePipeline(); events();
    require(property->GetNumberOfElements() == 0 && output->GetNumberOfLines() == baseLines,
      "Removing all items retained stale extra paths");
    const QString logRoot = qEnvironmentVariable("VESPA_LOG_DIR");
    if (!logRoot.isEmpty())
    {
      QByteArray log;
      QDirIterator files(logRoot, {"centerlines.log"}, QDir::Files, QDirIterator::Subdirectories);
      while (files.hasNext())
      {
        const QString file = files.next();
        if (!QFileInfo(file).dir().dirName().endsWith("_" + QString::number(QCoreApplication::applicationPid()))) continue;
        QFile stream(file);
        if (stream.open(QIODevice::ReadOnly)) log += stream.readAll();
      }
      require(log.contains("inner_prefix_cache=partial  requested=3  reused=2  recomputed=1  fast_marching_solves=1"),
        "Appending a path did not report two reused paths and one numerical solve");
      require(log.contains("inner_prefix_cache=hit  requested=2  reused=2  recomputed=0  fast_marching_solves=0"),
        "Unchanged/postprocess-only Apply did not reuse the entire prefix");
      require(log.contains("inner_prefix_cache=hit  requested=0  reused=0  recomputed=0  fast_marching_solves=0"),
        "Clearing the list did not remove cached entries without solving");
    }
    std::cout << "INNER_SEED_EDITOR_PASS: plugin load, capped tube, default mapping, enable/list, "
      "add/edit/select, free P, three handles, multi-select handles, mouse dragging P/A, Apply, post-processing highlight, reopening, disable, Reset, remove all\n";
    window.hide(); events();
  }
  catch (const std::exception& error)
  {
    std::cerr << "INNER_SEED_EDITOR_FAIL: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
