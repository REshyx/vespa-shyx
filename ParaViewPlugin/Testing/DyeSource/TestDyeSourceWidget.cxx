//==============================================================================
// Regression for the injection-sphere widget of SHYX Dye Transport.
//
// Dragging the ball used to push the new sphere straight into Source Center /
// Source Radius (UpdateVTKObjects). That marks the node dirty, so the render that
// follows the release updated the node's representation and re-ran the transport --
// and a new source sphere changes the parameter signature, which drops the whole
// frame cache and restarts the integration. Releasing must therefore only stage the
// sphere (and light up Apply); Apply is the one place it reaches the node.
//
// The drag goes through the real VTK widget bindings on the render view's
// interactor, not through the widget's slots, so the event path that used to
// re-run the transport is what is tested. Everything is checked against the node's
// client-side algorithm MTime: it only moves when a property is pushed to it.
//==============================================================================
#include <pqActiveObjects.h>
#include <pqInterfaceTracker.h>
#include <pqObjectBuilder.h>
#include <pqPVApplicationCore.h>
#include <pqPipelineFilter.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqPropertyWidget.h>
#include <pqProxyWidget.h>
#include <pqRenderView.h>
#include <pqServerResource.h>
#include <pqStandardPropertyWidgetInterface.h>

#include <QApplication>
#include <QHBoxLayout>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <QVTKRenderWindowAdapter.h>

#include <vtkAlgorithm.h>
#include <vtkCellData.h>
#include <vtkCommand.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkPoints.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkSMDoubleVectorProperty.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMRenderViewProxy.h>
#include <vtkSMSourceProxy.h>
#include <vtkTrivialProducer.h>
#include <vtkUnstructuredGrid.h>
#include <vtkSmartPointer.h>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
void require(bool value, const char* message)
{
  if (!value) { throw std::runtime_error(message); }
}

void events()
{
  for (int i = 0; i < 5; ++i) { QApplication::processEvents(); }
}

/// A 4x4x4 block of eight-node bricks with a cell velocity, which is all the
/// transport needs to be a valid input (it only runs in this test when asked).
/// The mesh is large enough that a short screen-space drag of the injection ball
/// stays inside it, so the node keeps running with the committed sphere.
vtkSmartPointer<vtkUnstructuredGrid> block()
{
  constexpr int n = 4;
  auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
  auto points = vtkSmartPointer<vtkPoints>::New();
  points->SetDataTypeToDouble();
  const auto point = [](int x, int y, int z) { return (z * (n + 1) + y) * (n + 1) + x; };
  for (int z = 0; z <= n; ++z)
  {
    for (int y = 0; y <= n; ++y)
    {
      for (int x = 0; x <= n; ++x)
      {
        points->InsertNextPoint(x, y, z);
      }
    }
  }
  grid->SetPoints(points);
  for (int z = 0; z < n; ++z)
  {
    for (int y = 0; y < n; ++y)
    {
      for (int x = 0; x < n; ++x)
      {
        vtkIdType ids[8] = { point(x, y, z), point(x + 1, y, z), point(x + 1, y + 1, z),
          point(x, y + 1, z), point(x, y, z + 1), point(x + 1, y, z + 1), point(x + 1, y + 1, z + 1),
          point(x, y + 1, z + 1) };
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, ids);
      }
    }
  }
  auto velocity = vtkSmartPointer<vtkDoubleArray>::New();
  velocity->SetName("U");
  velocity->SetNumberOfComponents(3);
  for (vtkIdType cell = 0; cell < grid->GetNumberOfCells(); ++cell)
  {
    velocity->InsertNextTuple3(0.0, 0.0, 1.0);
  }
  grid->GetCellData()->AddArray(velocity);
  return grid;
}

void readApplied(vtkSMProxy* proxy, double center[3], double* radius)
{
  vtkSMPropertyHelper(proxy, "SourceCenter").Get(center, 3);
  *radius = vtkSMPropertyHelper(proxy, "SourceRadius").GetAsDouble();
}

void readStaged(vtkSMProxy* proxy, double center[3], double* radius)
{
  vtkSMPropertyHelper centerHelper(proxy, "SourceCenter");
  centerHelper.SetUseUnchecked(true);
  centerHelper.Get(center, 3);
  vtkSMPropertyHelper radiusHelper(proxy, "SourceRadius");
  radiusHelper.SetUseUnchecked(true);
  *radius = radiusHelper.GetAsDouble();
}

bool samePoint(const double a[3], const double b[3])
{
  return std::fabs(a[0] - b[0]) < 1e-9 && std::fabs(a[1] - b[1]) < 1e-9 &&
    std::fabs(a[2] - b[2]) < 1e-9;
}

/// Press the injection ball at its centre, drag it and release: the real vtkSphereWidget2
/// bindings, in the same order a mouse generates them.
void dragBall(vtkRenderer* renderer, vtkRenderWindowInteractor* interactor,
  const double center[3], int dx, int dy)
{
  double display[3];
  renderer->SetWorldPoint(center[0], center[1], center[2], 1.0);
  renderer->WorldToDisplay();
  renderer->GetDisplayPoint(display);
  const int x = static_cast<int>(std::lround(display[0]));
  const int y = static_cast<int>(std::lround(display[1]));
  interactor->SetEventInformation(x, y);
  interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
  interactor->InvokeEvent(vtkCommand::LeftButtonPressEvent);
  interactor->SetEventInformation(x + dx, y + dy);
  interactor->InvokeEvent(vtkCommand::MouseMoveEvent);
  interactor->InvokeEvent(vtkCommand::LeftButtonReleaseEvent);
}
}

int main(int argc, char** argv)
{
  if (argc != 2) { return 2; }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPADyeSourceWidgetTest");
  QCoreApplication::setApplicationName("DyeSourceWidgetTest");
  try
  {
    pqPVApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
      pqPluginManager::NOTLOADED, qPrintable(error));

    auto* input = builder->createSource("sources", "TrivialProducer", server);
    require(input != nullptr, "Missing TrivialProducer");
    auto* producer = vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject());
    require(producer != nullptr, "Missing trivial producer object");
    producer->SetOutput(block());
    input->getSourceProxy()->UpdatePipeline();

    auto* filter = builder->createFilter("filters", "SHYXDyeTransport", input);
    require(filter != nullptr, "SHYX Dye Transport missing from the actual plugin");
    auto* proxy = filter->getSourceProxy();
    auto* algorithm = vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    require(algorithm != nullptr, "Missing dye transport algorithm");

    // Put the ball in the middle of the block, where the camera sees it in full and a
    // short drag keeps it over cells.
    double placed[3] = { 2.0, 2.0, 2.0 };
    vtkSMPropertyHelper(proxy, "SourceCenter").Set(placed, 3);
    vtkSMPropertyHelper(proxy, "SourceRadius").Set(1.0);
    proxy->UpdateVTKObjects();

    auto* view = qobject_cast<pqRenderView*>(builder->createView("RenderView", server));
    require(view != nullptr, "No render view");
    pqActiveObjects::instance().setActiveView(view);
    require(builder->createDataRepresentation(filter->getOutputPort(0), view) != nullptr,
      "Cannot display the dye output");
    view->resetCamera();
    view->render();
    events();

    QWidget window;
    auto* layout = new QHBoxLayout(&window);
    layout->addWidget(view->widget(), 1);
    window.resize(700, 450);
    window.show();
    events();

    // The widget is created exactly as the properties panel creates it.
    QScopedPointer<pqPropertyWidget> ball(pqProxyWidget::createWidgetForProperty(
      proxy->GetProperty("SourceWidgetVisible"), proxy, nullptr));
    require(!ball.isNull(), "Injection sphere widget missing from the actual plugin");
    ball->setView(view);
    ball->select();
    view->render();
    events();

    auto* center = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("SourceCenter"));
    auto* radius = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("SourceRadius"));
    require(center != nullptr && radius != nullptr, "Source sphere properties missing");

    auto* renderViewProxy = view->getRenderViewProxy();
    auto* renderer = renderViewProxy->GetRenderer();
    auto* interactor = renderViewProxy->GetInteractor();
    require(renderer != nullptr && interactor != nullptr, "Render view has no renderer/interactor");

    double applied[3] = { 0.0, 0.0, 0.0 };
    double appliedRadius = 0.0;
    readApplied(proxy, applied, &appliedRadius);

    // ---------------------------------------------------------------- drag once
    const vtkMTimeType beforeDrag = algorithm->GetMTime();
    dragBall(renderer, interactor, applied, 60, 30);

    double staged[3] = { 0.0, 0.0, 0.0 };
    double stagedRadius = 0.0;
    readStaged(proxy, staged, &stagedRadius);
    require(!samePoint(staged, applied) || stagedRadius != appliedRadius,
      "Dragging the ball did not move the injection sphere");
    require(center->GetElement(0) == applied[0] && center->GetElement(1) == applied[1] &&
        center->GetElement(2) == applied[2] && radius->GetElement(0) == appliedRadius,
      "Releasing the ball wrote the new sphere into Source Center / Source Radius");
    require(algorithm->GetMTime() == beforeDrag,
      "Releasing the ball pushed the source sphere to the node (it would re-run the transport)");

    // ------------------------------------------------------------------- apply
    ball->apply();
    require(algorithm->GetMTime() > beforeDrag, "Apply did not push the staged sphere to the node");
    double committed[3] = { 0.0, 0.0, 0.0 };
    double committedRadius = 0.0;
    readApplied(proxy, committed, &committedRadius);
    require(samePoint(committed, staged) && committedRadius == stagedRadius,
      "Apply did not commit the staged centre / radius");
    require(samePoint(committed, applied) == false, "Apply kept the previous sphere");

    // The node is really usable with the committed sphere.
    proxy->UpdatePipeline();
    auto* output = vtkUnstructuredGrid::SafeDownCast(algorithm->GetOutputDataObject(0));
    require(output != nullptr && output->GetCellData()->GetArray("DyeConcentration") != nullptr,
      "Apply left the node without a dye field");

    // -------------------------------------------------------- a second drag is staged
    // Placement is usually several drags; each must stay pending until the next Apply.
    const vtkMTimeType beforeSecondDrag = algorithm->GetMTime();
    dragBall(renderer, interactor, committed, -40, -20);
    double restaged[3] = { 0.0, 0.0, 0.0 };
    double restagedRadius = 0.0;
    readStaged(proxy, restaged, &restagedRadius);
    require(!samePoint(restaged, committed), "Dropping the ball twice did not stage the move");
    require(algorithm->GetMTime() == beforeSecondDrag,
      "The second release pushed the source sphere to the node");

    // ------------------------------------------------------------------- reset
    ball->reset();
    double afterReset[3] = { 0.0, 0.0, 0.0 };
    double afterResetRadius = 0.0;
    readApplied(proxy, afterReset, &afterResetRadius);
    require(samePoint(afterReset, committed) && afterResetRadius == committedRadius,
      "Reset did not keep the applied sphere");
    require(algorithm->GetMTime() == beforeSecondDrag, "Reset pushed a draft to the node");

    std::cout << "DYE_SOURCE_WIDGET_PASS: plugin load, drag stages only, Apply pushes once, "
                 "second drag staged, Reset discards\n";
    window.hide();
    events();
  }
  catch (const std::exception& failure)
  {
    std::cerr << "DYE_SOURCE_WIDGET_FAIL: " << failure.what() << '\n';
    return 1;
  }
  return 0;
}
