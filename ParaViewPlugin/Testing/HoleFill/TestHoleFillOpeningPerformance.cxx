#include <pqApplicationCore.h>
#include <pqInterfaceTracker.h>
#include <pqStandardPropertyWidgetInterface.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqProxyWidget.h>
#include <pqServerResource.h>
#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QVTKRenderWindowAdapter.h>
#include <vtkAlgorithm.h>
#include <vtkCellArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSMSourceProxy.h>
#include <vtkSMPropertyHelper.h>
#include <vtkTrivialProducer.h>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv)
{
  if (argc<2) { return 2; }
  const QString plugin = QString::fromLocal8Bit(argv[1]);
  const int n = argc>2 ? std::stoi(argv[2]) : 512;
  QSurfaceFormat::setDefaultFormat(QVTKRenderWindowAdapter::defaultFormat(false));
  QApplication app(argc,argv);
  try
  {
    pqApplicationCore core(argc,argv,nullptr,false);
    core.interfaceTracker()->addInterface(new pqStandardPropertyWidgetInterface(core.interfaceTracker()));
    auto* builder = core.getObjectBuilder();
    auto* server = builder->createServer(pqServerResource("builtin:"));
    QString error;
    if (core.getPluginManager()->loadExtension(server,plugin,&error,false)==pqPluginManager::NOTLOADED)
    { throw std::runtime_error(error.toStdString()); }
    vtkNew<vtkPoints> points; points->SetDataTypeToDouble();
    for (int j=0;j<=n;++j) { for(int i=0;i<=n;++i) { points->InsertNextPoint(i,j,0); } }
    vtkNew<vtkCellArray> cells;
    int expected=1;
    for(int j=0;j<n;++j)
    {
      for(int i=0;i<n;++i)
      {
        if(i%24==12 && j%24==12 && i<n-1 && j<n-1) { ++expected; continue; }
        const vtkIdType p=static_cast<vtkIdType>(j)*(n+1)+i;
        const vtkIdType a[]={p,p+1,p+n+2}, b[]={p,p+n+2,p+n+1};
        cells->InsertNextCell(3,a); cells->InsertNextCell(3,b);
      }
    }
    vtkNew<vtkPolyData> mesh; mesh->SetPoints(points); mesh->SetPolys(cells);
    auto* input=builder->createSource("sources","TrivialProducer",server);
    vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject())->SetOutput(mesh);
    input->getSourceProxy()->UpdatePipeline();
    auto* filter=builder->createFilter("filters","SHYXHoleFillFilter",input);
    auto* proxy=filter->getSourceProxy(); proxy->UpdateVTKObjects();
    auto* algo=vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    const auto time=algo->GetOutputDataObject(0)->GetMTime();
    pqProxyWidget panel(proxy); panel.filterWidgets();
    for(int k=0;k<4;++k) { QApplication::processEvents(); }
    QCheckBox* enable=nullptr;
    for(auto* box:panel.findChildren<QCheckBox*>()) { if(box->text()=="Detect all openings") { enable=box; } }
    auto* table=panel.findChild<QTableWidget*>("SHYXHoleFillOpeningTable");
    auto* refresh=panel.findChild<QPushButton*>("RefreshOpenings");
    if(!enable || !table || !refresh) { throw std::runtime_error("Controls missing"); }
    auto run=[&](bool force) {
      QElapsedTimer timer; timer.start();
      if(force) { refresh->click(); } else { enable->click(); }
      for(int k=0;k<4;++k) { QApplication::processEvents(); }
      if(table->rowCount()!=expected || algo->GetOutputDataObject(0)->GetMTime()!=time)
      { throw std::runtime_error("Wrong openings or modified output"); }
      return timer.nsecsElapsed()/1e6;
    };
    auto runs=[&]() {
      for(unsigned int i=0;i<input->getProxy()->GetNumberOfConsumers();++i)
      {
        auto* candidate=input->getProxy()->GetConsumerProxy(i);
        if(candidate!=proxy && candidate->GetProperty("DetectOpeningsOnly") &&
          vtkSMPropertyHelper(candidate,"DetectOpeningsOnly").GetAsInt())
        {
          auto* prop=candidate->GetProperty("OpeningDetectionRuns");
          if(prop) { candidate->UpdatePropertyInformation(prop); return vtkSMPropertyHelper(prop).GetAsInt(); }
        }
      }
      return -1;
    };
    const double first=run(false);
    const int firstRuns=runs();
    enable->click(); QApplication::processEvents();
    const double repeat=run(false);
    const int repeatRuns=runs();
    const double forced=run(true);
    const int refreshRuns=runs();
    if(firstRuns<1 || repeatRuns!=firstRuns || refreshRuns!=firstRuns+1)
    { throw std::runtime_error("Toggle cache or forced refresh execution count is incorrect"); }
    enable->click(); QApplication::processEvents();
    points->SetPoint(0,0,0,0.25); points->Modified(); mesh->Modified();
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    run(false);
    if(runs()!=refreshRuns+1) { throw std::runtime_error("Changed input reused a stale preview cache"); }
    std::cerr << "HOLE_FILL_BENCH faces=" << mesh->GetNumberOfCells() << " openings=" << expected
      << " first_ms=" << first << " repeat_ms=" << repeat << " refresh_ms=" << forced
      << " runs=" << firstRuns << ',' << repeatRuns << ',' << refreshRuns << '\n';
  }
  catch(const std::exception& e) { std::cerr << "HOLE_FILL_BENCH_FAIL " << e.what() << '\n'; return 1; }
  return 0;
}
