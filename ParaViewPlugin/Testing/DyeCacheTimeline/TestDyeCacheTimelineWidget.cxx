//==============================================================================
// Visual regression for the frame-cache timeline of SHYX Dye Transport.
//
// The bar answers two questions at the same time: which frames are still cached (a
// green block each) and what they cost against the budget ("412 / 4096 MB"). The
// footprint is a second information-only property (CachedFrameMB, filled by
// vtkSIDyeCacheUsageProperty from the filter's GetCachedFrameBytes), pulled together
// with CachedFrameTimes, so a widget that gets one always gets the other.
//
// This harness loads the real VESPAPlugin, creates SHYXDyeTransport on a small brick
// block exactly as the properties panel does, runs it until several frames are
// cached, builds the widget through pqProxyWidget::createWidgetForProperty (the same
// path the panel uses), pulls once the way the widget does on every pipeline update,
// and writes the rendered bar to PNG. A missing panel-widget registration, a broken
// information property or an empty cache all fail here rather than in the UI.
//==============================================================================
#include <pqInterfaceTracker.h>
#include <pqObjectBuilder.h>
#include <pqPVApplicationCore.h>
#include <pqPipelineFilter.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqPropertyWidget.h>
#include <pqProxyWidget.h>
#include <pqServerResource.h>
#include <pqStandardPropertyWidgetInterface.h>

#include <QApplication>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPixmap>
#include <QScopedPointer>
#include <QString>

#include <vtkCellData.h>
#include <vtkDoubleArray.h>
#include <vtkPoints.h>
#include <vtkSMDoubleVectorProperty.h>
#include <vtkSMProperty.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMSourceProxy.h>
#include <vtkSmartPointer.h>
#include <vtkTrivialProducer.h>
#include <vtkUnstructuredGrid.h>

#include <cstdlib>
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

/// A block of eight-node bricks with a cell velocity: the smallest input the transport
/// accepts, and big enough when asked that its frames are a realistic number of MB.
vtkSmartPointer<vtkUnstructuredGrid> block(int n)
{
  auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
  auto points = vtkSmartPointer<vtkPoints>::New();
  points->SetDataTypeToDouble();
  const auto point = [n](int x, int y, int z) { return (z * (n + 1) + y) * (n + 1) + x; };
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
}

int main(int argc, char** argv)
{
  // <plugin.dll> <output.png> [cells per side]. The default keeps the test small; a
  // larger block is for looking at the MB label at a realistic scale, not for ctest.
  if (argc < 3 || argc > 4)
  {
    std::cerr << "usage: TestDyeCacheTimelineWidget <VESPAPlugin.dll> <output.png> [cells]\n";
    return 2;
  }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  const QString output = QString::fromLocal8Bit(argv[2]);
  const int     cells  = argc == 4 ? std::atoi(argv[3]) : 4;
  if (cells < 2 || cells > 200)
  {
    std::cerr << "cells per side must be in [2, 200]\n";
    return 2;
  }

  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("VESPADyeCacheTimelineWidgetTest");
  QCoreApplication::setApplicationName("DyeCacheTimelineWidgetTest");
  try
  {
    pqPVApplicationCore core(argc, argv, nullptr, false);
    core.interfaceTracker()->addInterface(
      new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    require(core.getPluginManager()->loadExtension(server, plugin, &error, false) !=
        pqPluginManager::NOTLOADED,
      qPrintable(error));

    auto* input = builder->createSource("sources", "TrivialProducer", server);
    require(input != nullptr, "Missing TrivialProducer");
    auto* producer = vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject());
    require(producer != nullptr, "Missing trivial producer object");
    producer->SetOutput(block(cells));
    input->getSourceProxy()->UpdatePipeline();

    auto* filter = builder->createFilter("filters", "SHYXDyeTransport", input);
    require(filter != nullptr, "SHYX Dye Transport missing from the actual plugin");
    auto* proxy = filter->getSourceProxy();

    // A stationary run with a few frames, so the cache holds something the bar can
    // draw and something it can weigh.
    vtkSMPropertyHelper(proxy, "TimeMode").Set(1);
    vtkSMPropertyHelper(proxy, "FrameCount").Set(8);
    vtkSMPropertyHelper(proxy, "TimeStep").Set(0.25);
    vtkSMPropertyHelper(proxy, "SourceMode").Set(2); // Initial Blob
    double center[3] = { 0.5 * cells, 0.5 * cells, 0.0 };
    vtkSMPropertyHelper(proxy, "SourceCenter").Set(center, 3);
    vtkSMPropertyHelper(proxy, "SourceRadius").Set(0.375 * cells);
    vtkSMPropertyHelper(proxy, "MaxCourant").Set(0.9);
    proxy->UpdateVTKObjects();

    // Jumping to a later time stores the frames it crossed, which is what makes the
    // timeline show several green blocks.
    proxy->UpdatePipeline(1.0);
    events();

    auto* budget = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CacheBudgetMB"));
    require(budget != nullptr && budget->GetNumberOfElements() == 1, "CacheBudgetMB missing");

    // Exactly how the properties panel builds it.
    QScopedPointer<pqPropertyWidget> timeline(
      pqProxyWidget::createWidgetForProperty(proxy->GetProperty("CachedFrameTimes"), proxy, nullptr));
    require(!timeline.isNull(), "Frame-cache timeline widget missing from the actual plugin");

    // The widget's own pull on a pipeline update: CachedFrameTimes and CachedFrameMB
    // are information-only, so this is what refills both from the filter.
    require(QMetaObject::invokeMethod(timeline.data(), "pull"), "The widget has no pull slot");
    events();

    auto* times = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CachedFrameTimes"));
    auto* used = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CachedFrameMB"));
    require(times != nullptr && used != nullptr, "The cache properties are missing");
    require(times->GetNumberOfElements() > 0, "The run cached no frames");
    require(used->GetNumberOfElements() == 1, "CachedFrameMB did not publish one value");
    const double usedMB = used->GetElement(0);
    require(usedMB > 0.0, "The cached frames must have a nonzero footprint");
    require(budget->GetElement(0) > usedMB, "The footprint must fit inside the budget");
    std::cout << "cached frames=" << times->GetNumberOfElements() << " used_mb=" << usedMB
              << " budget_mb=" << budget->GetElement(0) << std::endl;

    // Render the bar offscreen and keep the image: this is the artifact a human checks
    // for the "已缓存 / 总帧数" and "已用 / 预算 MB" labels.
    timeline->setAttribute(Qt::WA_DontShowOnScreen);
    timeline->resize(360, 60);
    timeline->show();
    events();
    const QPixmap shot = timeline->grab();
    require(!shot.isNull(), "The timeline did not paint");
    const std::string outputPath = output.toStdString();
    require(shot.save(output), qPrintable(QStringLiteral("Cannot write %1").arg(output)));
    std::cout << "saved " << outputPath << std::endl;

    std::cout << "DYE_CACHE_TIMELINE_PASS: frames=" << times->GetNumberOfElements()
              << " usedMB=" << usedMB << std::endl;
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << "DYE_CACHE_TIMELINE_FAIL: " << error.what() << std::endl;
    return 1;
  }
}
