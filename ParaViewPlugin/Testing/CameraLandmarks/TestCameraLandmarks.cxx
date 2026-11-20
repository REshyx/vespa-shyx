#include <pqActiveObjects.h>
#include <pqPVApplicationCore.h>
#include <pqInterfaceTracker.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqProxyWidget.h>
#include <pqRenderView.h>
#include <pqServerResource.h>
#include <pqStandardPropertyWidgetInterface.h>
#include <QApplication>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QPushButton>
#include <QPixmap>
#include <QSurfaceFormat>
#include <QToolButton>
#include <QTreeView>
#include <QVTKRenderWindowAdapter.h>
#include <vtkAlgorithm.h>
#include <vtkCamera.h>
#include <vtkCellData.h>
#include <vtkFieldData.h>
#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkRenderer.h>
#include <vtkPVXMLElement.h>
#include <vtkSmartPointer.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMRenderViewProxy.h>
#include <vtkSMSourceProxy.h>
#include <vtkStringArray.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>


namespace
{
void require(bool value, const char* message)
{
  if (!value) { throw std::runtime_error(message); }
}
void near(double actual, double expected)
{
  require(std::isfinite(actual) && std::abs(actual - expected) < 1e-7, "Numeric mismatch");
}
void events()
{
  for (int i = 0; i < 4; ++i) { QApplication::processEvents(); }
}
void set(vtkSMProxy* proxy, const char* name, const char* value)
{
  vtkSMPropertyHelper(proxy, name).Set(value);
}
vtkPolyData* output(vtkSMSourceProxy* proxy)
{
  proxy->UpdateVTKObjects();
  proxy->UpdatePipeline();
  auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
  require(algorithm != nullptr, "Missing algorithm");
  auto* data = vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0));
  require(data != nullptr, "Missing polydata");
  return data;
}
}

int main(int argc, char** argv)
{
  if (argc != 2) { return 2; }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPACameraLandmarksTest");
  QCoreApplication::setApplicationName("CameraLandmarksTest");
  try
  {
    pqPVApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
      pqPluginManager::NOTLOADED, qPrintable(error));
    auto* source = builder->createSource("sources", "SHYXCameraLandmarks", server);
    require(source != nullptr, "Source missing from actual plugin");
    auto* proxy = source->getSourceProxy();
    require(output(proxy)->GetNumberOfPoints() == 0, "Empty source must be valid");
    set(proxy, "CameraNames", "Front\nSide\nTop");
    set(proxy, "CameraPositions", "1,2,23\n35,4,5\n7,38,9");
    set(proxy, "CameraFocalPoints", "1,2,3\n5,4,5\n7,8,9");
    set(proxy, "CameraViewUps", "0,1,0\n0,0,1\n0,0,1");
    set(proxy, "CameraLens", "35,2,0\n45,3,1\n50,4,0");
    set(proxy, "CameraVisibilities", "1\n0\n1");
    vtkSMPropertyHelper(proxy, "MarkerRadius").Set(2.0);
    auto* mesh = output(proxy);
    require(mesh->GetNumberOfPolys() > 0 && mesh->GetNumberOfVerts() == 0, "Expected sphere surfaces");
    auto* ids = mesh->GetPointData()->GetArray("CameraIndex");
    auto* labels = vtkStringArray::SafeDownCast(mesh->GetPointData()->GetAbstractArray("CameraName"));
    require(ids && labels && mesh->GetCellData()->GetArray("CameraIndex"), "Missing marker arrays");
    std::array<std::array<double, 6>, 2> bounds = {{{1e30,-1e30,1e30,-1e30,1e30,-1e30},
                                                 {1e30,-1e30,1e30,-1e30,1e30,-1e30}}};
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
    {
      const int id = static_cast<int>(ids->GetTuple1(i));
      require(id == 0 || id == 2, "Hidden marker present or row indices renumbered");
      require(labels->GetValue(i) == (id == 0 ? "Front" : "Top"), "Name/id mismatch");
      double point[3]; mesh->GetPoint(i, point);
      auto& b = bounds[id == 0 ? 0 : 1];
      for (int axis = 0; axis < 3; ++axis)
      {
        b[axis*2] = std::min(b[axis*2], point[axis]);
        b[axis*2+1] = std::max(b[axis*2+1], point[axis]);
      }
    }
    for (int i = 0; i < 2; ++i)
    {
      for (int axis = 0; axis < 3; ++axis)
      {
        near((bounds[i][axis*2] + bounds[i][axis*2+1]) / 2, (i == 0 ? 1 : 7) + axis);
      }
      near(bounds[i][5] - bounds[i][4], 4.0);
    }
    set(proxy, "CameraVisibilities", "0\n0\n0");
    mesh = output(proxy);
    require(mesh->GetNumberOfPoints() == 0 &&
      mesh->GetFieldData()->GetArray("CameraFocalPoints")->GetNumberOfTuples() == 3,
      "All hidden must preserve complete preset metadata");
    vtkSMPropertyHelper(proxy, "MarkerRadius").Set(0.0);
    set(proxy, "CameraVisibilities", "1\n0\n0");
    mesh = output(proxy);
    double automaticBounds[6]; mesh->GetBounds(automaticBounds);
    near(automaticBounds[5] - automaticBounds[4], 0.4);
    set(proxy, "CameraVisibilities", "0");
    mesh = output(proxy);
    require(mesh->GetPointData()->GetArray("CameraIndex")->GetRange()[0] == 1,
      "Missing visibility rows must default to visible");
    set(proxy, "CameraVisibilities", "1\n0\n1");
    mesh = output(proxy);

    auto* view = qobject_cast<pqRenderView*>(builder->createView("RenderView", server));
    require(view != nullptr, "No render view");
    pqActiveObjects::instance().setActiveView(view);
    view->widget()->resize(700, 450);
    auto* representation = builder->createDataRepresentation(source->getOutputPort(0), view);
    require(representation != nullptr, "Cannot display landmarks");
    pqProxyWidget panel(proxy);
    panel.setView(view);
    panel.resize(520, 400);
    panel.filterWidgets(); events();
    auto* tree = panel.findChild<QTreeView*>("SHYXCameraAdjustTable");
    require(tree != nullptr && tree->model()->rowCount() == 3, "Actual plugin table missing");
    auto* model = tree->model();
    require(!tree->isColumnHidden(0) && tree->isColumnHidden(3), "Expected compact landmark columns");
    auto clickApply = [&](int row) {
      auto* button = qobject_cast<QToolButton*>(tree->indexWidget(model->index(row, 7)));
      require(button != nullptr, "Missing row Apply after rebuild");
      const auto before = mesh->GetMTime();
      button->click(); events();
      require(mesh->GetMTime() == before, "Applying a camera reran source geometry");
    };
    clickApply(1); // This marker is hidden, and its camera uses parallel projection.
    double focal[3], position[3], center[3];
    vtkSMPropertyHelper(view->getProxy(), "CameraFocalPoint").Get(focal, 3);
    vtkSMPropertyHelper(view->getProxy(), "CameraPosition").Get(position, 3);
    vtkSMPropertyHelper(view->getProxy(), "CenterOfRotation").Get(center, 3);
    for (int axis = 0; axis < 3; ++axis)
    {
      near(focal[axis], axis == 1 ? 4 : 5); near(center[axis], focal[axis]);
      near(position[axis], axis == 0 ? 35 : (axis == 1 ? 4 : 5));
    }
    near(vtkSMPropertyHelper(view->getProxy(), "CameraViewAngle").GetAsDouble(), 45);
    near(vtkSMPropertyHelper(view->getProxy(), "CameraParallelScale").GetAsDouble(), 3);
    require(vtkSMPropertyHelper(view->getProxy(), "CameraParallelProjection").GetAsInt() == 1,
      "Projection not restored");
    clickApply(0);
    require(vtkSMPropertyHelper(view->getProxy(), "CameraParallelProjection").GetAsInt() == 0,
      "Perspective not restored");

    // Exercise the actual eye click signal, then Reset, then Apply.
    auto eye = [&](int row) {
      require(QMetaObject::invokeMethod(tree, "clicked", Q_ARG(QModelIndex, model->index(row, 0))),
        "Eye signal failed"); events();
    };
    eye(0);
    panel.reset(); events();
    require(model->index(0,0).data(Qt::UserRole+4).toBool(), "Reset did not restore visibility");
    eye(0); panel.apply(); mesh = output(proxy); events();
    require(mesh->GetPointData()->GetArray("CameraIndex")->GetRange()[0] == 2,
      "Eye did not remove correct focal sphere");
    require(QMetaObject::invokeMethod(tree->header(), "sectionClicked", Q_ARG(int, 0)), "Header signal");
    panel.apply(); mesh = output(proxy); events();
    require(QString(vtkSMPropertyHelper(proxy, "CameraVisibilities").GetAsString()) == "1\n1\n1",
      "Header did not show all");
    QMetaObject::invokeMethod(tree->header(), "sectionClicked", Q_ARG(int, 0));
    panel.apply(); mesh = output(proxy); events();
    require(mesh->GetNumberOfPoints() == 0, "Header did not hide all");

    auto press = [&](const char* label) {
      for (auto* button : panel.findChildren<QPushButton*>())
      {
        if (button->text() == QLatin1String(label)) { button->click(); events(); return; }
      }
      throw std::runtime_error("Toolbar button missing");
    };
    tree->selectionModel()->select(model->index(1,2), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    press("Update selected");
    require(!model->index(1,0).data(Qt::UserRole+4).toBool(), "Update lost hidden state");
    panel.reset(); events();
    tree->selectionModel()->select(model->index(0,2), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    press("Delete selected");
    clickApply(0); // Former Side row must now be row zero.
    near(vtkSMPropertyHelper(view->getProxy(), "CameraPosition").GetAsDouble(), 35);
    panel.reset(); events();
    require(model->rowCount() == 3, "Reset lost deleted row");

    // Capture the live vtkCamera, as happens after mouse interaction.
    auto* camera = view->getRenderViewProxy()->GetRenderer()->GetActiveCamera();
    camera->SetPosition(11, 12, 33); camera->SetFocalPoint(11, 12, 13);
    camera->SetViewUp(0,1,0);
    press("Add (current camera)");
    require(model->rowCount() == 4 && model->index(3,0).data(Qt::UserRole+4).toBool(),
      "Add did not create visible preset");
    panel.apply(); mesh = output(proxy); events();
    double captured[3]; mesh->GetFieldData()->GetArray("CameraFocalPoints")->GetTuple(3, captured);
    for (int axis = 0; axis < 3; ++axis) { near(captured[axis], 11 + axis); }
    clickApply(3);

    // Missing active RenderView must not create incomplete presets.
    pqActiveObjects::instance().setActiveView(nullptr);
    press("Add (current camera)");
    require(model->rowCount() == 4, "No-view capture added a broken row");
    pqActiveObjects::instance().setActiveView(view);

    // Serialize and reload the proxy through ParaView's real state format.
    vtkSmartPointer<vtkPVXMLElement> state;
    state.TakeReference(proxy->SaveXMLState(nullptr));
    auto* restored = builder->createSource("sources", "SHYXCameraLandmarks", server)->getSourceProxy();
    require(restored->LoadXMLState(state, nullptr) != 0, "State load failed");
    auto* restoredMesh = output(restored);
    require(restoredMesh->GetFieldData()->GetArray("CameraFocalPoints")->GetNumberOfTuples() == 4 &&
      QString(vtkSMPropertyHelper(restored, "CameraVisibilities").GetAsString()) == "0\n0\n0\n1",
      "Saved presets or visibility not restored");
    pqProxyWidget restoredPanel(restored); restoredPanel.filterWidgets(); events();
    auto* restoredTree = restoredPanel.findChild<QTreeView*>("SHYXCameraAdjustTable");
    require(restoredTree && restoredTree->model()->rowCount() == 4, "Restored panel missing rows");
    require(!restoredTree->model()->index(0,0).data(Qt::UserRole+4).toBool() &&
      restoredTree->model()->index(3,0).data(Qt::UserRole+4).toBool(), "Restored eyes wrong");

    // Deleting multiple rows keeps the remaining camera button attached to its preset.
    tree->selectionModel()->select(model->index(1,2), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    tree->selectionModel()->select(model->index(3,2), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    press("Delete selected");
    require(model->rowCount() == 2, "Multiple-row deletion failed");
    clickApply(1);
    near(vtkSMPropertyHelper(view->getProxy(), "CameraFocalPoint").GetAsDouble(), 7);
    panel.reset(); events();

    // Original Camera Adjust remains a point source at camera positions.
    auto* legacy = builder->createSource("sources", "SHYXCameraAdjust", server)->getSourceProxy();
    set(legacy,"CameraNames","Old"); set(legacy,"CameraPositions","20,30,40");
    auto* oldOutput = output(legacy);
    require(oldOutput->GetNumberOfPoints() == 1 && oldOutput->GetNumberOfVerts() == 1,
      "Original Camera Adjust output changed");
    double oldPoint[3]; oldOutput->GetPoint(0, oldPoint);
    near(oldPoint[0],20); near(oldPoint[1],30); near(oldPoint[2],40);
    panel.grab().save("camera-landmarks-panel.png");
    view->widget()->grab().save("camera-landmarks-view.png");
    std::cerr << "CAMERA_LANDMARKS_PASS: plugin/source, focal spheres, radius, row ids/names, "
      "visibility/Reset/header, per-row cameras/projection/rotation center, no camera-triggered execution, "
      "delete/rebuild, live-camera capture, state round trip, legacy output\n";
  }
  catch (const std::exception& error)
  {
    std::cerr << "CAMERA_LANDMARKS_FAIL: " << error.what() << '\n'; return 1;
  }
  return 0;
}
