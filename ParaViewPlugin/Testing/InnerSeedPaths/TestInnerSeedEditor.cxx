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
    enable->setChecked(true); events();
    require(list->isVisible() && add->isEnabled(), "Enabling did not show a usable list");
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
    auto* pvview = vtkPVRenderView::SafeDownCast(view->getProxy()->GetClientSideObject());
    auto* props = pvview->GetNonCompositedRenderer()->GetViewProps();
    int handles = 0;
    props->InitTraversal();
    while (auto* prop = props->GetNextProp()) handles += vtkPointHandleRepresentation3D::SafeDownCast(prop) ? 1 : 0;
    require(handles == 3, "Selected item must show exactly three handles");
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
      interactor->SetEventInformation(x, y);
      interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
      interactor->InvokeEvent(vtkCommand::LeftButtonPressEvent);
      interactor->SetEventInformation(x + dx, y + dy);
      interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
      interactor->InvokeEvent(vtkCommand::LeftButtonReleaseEvent);
      events();
    };
    const auto beforeDrag = output->GetMTime();
    const double beforeP = property->GetUncheckedElement(12);
    dragHandle(1, 22, 9);
    require(std::abs(property->GetUncheckedElement(12) - beforeP) > 1e-5 && output->GetMTime() == beforeDrag,
      "P handle did not move freely without calculating centerlines");
    dragHandle(0, 24, -12);
    double anchor[3];
    for (int axis = 0; axis < 3; ++axis) anchor[axis] = property->GetUncheckedElement(9 + axis);
    const auto picked = baseSnapshot->FindPoint(anchor);
    double snapped[3]; baseSnapshot->GetPoint(picked, snapped);
    require(anchor[0] == snapped[0] && anchor[1] == snapped[1] && anchor[2] == snapped[2],
      "A handle did not snap back to an existing centerline sample on release");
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
    std::cout << "INNER_SEED_EDITOR_PASS: plugin load, capped tube, default mapping, enable/list, "
      "add/edit/select, free P, three handles, mouse dragging P/A, Apply, post-processing highlight, reopening, disable, Reset, remove all\n";
    window.hide(); events();
  }
  catch (const std::exception& error)
  {
    std::cerr << "INNER_SEED_EDITOR_FAIL: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
