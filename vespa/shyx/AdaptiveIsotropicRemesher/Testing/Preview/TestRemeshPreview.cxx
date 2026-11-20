#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QThread>
#include <QTimer>
#include <QRegularExpression>
#include <pqApplicationCore.h>
#include <pqInterfaceTracker.h>
#include <pqStandardPropertyWidgetInterface.h>
#include <pqObjectBuilder.h>
#include <pqProxyWidget.h>
#include <pqPropertyWidget.h>
#include <pqServer.h>
#include <pqServerResource.h>
#include <vtkAlgorithm.h>
#include <vtkNew.h>
#include <vtkSMPluginManager.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMInputProperty.h>
#include <vtkSelection.h>
#include <vtkSelectionNode.h>
#include <vtkIdTypeArray.h>
#include <vtkSMProxyManager.h>
#include <vtkSMSession.h>
#include <vtkSMSessionProxyManager.h>
#include <vtkSMSourceProxy.h>
#include <vtkSmartPointer.h>
#include <vtkSphereSource.h>
#include <vtkTrivialProducer.h>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
// The minimal preview harness has no animation manager. Keep ParaView's real property
// widgets and XML decorators, without adding animation shortcut buttons.
class RemeshPropertyWidgetInterface : public pqStandardPropertyWidgetInterface
{
public:
  void createDefaultWidgetDecorators(pqPropertyWidget*) override {}
};

void Check(bool value, const char* message)
{
  if (!value)
    throw std::runtime_error(message);
}

void Wait(const std::function<bool()>& condition, int milliseconds = 20000)
{
  QElapsedTimer timer;
  timer.start();
  while (!condition() && timer.elapsed() < milliseconds)
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
    QThread::msleep(1);
  }
  Check(condition(), "timed out waiting for background preview");
}

QObject* Histogram(pqProxyWidget& panel)
{
  for (QObject* object : panel.findChildren<QObject*>())
    if (QByteArray(object->metaObject()->className()) == "pqSHYXRemeshUncappedHistogramPanel")
      return object;
  throw std::runtime_error("histogram widget was not registered");
}

QString Summary(QObject* histogram)
{
  for (auto* label : histogram->findChildren<QLabel*>())
    if (label->text().startsWith("ICC size after"))
      return label->text();
  return {};
}

int Samples(QObject* histogram)
{
  const auto match = QRegularExpression(", ([0-9]+) vertices").match(Summary(histogram));
  return match.hasMatch() ? match.captured(1).toInt() : 0;
}

int main(int argc, char** argv)
{
  std::cout << std::unitbuf;
  QApplication app(argc, argv);
  try
  {
    Check(argc == 2, "plugin path required");
    pqApplicationCore core(argc, argv, nullptr, false);
    auto* server = core.getObjectBuilder()->createServer(pqServerResource("builtin:"));
    Check(server, "builtin server failed");
    Check(vtkSMProxyManager::GetProxyManager()->GetPluginManager()->LoadLocalPlugin(argv[1]),
      "plugin load failed");
    auto* manager = server->session()->GetSessionProxyManager();
    vtkSmartPointer<vtkSMSourceProxy> producer;
    producer.TakeReference(vtkSMSourceProxy::SafeDownCast(manager->NewProxy("sources", "TrivialProducer")));
    vtkNew<vtkSphereSource> sphere;
    sphere->SetThetaResolution(512);
    sphere->SetPhiResolution(256);
    sphere->SetRadius(2.0);
    sphere->Update();
    producer->UpdateVTKObjects();
    vtkTrivialProducer::SafeDownCast(producer->GetClientSideObject())->SetOutput(sphere->GetOutput());
    producer->UpdatePipeline();
    for (const char* name : { "SHYXAdaptiveIsotropicRemesher", "SHYXRemeshWithEndpoint" })
    {
      vtkSmartPointer<vtkSMSourceProxy> filter;
      filter.TakeReference(vtkSMSourceProxy::SafeDownCast(manager->NewProxy("filters", name)));
      Check(filter, "remesh proxy missing");
      vtkSMPropertyHelper(filter, "Input").Set(producer);
      vtkSMPropertyHelper(filter, "MinEdgeLength").Set(0.01);
      vtkSMPropertyHelper(filter, "MaxEdgeLength").Set(0.6);
      vtkSMPropertyHelper(filter, "AdaptiveTolerance").Set(0.02);
      filter->UpdateVTKObjects();
      auto panel = std::make_unique<pqProxyWidget>(filter);
      if (QByteArray(name) == "SHYXRemeshWithEndpoint")
      {
        // Register ParaView's decorators for this focused panel. The histogram harness
        // intentionally uses raw, unregistered proxies rather than full pipeline sources.
        auto standard = std::make_unique<RemeshPropertyWidgetInterface>();
        core.interfaceTracker()->addInterface(standard.get());
        pqProxyWidget controls(filter, QStringList{ "EnableWallRemesh", "EnableCapRemesh",
          "CapExpansionRatio", "CapNumberOfIterations", "CapNumberOfRelaxationSteps",
          "CapRefineSizingField", "CapRemeshProtectConstraints", "NumberOfIterations",
          "RemeshDoProject" });
        auto enabled = [&](const char* property) {
          auto* widget = controls.findChild<pqPropertyWidget*>(property);
          Check(widget, "remesh property widget missing");
          return widget->isEnabled();
        };
        for (int wall : { 0, 1 })
        for (int cap : { 0, 1 })
        {
          vtkSMPropertyHelper wallSwitch(filter, "EnableWallRemesh");
          vtkSMPropertyHelper capSwitch(filter, "EnableCapRemesh");
          wallSwitch.SetUseUnchecked(true);
          capSwitch.SetUseUnchecked(true);
          wallSwitch.Set(wall);
          capSwitch.Set(cap);
          controls.filterWidgets(true);
          QApplication::processEvents();
          Check(enabled("EnableCapRemesh"), "cap switch depends on wall switch");
          for (const char* property : { "CapExpansionRatio", "CapNumberOfIterations",
                 "CapNumberOfRelaxationSteps", "CapRefineSizingField" })
          {
            if (enabled(property) != bool(cap))
              std::cerr << property << " wall=" << wall << " cap=" << cap
                        << " enabled=" << enabled(property) << '\n';
            Check(enabled(property) == bool(cap), "cap control has wrong enabled state");
          }
          Check(enabled("NumberOfIterations") == bool(wall), "wall control has wrong enabled state");
          Check(enabled("RemeshDoProject") == bool(wall || cap), "projection ignores cap-only mode");
          Check(enabled("CapRemeshProtectConstraints") == bool(wall && cap),
            "cap-only seam protection should be enforced");
        }
        core.interfaceTracker()->removeInterface(standard.get());
        std::cout << "PASS independent wall/cap panel controls and shared projection\n";
      }
      QObject* histogram = Histogram(*panel);
      int beats = 0;
      QTimer heartbeat;
      heartbeat.setInterval(1);
      QObject::connect(&heartbeat, &QTimer::timeout, [&] { ++beats; });
      heartbeat.start();
      Wait([&] { return Summary(histogram).contains("vertices"); });
      Check(beats > 3, "preview blocked the GUI event loop");
      const QString original = Summary(histogram);
      vtkSMPropertyHelper tolerance(filter, "AdaptiveTolerance");
      tolerance.SetUseUnchecked(true);
      // Start one job, then replace its settings before it can publish.
      tolerance.Set(0.01);
      Check(QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection), "refresh slot missing");
      tolerance.Set(0.005);
      QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
      tolerance.Set(0.0001);
      QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
      Wait([&] {
        const QString summary = Summary(histogram);
        return summary != original && summary.contains("vertices") && summary.contains("0.03");
      });
      if (QByteArray(name) == "SHYXAdaptiveIsotropicRemesher")
      {
        const int fullSamples = Samples(histogram);
        vtkNew<vtkSelection> selection;
        vtkNew<vtkSelectionNode> node;
        vtkNew<vtkIdTypeArray> ids;
        for (vtkIdType i = 0; i < 100; ++i)
          ids->InsertNextValue(i);
        node->SetFieldType(vtkSelectionNode::CELL);
        node->SetContentType(vtkSelectionNode::INDICES);
        node->SetSelectionList(ids);
        selection->AddNode(node);
        vtkSmartPointer<vtkSMSourceProxy> selected;
        selected.TakeReference(vtkSMSourceProxy::SafeDownCast(manager->NewProxy("sources", "TrivialProducer")));
        selected->UpdateVTKObjects();
        vtkTrivialProducer::SafeDownCast(selected->GetClientSideObject())->SetOutput(selection);
        selected->UpdatePipeline();
        // The ParaView selection widget expects the same AppendSelections
        // wrapper that Copy Active Selection produces, rather than a raw source.
        vtkSmartPointer<vtkSMSourceProxy> appended;
        appended.TakeReference(vtkSMSourceProxy::SafeDownCast(manager->NewProxy("filters", "AppendSelections")));
        vtkSMPropertyHelper(appended, "Input").Set(selected);
        vtkSMPropertyHelper(appended, "SelectionNames").Set("s0");
        vtkSMPropertyHelper(appended, "Expression").Set("s0");
        appended->UpdateVTKObjects();
        appended->UpdatePipeline();
        vtkSMPropertyHelper(filter, "Selection").Set(appended);
        QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
        Wait([&] { return Samples(histogram) > 0 && Samples(histogram) < fullSamples; });
        auto* selectionProperty = vtkSMInputProperty::SafeDownCast(filter->GetProperty("Selection"));
        // Empty unchecked lists mean "use checked proxies" in ParaView. A
        // null unchecked proxy is the explicit pre-Apply "clear selection".
        selectionProperty->SetUncheckedProxy(0, nullptr);
        QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
        Wait([&] { return Samples(histogram) == fullSamples; });
      }
      auto* live = histogram->findChild<QCheckBox*>();
      Check(live, "live refresh checkbox missing");
      live->setChecked(false);
      const QString paused = Summary(histogram);
      tolerance.Set(0.015);
      QElapsedTimer settle;
      settle.start();
      Wait([&] { return settle.elapsed() > 450; });
      Check(Summary(histogram) == paused, "disabled live refresh changed histogram");
      QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
      Wait([&] { return Summary(histogram) != paused; });
      // Destroy the receiver with work in flight. Its snapshots and VTK filters
      // remain owned by the job, and queued callbacks must not touch the panel.
      tolerance.Set(0.007);
      QMetaObject::invokeMethod(histogram, "onRefreshClicked", Qt::DirectConnection);
      panel.reset();
      settle.restart();
      Wait([&] { return settle.elapsed() > 250; });
      std::cout << "PASS " << name << " background, latest result, manual refresh, panel lifetime\n";
    }
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
