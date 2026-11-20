#include <pqActiveObjects.h>
#include <pqApplicationCore.h>
#include <pqInterfaceTracker.h>
#include <pqStandardPropertyWidgetInterface.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqProxyWidget.h>
#include <pqRenderView.h>
#include <pqSelectionInputWidget.h>
#include <pqSelectionManager.h>
#include <pqOutputPort.h>
#include <pqServerResource.h>
#include <QApplication>
#include <QCheckBox>
#include <QSpinBox>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QToolButton>
#include <QVTKRenderWindowAdapter.h>
#include <vtkAlgorithm.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkIntArray.h>
#include <vtkFeatureEdges.h>
#include <vtkIdList.h>
#include <vtkSelectionNode.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkTrivialProducer.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMUncheckedPropertyHelper.h>
#include <vtkSMSourceProxy.h>
#include <vtkSMStringVectorProperty.h>
#include <vtkSMSessionProxyManager.h>
#include <vtkSMSelectionHelper.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <array>
#include <map>
#include <sstream>
#include <locale>

namespace
{
void require(bool condition, const char* message)
{
  if (!condition) { throw std::runtime_error(message); }
}
void near(double a, double b)
{
  require(std::isfinite(a) && std::abs(a-b) < 1e-7, "Numeric mismatch");
}
int boundaryEdges(vtkPolyData* mesh)
{
  vtkNew<vtkFeatureEdges> edges;
  edges->SetInputData(mesh);
  edges->BoundaryEdgesOn();
  edges->FeatureEdgesOff();
  edges->ManifoldEdgesOff();
  edges->NonManifoldEdgesOff();
  edges->Update();
  return static_cast<int>(edges->GetOutput()->GetNumberOfCells());
}
void process()
{
  for (int i = 0; i < 4; ++i) { QApplication::processEvents(); }
}
}
int main(int argc, char** argv)
{
  if (argc != 2) { return 2; }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPAHoleFillTest");
  QCoreApplication::setApplicationName("HoleFillTest");
  try
  {
    pqApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(
      new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    pqSelectionManager selectionManager;
    core.registerManager("SELECTION_MANAGER", &selectionManager);
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
      pqPluginManager::NOTLOADED, qPrintable(error));
    // Open tapered square tube, areas 4 and 16. Walls have outward winding.
    vtkNew<vtkPoints> points;
    const double coords[][3] = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0},
      {-2,-2,4},{2,-2,4},{2,2,4},{-2,2,4}};
    for (const auto& p : coords) { points->InsertNextPoint(p); }
    vtkNew<vtkCellArray> cells;
    for (vtkIdType i = 0; i < 4; ++i)
    {
      const vtkIdType j = (i+1)%4;
      const vtkIdType a[] = {i,j,j+4}, b[] = {i,j+4,i+4};
      cells->InsertNextCell(3,a); cells->InsertNextCell(3,b);
    }
    vtkNew<vtkPolyData> mesh;
    mesh->SetPoints(points); mesh->SetPolys(cells);
    auto* input = builder->createSource("sources", "TrivialProducer", server);
    auto* producer = vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject());
    producer->SetOutput(mesh);
    input->getSourceProxy()->UpdatePipeline();
    auto* filter = builder->createFilter("filters", "SHYXHoleFillFilter", input);
    require(filter != nullptr, "Filter creation failed");
    auto* proxy = filter->getSourceProxy();
    require(!proxy->GetProperty("FillAllHoles"),"Obsolete all-holes override is still exposed");
    vtkSMPropertyHelper(proxy,"FairingContinuity").Set(0);
    proxy->UpdateVTKObjects();
    auto update = [&] { proxy->UpdatePipeline(); proxy->UpdatePropertyInformation(); process(); };
    update();
    auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    auto output = [&] { return vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0)); };
    require(boundaryEdges(output()) == 0, "Default Apply must fill all holes with both switches off");
    auto* view = qobject_cast<pqRenderView*>(builder->createView("RenderView",server));
    view->widget()->resize(800,400);
    pqActiveObjects::instance().setActiveView(view);
    pqProxyWidget panel(proxy);
    panel.setView(view); panel.resize(650,700);
    panel.setAttribute(Qt::WA_DontShowOnScreen);
    panel.show(); panel.filterWidgets(); process();
    auto* table = panel.findChild<QTableWidget*>("SHYXHoleFillOpeningTable");
    auto* selectionWidget = panel.findChild<pqSelectionInputWidget*>();
    auto checkbox = [&](const QString& label) -> QCheckBox* {
      for (auto* box : panel.findChildren<QCheckBox*>())
      {
        if (box->text()==label) { return box; }
      }
      throw std::runtime_error("Missing section checkbox");
    };
    auto* useSelection = checkbox("Remove selection");
    auto* enableOpenings = checkbox("Detect all openings");
    auto* refresh = panel.findChild<QPushButton*>("RefreshOpenings");
    auto* fairing = panel.findChild<QWidget*>("HoleFillFairingControls");
    auto* continuity = panel.findChild<QSpinBox*>("FairingContinuity");
    require(fairing && continuity && fairing->isVisibleTo(&panel),"Fairing must be visible with both switches off");
    require(refresh != nullptr,"Refresh openings button missing");
    require(table && selectionWidget,"Missing optional section widgets");
    require(!useSelection->isChecked() && !enableOpenings->isChecked(),"Sections should default off");
    require(!table->isVisibleTo(&panel) && !selectionWidget->isVisibleTo(&panel),
      "Optional sections visible before checking");
    require(table->rowCount()==2,"Applied default fill should retain both input rim descriptions");
    panel.resize(650,panel.sizeHint().height());
    require(panel.grab().save("hole-fill-default.png"),"Default panel preview failed");
    panel.resize(650,700);
    // A stored selection is ignored until the user explicitly enables its section.
    vtkSmartPointer<vtkSMProxy> selectedSource;
    selectedSource.TakeReference(proxy->GetSessionProxyManager()->NewProxy("sources","IDSelectionSource"));
    const vtkIdType selectedIds[] = {-1,0};
    vtkSMPropertyHelper(selectedSource,"IDs").Set(selectedIds,2);
    vtkSMPropertyHelper(selectedSource,"FieldType").Set(vtkSelectionNode::CELL);
    selectedSource->UpdateVTKObjects();
    vtkSmartPointer<vtkSMProxy> selected;
    selected.TakeReference(vtkSMSelectionHelper::NewAppendSelectionsFromSelectionSource(vtkSMSourceProxy::SafeDownCast(selectedSource)));
    selectionWidget->setSelection(selected);
    panel.apply(); update();
    require(boundaryEdges(output())==0,"Disabled Selection removed cells");
    auto makeLiveSelection = [&](const std::vector<vtkIdType>& cellIds) {
      vtkSmartPointer<vtkSMProxy> source;
      source.TakeReference(proxy->GetSessionProxyManager()->NewProxy("sources","IDSelectionSource"));
      std::vector<vtkIdType> ids;
      for (auto id : cellIds) { ids.push_back(-1); ids.push_back(id); }
      vtkSMPropertyHelper(source,"IDs").Set(ids.data(),static_cast<unsigned int>(ids.size()));
      vtkSMPropertyHelper(source,"FieldType").Set(vtkSelectionNode::CELL);
      source->UpdateVTKObjects();
      vtkSmartPointer<vtkSMProxy> live;
      live.TakeReference(vtkSMSelectionHelper::NewAppendSelectionsFromSelectionSource(
        vtkSMSourceProxy::SafeDownCast(source)));
      input->getOutputPort(0)->setSelectionInput(vtkSMSourceProxy::SafeDownCast(live),0);
      selectionManager.select(input->getOutputPort(0));
      process();
      return live;
    };
    const auto liveTwo = makeLiveSelection({1,2});
    // A user click copies the current live two-cell selection over the saved one-cell snapshot.
    useSelection->click(); process();
    require(selectionWidget->isVisibleTo(&panel) && !table->isVisibleTo(&panel),
      "Selection toggle changed wrong section visibility");
    require(selectionWidget->selection()!=selected && selectionWidget->selection()!=liveTwo,
      "Checkbox did not copy a separate current-selection snapshot");
    panel.apply(); update();
    require(boundaryEdges(output())==8,
      "Selection-only repair must preserve both original ports");
    require(std::string(vtkSMPropertyHelper(proxy,"OpeningMetadata").GetAsString()).empty(),
      "Selection-only repair must not publish a global opening list");
    require(!enableOpenings->isChecked() && fairing->isVisibleTo(&panel),
      "Selection replacement must show fairing with detection off");
    panel.resize(650,panel.sizeHint().height()); process();
    require(panel.grab().save("hole-fill-selection-only.png"),"Selection-only panel preview failed");
    vtkSMProxy* savedTwo = vtkSMPropertyHelper(proxy,"Selection").GetAsProxy();
    // A subsequent live selection must not silently replace the saved snapshot.
    const auto liveOne = makeLiveSelection({3});
    useSelection->click(); process(); panel.apply(); update();
    require(boundaryEdges(output())==0 && !selectionWidget->isVisibleTo(&panel),
      "Disabling Selection still removed cells or left editor visible");
    require(vtkSMPropertyHelper(proxy,"Selection").GetAsProxy()==savedTwo,
      "Unchecking Remove selection replaced saved selection");
    // Re-checking must copy the latest live selection, rather than the first snapshot.
    useSelection->click(); process(); panel.apply(); update();
    require(boundaryEdges(output())==8,
      "Selection-only repair must fill the new region while preserving original ports");
    vtkSMProxy* savedOne = vtkSMPropertyHelper(proxy,"Selection").GetAsProxy();
    require(savedOne!=savedTwo && savedOne!=liveOne,"Re-checking did not copy a fresh active selection");
    selectionManager.clearSelection(); process();
    // Reset restoring UseSelection=true must not invoke copy against the now-empty view selection.
    useSelection->click(); process(); panel.reset(); process();
    require(useSelection->isChecked() && selectionWidget->selection()==savedOne,
      "Reset overwrote the saved selection");
    {
      pqProxyWidget restoredPanel(proxy);
      restoredPanel.filterWidgets(); process();
      auto* restored = restoredPanel.findChild<pqSelectionInputWidget*>();
      require(restored && restored->selection()==savedOne,
        "Panel reconstruction overwrote the saved selection");
    }
    // User re-enabling with no active selection clears the stale snapshot.
    useSelection->click(); useSelection->click(); process(); panel.apply(); update();
    require(!selectionWidget->selection() && boundaryEdges(output())==8,
      "Checking with no active selection reused an old snapshot");
    useSelection->click(); process(); panel.apply(); update();
    require(!useSelection->isChecked() && !selectionWidget->isVisibleTo(&panel),
      "Selection section should finish disabled");
    selectionWidget->setSelection(nullptr); panel.apply(); update();
    // Only Remove selection repairs its region; both original ports remain open.
    vtkNew<vtkPoints> bandPoints;
    for (int ring = 0; ring < 4; ++ring)
    {
      const double width = 1.0 + ring / 3.0;
      for (const auto& xy : std::array<std::array<double,2>,4>{{{-1,-1},{1,-1},{1,1},{-1,1}}})
      { bandPoints->InsertNextPoint(xy[0]*width, xy[1]*width, ring*4.0/3.0); }
    }
    vtkNew<vtkCellArray> bandCells;
    for (vtkIdType ring = 0; ring < 3; ++ring)
    {
      for (vtkIdType side = 0; side < 4; ++side)
      {
        const vtkIdType i = ring*4+side, j = ring*4+(side+1)%4;
        const vtkIdType a[] = {i,j,j+4}, b[] = {i,j+4,i+4};
        bandCells->InsertNextCell(3,a); bandCells->InsertNextCell(3,b);
      }
    }
    vtkNew<vtkPolyData> band;
    band->SetPoints(bandPoints); band->SetPolys(bandCells);
    vtkNew<vtkIntArray> marker;
    marker->SetName("OriginalCells"); marker->SetNumberOfTuples(24); marker->FillValue(1);
    band->GetCellData()->AddArray(marker);
    producer->SetOutput(band); input->getSourceProxy()->MarkModified(input->getSourceProxy());
    auto* patchFilter = builder->createFilter("filters", "SHYXHoleFillFilter", input);
    auto* patchProxy = patchFilter->getSourceProxy();
    const vtkIdType interiorId[] = {-1,8};
    vtkSMPropertyHelper(selectedSource,"IDs").Set(interiorId,2);
    selectedSource->UpdateVTKObjects();
    vtkSmartPointer<vtkSMProxy> interiorSelection;
    interiorSelection.TakeReference(vtkSMSelectionHelper::NewAppendSelectionsFromSelectionSource(
      vtkSMSourceProxy::SafeDownCast(selectedSource)));
    vtkSMPropertyHelper(patchProxy,"Selection").Set(interiorSelection);
    vtkSMPropertyHelper(patchProxy,"UseSelection").Set(1);
    auto* patchAlgorithm = vtkAlgorithm::SafeDownCast(patchProxy->GetClientSideObject());
    for (int repair : {1,0})
    {
      vtkSMPropertyHelper(patchProxy,"RepairPolygonSoup").Set(repair);
      for (int continuityValue : {0,1,2})
      {
        vtkSMPropertyHelper(patchProxy,"FairingContinuity").Set(continuityValue);
        patchProxy->UpdateVTKObjects(); patchProxy->UpdatePipeline();
        auto* patch = vtkPolyData::SafeDownCast(patchAlgorithm->GetOutputDataObject(0));
        require(patch && boundaryEdges(patch)==8 && patch->GetNumberOfCells()>=24,
          "Selection-only mode must fill only the interior region and retain both ports");
        require(!patch->GetCellData()->GetArray("OriginalCells"),
          "Selection-only fill incorrectly passed through the original surface");
      }
    }
    vtkSMPropertyHelper(patchProxy,"EnableOpeningSelection").Set(1);
    patchProxy->UpdateVTKObjects(); patchProxy->UpdatePipeline();
    require(boundaryEdges(vtkPolyData::SafeDownCast(patchAlgorithm->GetOutputDataObject(0)))==11,
      "Detection mode filled the selection hole without a checked opening");
    vtkSMPropertyHelper(patchProxy,"EnableOpeningSelection").Set(0);
    vtkSMPropertyHelper(patchProxy,"UseSelection").Set(0);
    patchProxy->UpdateVTKObjects(); patchProxy->UpdatePipeline();
    require(boundaryEdges(vtkPolyData::SafeDownCast(patchAlgorithm->GetOutputDataObject(0)))==0,
      "Both options off must fill the original ports");
    builder->destroy(patchFilter);
    producer->SetOutput(mesh); input->getSourceProxy()->MarkModified(input->getSourceProxy()); update();
    const auto beforeDiscovery = output()->GetMTime();
    enableOpenings->click(); process();
    require(output()->GetMTime()==beforeDiscovery &&
      vtkSMPropertyHelper(proxy,"EnableOpeningSelection").GetAsInt()==0,
      "Discovering openings applied or executed the edited filter");
    require(table->isVisibleTo(&panel) && !selectionWidget->isVisibleTo(&panel),
      "Opening toggle changed wrong section visibility");
    require(table->rowCount() == 2, "Checkbox did not discover openings before Apply");
    near(table->item(0,2)->data(Qt::DisplayRole).toDouble(),16);
    near(table->item(1,2)->data(Qt::DisplayRole).toDouble(),4);
    require(table->item(0,0)->checkState() == Qt::Unchecked, "New rim selected");
    require(fairing->isVisibleTo(&panel),"Detection with no checked rows must keep Fairing visible");
    panel.resize(650,panel.sizeHint().height()); process();
    require(panel.grab().save("hole-fill-detected.png"),"Detection-only panel preview failed");
    auto locate = [&](int row, double z, double sign) {
      const auto time = output()->GetMTime();
      auto* button = qobject_cast<QToolButton*>(table->cellWidget(row,4));
      require(button && !button->icon().isNull(), "Missing locate icon");
      button->click();
      require(output()->GetMTime() == time, "Locate executed filter");
      double focal[3], position[3], center[3];
      vtkSMPropertyHelper(view->getProxy(),"CameraFocalPoint").Get(focal,3);
      vtkSMPropertyHelper(view->getProxy(),"CameraPosition").Get(position,3);
      vtkSMPropertyHelper(view->getProxy(),"CenterOfRotation").Get(center,3);
      near(focal[0],0); near(focal[1],0); near(focal[2],z);
      for (int a=0;a<3;++a) { near(focal[a],center[a]); }
      require((position[2]-z)*sign>0, "Camera faces rim from inside tube");
    };
    locate(0,4,1); locate(1,0,-1);
    table->sortItems(2,Qt::AscendingOrder); process();
    near(table->item(0,2)->data(Qt::DisplayRole).toDouble(),4);
    locate(0,0,-1);
    const QString smallKey = table->item(0,0)->data(Qt::UserRole).toString();
    table->item(0,0)->setCheckState(Qt::Checked);
    require(fairing->isVisibleTo(&panel),"First fill check did not reveal fairing immediately");
    continuity->setValue(2);
    require(vtkSMUncheckedPropertyHelper(proxy,"FairingContinuity").GetAsInt()==2,
      "Fairing spin box did not update pending parameter");
    continuity->setValue(0);
    panel.apply(); update();
    require(boundaryEdges(output()) == 4, "Selected fill closed wrong number of rims");
    require(table->rowCount()==2 && table->item(0,0)->data(Qt::UserRole).toString()==smallKey,
      "Filled opening lost identity");
    table->item(0,0)->setCheckState(Qt::Unchecked);
    require(fairing->isVisibleTo(&panel),"Unchecking the last row must keep Fairing visible");
    panel.reset(); process();
    require(table->item(0,0)->checkState()==Qt::Checked,"Reset did not restore applied row check");
    require(fairing->isVisibleTo(&panel) && continuity->value()==0,"Reset lost fairing visibility/value");
    panel.resize(650,panel.sizeHint().height()); process();
    require(panel.grab().save("hole-fill-openings.png"),"Panel preview failed");
    enableOpenings->click(); process(); panel.apply(); update();
    require(fairing->isVisibleTo(&panel),"Disabled detection must keep Fairing visible");
    require(!table->isVisibleTo(&panel) && boundaryEdges(output())==0,
      "Hidden row checks incorrectly restricted default all-hole filling");
    enableOpenings->click(); process(); panel.apply(); update();
    require(table->isVisibleTo(&panel) && boundaryEdges(output())==4 &&
      table->item(0,0)->checkState()==Qt::Checked,"Re-enabling openings lost saved row checks");
    // The remaining boundary must be the large rim at z=4.
    vtkNew<vtkFeatureEdges> remaining;
    remaining->SetInputData(output()); remaining->BoundaryEdgesOn();
    remaining->FeatureEdgesOff(); remaining->ManifoldEdgesOff(); remaining->NonManifoldEdgesOff();
    remaining->Update();
    double bounds[6]; remaining->GetOutput()->GetBounds(bounds);
    near(bounds[4],4); near(bounds[5],4);
    vtkSMPropertyHelper(view->getProxy(),"CameraParallelProjection").Set(1);
    view->getProxy()->UpdateVTKObjects(); locate(0,0,-1);
    near(vtkSMPropertyHelper(view->getProxy(),"CameraParallelScale").GetAsDouble(),std::sqrt(2.)/.6);
    for (auto* b : panel.findChildren<QPushButton*>())
    {
      if (b->text()=="Select all") { b->click(); }
    }
    require(fairing->isVisibleTo(&panel),"Select all did not reveal fairing");
    panel.apply(); update(); require(boundaryEdges(output())==0,"Select all did not close tube");
    continuity->setValue(2);
    for (auto* b : panel.findChildren<QPushButton*>())
    {
      if (b->text()=="Clear all") { b->click(); }
    }
    require(fairing->isVisibleTo(&panel) && continuity->value()==2,
      "Clear all must retain visible Fairing and its value");
    panel.apply(); update(); require(boundaryEdges(output())==8,"Clear all did not restore open input");
    // Duplicate vertices on every triangle still produce the same two prepared rims.
    table->item(0,0)->setCheckState(Qt::Checked);
    require(fairing->isVisibleTo(&panel) && continuity->value()==2,"Reselection lost saved fairing value");
    continuity->setValue(0); panel.apply(); update();
    vtkNew<vtkPoints> soupPoints;
    vtkNew<vtkCellArray> soupCells;
    vtkNew<vtkIdList> ids;
    for (vtkIdType c = 0; c < mesh->GetNumberOfCells(); ++c)
    {
      mesh->GetCellPoints(c,ids);
      vtkIdType triangle[3];
      for (int v = 0; v < 3; ++v)
      {
        double p[3]; mesh->GetPoint(ids->GetId(v),p);
        triangle[v] = soupPoints->InsertNextPoint(p);
      }
      soupCells->InsertNextCell(3,triangle);
    }
    vtkNew<vtkPolyData> soup;
    soup->SetPoints(soupPoints); soup->SetPolys(soupCells);
    producer->SetOutput(soup);
    input->getSourceProxy()->MarkModified(input->getSourceProxy()); update();
    require(table->rowCount()==2 && boundaryEdges(output())==4,
      "Soup repair disagrees with discovery or lost selected rim");
    require(table->item(0,0)->data(Qt::UserRole).toString()==smallKey &&
      table->item(0,0)->checkState()==Qt::Checked,"Equivalent soup lost rim identity");
    // Changing the selected rim must not transfer its check to a new boundary.
    for (vtkIdType i = 0; i < soupPoints->GetNumberOfPoints(); ++i)
    {
      double p[3]; soupPoints->GetPoint(i,p);
      if (p[2]==0) { p[0]*=1.5; p[1]*=1.5; soupPoints->SetPoint(i,p); }
    }
    soupPoints->Modified(); soup->Modified();
    input->getSourceProxy()->MarkModified(input->getSourceProxy()); update();
    require(boundaryEdges(output())==8,"Check transferred to changed rim");
    near(table->item(0,2)->data(Qt::DisplayRole).toDouble(),9);
    require(table->item(0,0)->checkState()==Qt::Unchecked,"Changed rim remained checked");
    producer->SetOutput(mesh);
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    vtkSMPropertyHelper(proxy,"RepairPolygonSoup").Set(0);
    proxy->UpdateVTKObjects(); update();
    // Force fresh discovery after a geometry change, without applying the filter.
    table->item(0,0)->setCheckState(Qt::Checked);
    table->item(1,0)->setCheckState(Qt::Checked);
    const QString unchangedKey = table->item(1,0)->data(Qt::UserRole).toString();
    const auto beforeRefresh = output()->GetMTime();
    refresh->click(); process();
    require(table->item(0,0)->checkState()==Qt::Checked &&
      table->item(1,0)->checkState()==Qt::Checked && output()->GetMTime()==beforeRefresh,
      "Refreshing unchanged geometry lost checks or changed output");
    vtkNew<vtkPolyData> refreshedMesh; refreshedMesh->DeepCopy(mesh);
    for (vtkIdType i=0; i<4; ++i)
    {
      double p[3]; refreshedMesh->GetPoint(i,p); p[0]*=1.5; p[1]*=1.5;
      refreshedMesh->GetPoints()->SetPoint(i,p);
    }
    refreshedMesh->GetPoints()->Modified();
    producer->SetOutput(refreshedMesh);
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    refresh->click(); process();
    near(table->item(0,2)->data(Qt::DisplayRole).toDouble(),9);
    require(table->item(0,0)->checkState()==Qt::Unchecked &&
      table->item(1,0)->checkState()==Qt::Checked &&
      table->item(1,0)->data(Qt::UserRole).toString()==unchangedKey &&
      output()->GetMTime()==beforeRefresh,
      "Forced refresh reused old geometry, misplaced checks or changed output");
    producer->SetOutput(mesh);
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    refresh->click(); process();
    near(table->item(0,2)->data(Qt::DisplayRole).toDouble(),4);
    for (auto* button : panel.findChildren<QPushButton*>())
    {
      if (button->text()=="Select all") { button->click(); }
    }
    panel.apply(); update();
    require(boundaryEdges(output())==0,"Raw surface Select all did not fill both rims");
    enableOpenings->click(); process(); panel.apply(); update();
    require(boundaryEdges(output())==0,"Disabling the table must restore default all-hole filling");
    enableOpenings->click(); process(); panel.apply(); update();
    require(boundaryEdges(output())==0,"Re-enabled checked rims did not fill");
    // Changing the input to a closed surface removes stale rows and checks.
    vtkNew<vtkPolyData> closed; closed->DeepCopy(output()); producer->SetOutput(closed);
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    input->getSourceProxy()->UpdatePipeline(); update();
    require(table->rowCount()==0,"Closed input left stale opening rows");
    // Preview must respect pending Selection/repair settings without applying them.
    producer->SetOutput(mesh);
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    input->getSourceProxy()->UpdatePipeline();
    makeLiveSelection({0,1});
    useSelection->click(); process();
    checkbox("Repair polygon soup first")->setChecked(true);
    const auto beforePendingPreview = output()->GetMTime();
    refresh->click(); process();
    require(table->rowCount()==1,"Refresh ignored pending Selection removal");
    require(output()->GetMTime()==beforePendingPreview &&
      vtkSMPropertyHelper(proxy,"UseSelection").GetAsInt()==0 &&
      vtkSMPropertyHelper(proxy,"RepairPolygonSoup").GetAsInt()==0,
      "Preview committed pending settings or changed the actual output");
    selectionWidget->setSelection(nullptr);
    refresh->click(); process();
    require(table->rowCount()==2 && output()->GetMTime()==beforePendingPreview,
      "Persistent probe reused a cleared Selection connection");
    panel.reset(); process();
    require(table->rowCount()==0,"Reset retained pending preview rims");

    // A brand-new, never-applied filter must support choose-rims -> one Apply.
    auto* freshFilter = builder->createFilter("filters","SHYXHoleFillFilter",input);
    auto* freshProxy = freshFilter->getSourceProxy();
    pqProxyWidget freshPanel(freshProxy);
    freshPanel.setAttribute(Qt::WA_DontShowOnScreen);
    freshPanel.show();freshPanel.filterWidgets(); process();
    auto* defaultFairing=freshPanel.findChild<QSpinBox*>("FairingContinuity");
    require(defaultFairing && defaultFairing->isVisibleTo(&freshPanel) && defaultFairing->value()==1,
      "Fresh default panel must show Fairing C1 before either optional checkbox is checked");
    freshPanel.resize(650,freshPanel.sizeHint().height());process();
    require(freshPanel.grab().save("hole-fill-new-default.png"),"Fresh default panel preview failed");
    auto* freshTable = freshPanel.findChild<QTableWidget*>("SHYXHoleFillOpeningTable");
    QCheckBox* freshEnable = nullptr;
    for (auto* box : freshPanel.findChildren<QCheckBox*>())
    {
      if (box->text()=="Detect all openings") { freshEnable=box; break; }
    }
    require(freshEnable && freshTable,"New filter opening controls missing");
    freshEnable->click(); process();
    require(freshTable->rowCount()==2 &&
      vtkSMPropertyHelper(freshProxy,"EnableOpeningSelection").GetAsInt()==0,
      "Never-applied filter did not populate openings without Apply");
    auto* freshFairing = freshPanel.findChild<QWidget*>("HoleFillFairingControls");
    auto* freshContinuity = freshPanel.findChild<QSpinBox*>("FairingContinuity");
    require(freshFairing && freshContinuity && freshContinuity->value()==1 && freshFairing->isVisibleTo(&freshPanel),
      "New filter must show default C1 before checking any rim");
    freshTable->item(1,0)->setCheckState(Qt::Checked);
    require(freshFairing->isVisibleTo(&freshPanel),"Fresh filter fill check did not reveal fairing");
    freshPanel.apply(); freshProxy->UpdatePipeline(); freshProxy->UpdatePropertyInformation(); process();
    auto* freshAlgorithm = vtkAlgorithm::SafeDownCast(freshProxy->GetClientSideObject());
    require(boundaryEdges(vtkPolyData::SafeDownCast(freshAlgorithm->GetOutputDataObject(0)))==4,
      "Never-applied filter needed a second Apply to fill the selected rim");
    // Compare metadata-only fast detection with the original CGAL preparation.
    auto compareDetection = [&](vtkPolyData* surface, bool repair, bool expectFast) {
      producer->SetOutput(surface);
      input->getSourceProxy()->MarkModified(input->getSourceProxy());
      std::map<std::string,std::vector<double>> reference;
      for (int preview : {0,1})
      {
        vtkSmartPointer<vtkSMSourceProxy> detector;
        detector.TakeReference(vtkSMSourceProxy::SafeDownCast(
          proxy->GetSessionProxyManager()->NewProxy("filters","SHYXHoleFillFilter")));
        vtkSMPropertyHelper(detector,"Input").Set(input->getProxy());
        vtkSMPropertyHelper(detector,"EnableOpeningSelection").Set(1);
        vtkSMPropertyHelper(detector,"RepairPolygonSoup").Set(repair?1:0);
        vtkSMPropertyHelper(detector,"DetectOpeningsOnly").Set(preview);
        detector->UpdateVTKObjects(); detector->UpdatePipeline(); detector->UpdatePropertyInformation();
        if (preview)
        {
          const std::string path=vtkSMPropertyHelper(detector,"OpeningDetectionPath").GetAsString();
          require(path==(expectFast?"VTK parallel":"CGAL"),"Wrong fast/fallback detection path");
          auto* detectorAlgorithm=vtkAlgorithm::SafeDownCast(detector->GetClientSideObject());
          require(vtkPolyData::SafeDownCast(detectorAlgorithm->GetOutputDataObject(0))->GetNumberOfCells()==0,
            "Metadata-only detection exported a full surface");
        }
        std::map<std::string,std::vector<double>> actual;
        std::istringstream lines(vtkSMPropertyHelper(detector,"OpeningMetadata").GetAsString());
        std::string line;
        while(std::getline(lines,line))
        {
          const auto tab=line.find('\t');
          require(tab!=std::string::npos,"Malformed detection metadata");
          std::istringstream values(line.substr(tab+1)); values.imbue(std::locale::classic());
          double v;
          auto& frame=actual[line.substr(0,tab)];
          while(values>>v) { frame.push_back(v); }
          require(frame.size()==9,"Wrong detection metadata shape");
        }
        if (!preview) { reference=actual; }
        else
        {
          require(actual.size()==reference.size(),"Fast detector changed opening count");
          for(const auto& entry:reference)
          {
            const auto found=actual.find(entry.first);
            require(found!=actual.end(),"Fast detector changed a geometry key");
            for(std::size_t i=0;i<entry.second.size();++i)
            {
              require(std::abs(entry.second[i]-found->second[i])<=1e-9*std::max(1.0,std::abs(entry.second[i])),
                "Fast detection geometry disagrees with CGAL");
            }
          }
        }
      }
    };
    compareDetection(mesh,true,true);
    vtkNew<vtkPolyData> raw32; raw32->DeepCopy(mesh);
    raw32->GetPolys()->ConvertTo32BitStorage();
    compareDetection(raw32,false,true);
    compareDetection(soup,true,true);
    vtkNew<vtkCellArray> reversed;
    for(vtkIdType c=0;c<mesh->GetNumberOfCells();++c)
    {
      mesh->GetCellPoints(c,ids);
      vtkIdType tri[]={ids->GetId(0),ids->GetId(1),ids->GetId(2)};
      if(c==0) { std::swap(tri[0],tri[1]); }
      reversed->InsertNextCell(3,tri);
    }
    vtkNew<vtkPolyData> inconsistent; inconsistent->ShallowCopy(mesh); inconsistent->SetPolys(reversed);
    compareDetection(inconsistent,true,false);
    auto smallSurface=[](const std::vector<std::array<double,3>>& coordinates,
      const std::vector<std::vector<vtkIdType>>& polygons) {
      auto result=vtkSmartPointer<vtkPolyData>::New();
      vtkNew<vtkPoints> p; p->SetDataTypeToDouble();
      for(const auto& value:coordinates) { p->InsertNextPoint(value.data()); }
      vtkNew<vtkCellArray> f;
      for(const auto& face:polygons) { f->InsertNextCell(static_cast<vtkIdType>(face.size()),face.data()); }
      result->SetPoints(p); result->SetPolys(f); return result;
    };
    compareDetection(smallSurface({{0,0,0},{1,0,0},{0,1,0}},{{0,1,2},{2,1,0}}),true,false);
    compareDetection(smallSurface({{0,0,0},{1,0,0},{1,1,0},{0,1,0}},{{0,1,2,3}}),true,false);
    compareDetection(smallSurface({{0,0,0},{1,0,0},{0,1,0},{0,0,1}},
      {{0,2,1},{0,1,3},{1,2,3},{2,0,3}}),true,true);
    compareDetection(smallSurface({{0,0,0},{1,0,0},{0,1,0},{0,0,1e-8},{1,0,1e-8},{0,1,1e-8}},
      {{0,1,2},{3,4,5}}),true,true);
    compareDetection(smallSurface({{0,0,0},{1,0,0},{0,1,0},{0,-0.0,0},{0,1,0},{-1,0,0}},
      {{0,1,2},{3,4,5}}),true,true);
    compareDetection(smallSurface({{1e8,1e8,1e8},{1e8+1,1e8,1e8},{1e8,1e8+1,1e8},
      {1e8-1,1e8,1e8+0.125}},{{0,1,2},{0,2,3}}),true,true);
    std::cerr << "HOLE_FILL_PASS: removal/detection labels, always-visible fairing/value/reset and default all-hole filling, opt-in section visibility, Selection gating and checkbox autocopy/reset/reconstruction/empty selection, hidden fill settings, fast/CGAL equivalence and fallback, 32-bit/raw/exact welding, forced refresh with pending settings and geometry-keyed checks, immediate preview and one-Apply fill, pending Selection preview, detection, numeric sorting, row identity, selective/all/raw fill, "
      "reset, bulk checks, duplicate soup, changed-rim identity, camera normals, perspective/parallel, locate without execution, empty reset\n";
  }
  catch(const std::exception& e)
  {
    std::cerr << "HOLE_FILL_FAIL: " << e.what() << '\n'; return 1;
  }
  return 0;
}
