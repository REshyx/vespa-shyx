#include <pqActiveObjects.h>
#include <pqApplicationCore.h>
#include <pqInterfaceTracker.h>
#include <pqStandardPropertyWidgetInterface.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqProxyWidget.h>
#include <pqRenderView.h>
#include <pqServerResource.h>
#include <QApplication>
#include <QCheckBox>
#include <QPushButton>
#include <QPixmap>
#include <QSurfaceFormat>
#include <QToolButton>
#include <QTreeView>
#include <QVTKRenderWindowAdapter.h>
#include <vtkAlgorithm.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkIntArray.h>
#include <vtkPointData.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkTrivialProducer.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMSourceProxy.h>
#include <vtkSMStringVectorProperty.h>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
  if (!condition)
  {
    throw std::runtime_error(message);
  }
}

void near(double actual, double expected)
{
  require(std::isfinite(actual) && std::abs(actual - expected) < 1e-7, "Numeric mismatch");
}
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: TestOpeningTable VESPAPlugin.dll\n";
    return 2;
  }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPAOpeningTableTest");
  QCoreApplication::setApplicationName("OpeningTableTest");
  try
  {
    pqApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(
      new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
        pqPluginManager::NOTLOADED, qPrintable(error));

    // Two disconnected square caps: +Z at the origin, +X at (10, 0, 0).
    vtkNew<vtkPoints> points;
    const double coordinates[][3] = {
      {0,0,0}, {-1,-1,0}, {1,-1,0}, {1,1,0}, {-1,1,0},
      {10,0,0}, {10,-2,-2}, {10,2,-2}, {10,2,2}, {10,-2,2}};
    for (const auto& p : coordinates)
    {
      points->InsertNextPoint(p);
    }
    vtkNew<vtkCellArray> cells;
    vtkNew<vtkIntArray> labels;
    labels->SetName("EndpointIndex");
    vtkNew<vtkIntArray> emptyLabels;
    emptyLabels->SetName("EmptyOpenings");
    for (vtkIdType base : {0, 5})
    {
      for (vtkIdType i = 0; i < 4; ++i)
      {
        const vtkIdType triangle[] = {base, base + 1 + i, base + 1 + (i + 1) % 4};
        cells->InsertNextCell(3, triangle);
        labels->InsertNextValue(base == 0 ? 1 : 2);
        emptyLabels->InsertNextValue(0);
      }
    }
    vtkNew<vtkPolyData> mesh;
    mesh->SetPoints(points);
    mesh->SetPolys(cells);
    mesh->GetCellData()->AddArray(labels);
    mesh->GetCellData()->AddArray(emptyLabels);
    vtkNew<vtkIntArray> alternate;
    alternate->DeepCopy(labels); alternate->SetName("AlternateOpenings");
    mesh->GetCellData()->AddArray(alternate);
    auto* input = builder->createSource("sources", "TrivialProducer", server);
    auto* producer = vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject());
    require(producer != nullptr, "Missing trivial producer");
    producer->SetOutput(mesh);
    input->getSourceProxy()->UpdatePipeline();
    auto* filter = builder->createFilter("filters", "SHYXVmtkOpeningCenterlines", input);
    require(filter != nullptr, "Filter creation failed");
    auto* proxy = filter->getSourceProxy();
    vtkSMPropertyHelper(proxy, "ThresholdArrayName").SetInputArrayToProcess(1, "EndpointIndex");
    vtkSMPropertyHelper(proxy,"CalculateCenterline").Set(1);
    proxy->UpdateVTKObjects();
    auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    const auto beforeCreate = algorithm->GetOutputDataObject(1)->GetMTime();

    auto* view = qobject_cast<pqRenderView*>(builder->createView("RenderView", server));
    require(view != nullptr, "RenderView creation failed");
    view->widget()->resize(800, 400);
    pqActiveObjects::instance().setActiveView(view);
    pqProxyWidget panel(proxy);
    panel.setView(view);
    panel.resize(650, 850);
    panel.filterWidgets();
    for (int i=0;i<4;++i) { QApplication::processEvents(); }
    auto* tree = panel.findChild<QTreeView*>("SHYXOpeningTable");
    require(tree != nullptr, "Opening table missing");
    auto* model = tree->model();
    auto* refresh = panel.findChild<QPushButton*>("RefreshOpenings");
    require(refresh != nullptr,"Refresh button missing");
    require(algorithm->GetOutputDataObject(1)->GetMTime()==beforeCreate &&
      vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(1))->GetNumberOfPoints()==0 &&
      vtkSMPropertyHelper(proxy,"CalculateCenterline").GetAsInt()==1,
      "Automatic detection executed or applied the edited centerline filter");
    require(model->rowCount() == 2 && model->columnCount() == 4, "Initial table shape");
    require(model->index(0, 2).data().toString() == "SeedPoint: 0", "Seed sort order");
    require(model->index(1, 2).data().toString() == "SeedPoint: 5", "Seed sort order");
    auto clickZoom = [&](int row) {
      auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
      const auto outputTime = algorithm->GetOutputDataObject(1)->GetMTime();
      auto* button = qobject_cast<QToolButton*>(
          tree->indexWidget(model->index(row, model->columnCount() - 1)));
      require(button != nullptr, "Zoom button missing after rebuild");
      button->click();
      require(algorithm->GetOutputDataObject(1)->GetMTime() == outputTime,
          "Locating an opening unexpectedly reran the pipeline");
    };
    auto checkCamera = [&](int row) {
      double focal[3], position[3], center[3];
      vtkSMPropertyHelper(view->getProxy(), "CameraFocalPoint").Get(focal, 3);
      vtkSMPropertyHelper(view->getProxy(), "CameraPosition").Get(position, 3);
      vtkSMPropertyHelper(view->getProxy(), "CenterOfRotation").Get(center, 3);
      near(focal[0], row == 0 ? 0 : 10);
      near(focal[1], 0);
      near(focal[2], 0);
      for (int axis = 0; axis < 3; ++axis)
      {
        near(center[axis], focal[axis]);
      }
      const int direction = row == 0 ? 2 : 0;
      require(position[direction] > focal[direction], "Camera must face outward cap normal");
      for (int axis = 0; axis < 3; ++axis)
      {
        if (axis != direction)
        {
          near(position[axis], focal[axis]);
        }
      }
    };
    clickZoom(0);
    checkCamera(0);
    clickZoom(1);
    checkCamera(1);

    // Rebuild the columns repeatedly; the action must stay on the last column.
    for (const QString& label : {QString("Add Extra"), QString("Add Extra"), QString("Remove Extra")})
    {
      bool clicked = false;
      for (auto* button : panel.findChildren<QPushButton*>())
      {
        if (button->text() == label)
        {
          button->click();
          clicked = true;
          break;
        }
      }
      require(clicked, "Extra button missing");
      clickZoom(1);
      checkCamera(1);
    }
    require(model->columnCount() == 5, "Extra column count");

    // Choose roles before the first Apply; no detection Apply was needed.
    for (auto* box : panel.findChildren<QCheckBox*>())
    {
      if (box->text()=="Calculate centerline") { box->setChecked(false); }
    }
    model->setData(model->index(0,0), Qt::Checked, Qt::CheckStateRole);
    // Removed rows are omitted from port 1 but keep their camera frames.
    model->setData(model->index(1, 1), Qt::Checked, Qt::CheckStateRole);
    panel.apply();
    proxy->UpdatePipeline();
    proxy->UpdatePropertyInformation();
    QApplication::processEvents();
    require(vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(1))->GetNumberOfPoints() == 1,
        "Removed opening was emitted");
    require(vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(1))->GetPointData()->GetArray("IsInlet")->GetTuple1(0)==1,
      "First Apply lost preselected inlet role");
    clickZoom(1);
    checkCamera(1);
    vtkSMPropertyHelper(view->getProxy(), "CameraParallelProjection").Set(1);
    view->getProxy()->UpdateVTKObjects();
    clickZoom(0);
    checkCamera(0);
    const double aspect = static_cast<double>(view->widget()->width()) / view->widget()->height();
    near(vtkSMPropertyHelper(view->getProxy(), "CameraParallelScale").GetAsDouble(),
        std::sqrt(2.0) / (0.6 * std::min(1.0, aspect)));
    require(panel.grab().save("opening-table.png"), "Could not save panel preview");

    const auto beforeRefresh = algorithm->GetOutputDataObject(1)->GetMTime();
    refresh->click(); QApplication::processEvents();
    require(model->rowCount()==2 && model->index(0,0).data(Qt::CheckStateRole).toInt()==Qt::Checked &&
      model->index(1,1).data(Qt::CheckStateRole).toInt()==Qt::Checked,
      "Refresh lost inlet/remove choices");
    require(algorithm->GetOutputDataObject(1)->GetMTime()==beforeRefresh,"Refresh executed current filter");
    // Extra roles survive same-array Refresh and disappear with an empty result.
    model->setData(model->index(1,1),Qt::Unchecked,Qt::CheckStateRole);
    model->setData(model->index(0,3),1,Qt::UserRole+2);
    model->setData(model->index(1,3),2,Qt::UserRole+2);
    refresh->click(); QApplication::processEvents();
    require(model->index(0,3).data(Qt::UserRole+2).toInt()==1 &&
      model->index(1,3).data(Qt::UserRole+2).toInt()==2,"Refresh lost Extra roles");
    // Geometry changes must update preview camera frames even when names stay identical.
    points->SetPoint(5,12,0,0); points->SetPoint(6,12,-2,-2); points->SetPoint(7,12,2,-2);
    points->SetPoint(8,12,2,2); points->SetPoint(9,12,-2,2); points->Modified(); mesh->Modified();
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    refresh->click(); QApplication::processEvents(); clickZoom(1);
    double movedFocal[3]; vtkSMPropertyHelper(view->getProxy(),"CameraFocalPoint").Get(movedFocal,3);
    near(movedFocal[0],12);
    require(algorithm->GetOutputDataObject(1)->GetMTime()==beforeRefresh,"Geometry refresh modified actual output");
    // Choose a different array without Apply: refresh clears old roles but not actual data.
    auto* threshold = vtkSMStringVectorProperty::SafeDownCast(proxy->GetProperty("ThresholdArrayName"));
    threshold->SetUncheckedElement(4,"EmptyOpenings");
    refresh->click(); QApplication::processEvents();
    require(model->rowCount()==0,"Empty refresh retained removed/Extra rows");
    require(QString(threshold->GetElement(4))=="EndpointIndex" &&
      algorithm->GetOutputDataObject(1)->GetMTime()==beforeRefresh,"Refresh applied pending threshold");
    threshold->SetUncheckedElement(4,"AlternateOpenings");
    refresh->click(); QApplication::processEvents();
    require(model->rowCount()==2 && model->index(0,0).data(Qt::CheckStateRole).toInt()==Qt::Unchecked &&
      model->index(0,3).data(Qt::UserRole+2).toInt()==0,"New threshold inherited old roles");
    model->setData(model->index(0,0),Qt::Checked,Qt::CheckStateRole);
    model->setData(model->index(0,3),1,Qt::UserRole+2);
    model->setData(model->index(1,3),2,Qt::UserRole+2);
    panel.apply(); proxy->UpdatePipeline(); proxy->UpdatePropertyInformation(); QApplication::processEvents();
    auto* seeds = vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(1));
    require(seeds->GetNumberOfPoints()==2 && seeds->GetPointData()->GetArray("IsInlet")->GetTuple1(0)==1,
      "Single Apply after threshold Refresh discarded newly selected roles");
    // Reset and reconstruction must retain applied roles instead of recopying defaults.
    model->setData(model->index(0,0),Qt::Unchecked,Qt::CheckStateRole);
    model->setData(model->index(0,3),0,Qt::UserRole+2);
    model->setData(model->index(1,3),0,Qt::UserRole+2);
    panel.reset(); QApplication::processEvents();
    require(model->index(0,0).data(Qt::CheckStateRole).toInt()==Qt::Checked,"Reset lost applied inlet");
    require(model->index(0,3).data(Qt::UserRole+2).toInt()==1 &&
      model->index(1,3).data(Qt::UserRole+2).toInt()==2,"Reset lost applied Extra roles");
    {
      pqProxyWidget restored(proxy); restored.filterWidgets();
      for (int i=0;i<4;++i) { QApplication::processEvents(); }
      auto* restoredTree = restored.findChild<QTreeView*>("SHYXOpeningTable");
      require(restoredTree && restoredTree->model()->index(0,0).data(Qt::CheckStateRole).toInt()==Qt::Checked,
        "Reconstructed panel lost saved inlet");
      require(restoredTree->model()->index(0,3).data(Qt::UserRole+2).toInt()==1 &&
        restoredTree->model()->index(1,3).data(Qt::UserRole+2).toInt()==2,
        "Reconstructed panel lost saved Extra roles");
    }
    std::cerr << "OPENING_TABLE_CAMERA_PASS: auto-create preview, forced Refresh, unchanged outputs, one-Apply roles, threshold/empty refresh, Extra preservation, Reset/reconstruction, patch normals, row identity, Extra rebuilds, "
                 "removed openings, perspective/parallel, empty-threshold reset\n";
  }
  catch (const std::exception& error)
  {
    std::cerr << "OPENING_TABLE_CAMERA_FAIL: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
