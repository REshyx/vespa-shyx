#include <pqApplicationCore.h>
#include <pqObjectBuilder.h>
#include <pqPipelineSource.h>
#include <pqPluginManager.h>
#include <pqServerResource.h>
#include <QApplication>
#include <QElapsedTimer>
#include <vtkAlgorithm.h>
#include <vtkCellArray.h>
#include <vtkDataArraySelection.h>
#include <vtkFeatureEdges.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSelectionNode.h>
#include <vtkSMSelectionHelper.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMSourceProxy.h>
#include <vtkSMSessionProxyManager.h>
#include <vtkSMStringVectorProperty.h>
#include <vtkTrivialProducer.h>
#include <vtkStaticPointLocator.h>
#include <vector>
#include <cmath>
#include <iostream>
#include <stdexcept>
int main(int argc, char** argv)
{
  if (argc<2) { return 2; }
  const QString plugin=QString::fromLocal8Bit(argv[1]);
  const int n=argc>2 ? std::stoi(argv[2]) : 256;
  const int patchWidth=argc>3 ? std::stoi(argv[3]) : 1;
  QApplication app(argc,argv);
  try
  {
    pqApplicationCore core(argc,argv,nullptr,false);
    auto* builder=core.getObjectBuilder();
    auto* server=builder->createServer(pqServerResource("builtin:"));
    QString error;
    if (core.getPluginManager()->loadExtension(server,plugin,&error,false)==pqPluginManager::NOTLOADED)
    { throw std::runtime_error(error.toStdString()); }
    const int layers=n/4;
    vtkNew<vtkPoints> points; points->SetDataTypeToDouble();
    for (int z=0;z<=layers;++z)
    {
      for (int i=0;i<n;++i)
      {
        const double angle=6.283185307179586*i/n;
        points->InsertNextPoint(std::cos(angle),std::sin(angle),8.0*z/layers);
      }
    }
    const vtkIdType selectedCell=static_cast<vtkIdType>(layers/2)*n*2+2*(n/3);
    vtkNew<vtkCellArray> cells;
    for (vtkIdType z=0;z<layers;++z)
    {
      for (vtkIdType i=0;i<n;++i)
      {
        const vtkIdType a=z*n+i,b=z*n+(i+1)%n;
        const vtkIdType t1[]={a,b,b+n},t2[]={a,b+n,a+n};
        cells->InsertNextCell(3,t1); cells->InsertNextCell(3,t2);
      }
    }
    vtkNew<vtkPolyData> mesh; mesh->SetPoints(points);mesh->SetPolys(cells);
    auto* input=builder->createSource("sources","TrivialProducer",server);
    auto* producer=vtkTrivialProducer::SafeDownCast(input->getProxy()->GetClientSideObject());
    producer->SetOutput(mesh); input->getSourceProxy()->UpdatePipeline();
    auto* filter=builder->createFilter("filters","SHYXHoleFillFilter",input);
    auto* proxy=filter->getSourceProxy();
    vtkSmartPointer<vtkSMProxy> source;
    source.TakeReference(proxy->GetSessionProxyManager()->NewProxy("sources","IDSelectionSource"));
    std::vector<vtkIdType> selectedIds;
    for (int z=0;z<patchWidth;++z)
    {
      for (int i=0;i<patchWidth;++i)
      {
        const auto cell=selectedCell+2*i+static_cast<vtkIdType>(z)*n*2;
        selectedIds.insert(selectedIds.end(),{-1,cell});
        if (patchWidth>1) { selectedIds.insert(selectedIds.end(),{-1,cell+1}); }
      }
    }
    vtkSMPropertyHelper(source,"IDs").Set(selectedIds.data(),static_cast<unsigned int>(selectedIds.size()));
    vtkSMPropertyHelper(source,"FieldType").Set(vtkSelectionNode::CELL);source->UpdateVTKObjects();
    vtkSmartPointer<vtkSMProxy> selection;
    selection.TakeReference(vtkSMSelectionHelper::NewAppendSelectionsFromSelectionSource(vtkSMSourceProxy::SafeDownCast(source)));
    vtkSMPropertyHelper(proxy,"Selection").Set(selection);
    vtkSMPropertyHelper(proxy,"UseSelection").Set(1);
    // The optional list restricts this benchmark to the tiny hole. Obtain its
    // name with a metadata-only execution, leaving Apply topology uncached.
    vtkSMPropertyHelper(proxy,"EnableOpeningSelection").Set(1);
    vtkSMPropertyHelper(proxy,"DetectOpeningsOnly").Set(1);
    proxy->UpdateVTKObjects();proxy->UpdatePipeline();proxy->UpdatePropertyInformation();
    const std::string initialMetadata=vtkSMPropertyHelper(proxy,"OpeningMetadata").GetAsString();
    const auto initialLast=initialMetadata.rfind('\n',initialMetadata.size()-2);
    const auto initialStart=initialLast==std::string::npos ? 0 : initialLast+1;
    const auto initialKey=initialMetadata.substr(initialStart,initialMetadata.find('\t',initialStart)-initialStart);
    vtkSMPropertyHelper(proxy,"OpeningStatus").SetStatus(initialKey.c_str(),1);
    vtkSMPropertyHelper(proxy,"DetectOpeningsOnly").Set(0);
    vtkSMPropertyHelper(proxy,"EnableOpeningSelection").Set(0);
    auto* algorithm=vtkAlgorithm::SafeDownCast(proxy->GetClientSideObject());
    int execution=0;
    auto run=[&](int continuity, bool expectLocal=true) {
      ++execution;
      vtkSMPropertyHelper(proxy,"FairingContinuity").Set(continuity);proxy->UpdateVTKObjects();
      QElapsedTimer timer;timer.start();proxy->UpdatePipeline();
      const double elapsed=timer.nsecsElapsed()/1e6;
      auto* result=vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0));
      vtkNew<vtkFeatureEdges> edges;edges->SetInputData(result);edges->BoundaryEdgesOn();
      edges->FeatureEdgesOff();edges->ManifoldEdgesOff();edges->NonManifoldEdgesOff();edges->Update();
      if (edges->GetOutput()->GetNumberOfCells()!=(vtkSMPropertyHelper(proxy,"UseSelection").GetAsInt() || vtkSMPropertyHelper(proxy,"EnableOpeningSelection").GetAsInt()?2*n:0) || result->GetNumberOfCells()<=mesh->GetNumberOfCells()-static_cast<vtkIdType>(selectedIds.size()/2))
      {
        std::cerr<<"PATCH_DEBUG run="<<execution<<" continuity="<<continuity<<" edges="<<edges->GetOutput()->GetNumberOfCells()<<" faces="<<result->GetNumberOfCells()<<'\n';
        throw std::runtime_error("Selected small hole was not filled or original ports were closed");
      }
      proxy->UpdatePropertyInformation();
      const std::string path=vtkSMPropertyHelper(proxy,"FillExecutionPath").GetAsString();
      const int local=vtkSMPropertyHelper(proxy,"LocalFillFaces").GetAsInt();
      if (expectLocal && (path!="CGAL local patch" || local<=0 || (vtkSMPropertyHelper(proxy,"EnableOpeningSelection").GetAsInt() && local>500)))
      { throw std::runtime_error("Small hole did not use a bounded local CGAL neighborhood"); }
      if (!expectLocal && path!="CGAL full surface")
      { throw std::runtime_error("Ambiguous topology did not use the original CGAL path"); }
      return elapsed;
    };
    const double first=run(0);
    if (std::string(vtkSMPropertyHelper(proxy,"OpeningMetadata").GetAsString())!="")
    { throw std::runtime_error("Selection-only mode discovered unrelated openings"); }
    const int prepared=vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt();
    const double repeat=run(1);
    if (vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt()!=prepared)
    { throw std::runtime_error("Changing Fairing Continuity rebuilt the full topology"); }
    // In detection mode, check only the small hole, leaving both large ports open.
    vtkSMPropertyHelper(proxy,"EnableOpeningSelection").Set(1);proxy->UpdateVTKObjects();proxy->UpdatePipeline();
    proxy->UpdatePropertyInformation();
    auto* names=vtkSMStringVectorProperty::SafeDownCast(proxy->GetProperty("OpeningInfo"));
    if (!names || names->GetNumberOfElements()!=6) { throw std::runtime_error("Expected three boundary loops"); }
    std::string small;
    // Metadata sorted by area descending: last row is the tiny removed triangle.
    const std::string metadata=vtkSMPropertyHelper(proxy,"OpeningMetadata").GetAsString();
    const auto last=metadata.rfind('\n',metadata.size()-2);
    const auto start=last==std::string::npos ? 0 : last+1;
    small=metadata.substr(start,metadata.find('\t',start)-start);
    vtkSMPropertyHelper(proxy,"OpeningStatus").SetStatus(small.c_str(),1);
    const int detectedPrepared=vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt();
    const double detected=run(2);
    const int detectedLocalFaces=vtkSMPropertyHelper(proxy,"LocalFillFaces").GetAsInt();
    if (vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt()!=detectedPrepared)
    { throw std::runtime_error("Changing checked openings rebuilt the full topology"); }
    // Changed geometry must invalidate cached topology; old row checks keep their geometry key.
    points->SetPoint(0,1,0,-0.125);points->Modified();mesh->Modified();
    input->getSourceProxy()->MarkModified(input->getSourceProxy());
    run(0);
    if (vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt()!=detectedPrepared+1)
    { throw std::runtime_error("Changed input reused stale fill topology"); }
    // Selection changes on the same source must invalidate the removal/topology cache.
    const auto savedIds=selectedIds;
    for (std::size_t i=1;i<selectedIds.size();i+=2) { selectedIds[i]+=2; }
    vtkSMPropertyHelper(source,"IDs").Set(selectedIds.data(),static_cast<unsigned int>(selectedIds.size()));
    source->UpdateVTKObjects();proxy->UpdatePipeline();proxy->UpdatePropertyInformation();
    if (vtkSMPropertyHelper(proxy,"FillPreparationRuns").GetAsInt()!=detectedPrepared+2)
    { throw std::runtime_error("Changed Selection reused stale fill topology"); }
    auto selectSmall=[&]() {
      const std::string data=vtkSMPropertyHelper(proxy,"OpeningMetadata").GetAsString();
      const auto lastLine=data.rfind('\n',data.size()-2);
      const auto lineStart=lastLine==std::string::npos ? 0 : lastLine+1;
      const auto key=data.substr(lineStart,data.find('\t',lineStart)-lineStart);
      vtkSMPropertyHelper(proxy,"OpeningStatus").SetStatus(key.c_str(),1);
      // Reintroduced rims start unchecked on the VTK side, even if an old SM
      // entry still stores 1. Explicitly re-send the scripted check request.
      proxy->UpdateProperty("OpeningStatus",1);
    };
    selectSmall();run(1);
    selectedIds=savedIds;
    vtkSMPropertyHelper(source,"IDs").Set(selectedIds.data(),static_cast<unsigned int>(selectedIds.size()));
    source->UpdateVTKObjects();proxy->UpdatePipeline();proxy->UpdatePropertyInformation();selectSmall();run(2);
    if (patchWidth>1)
    {
      // An unrelated duplicate face forces the original soup/CGAL path. Compare
      // the C0/C1/C2 patch to the local result on the same repaired geometry.
      vtkNew<vtkPolyData> duplicate;duplicate->DeepCopy(mesh);
      vtkIdType ids[3],count;duplicate->GetPolys()->GetCellAtId(0,count,ids);
      duplicate->GetPolys()->InsertNextCell(3,ids);duplicate->Modified();
      for (int mode : {0,1})
      {
        vtkSMPropertyHelper(proxy,"EnableOpeningSelection").Set(mode);
        for (int c : {0,1,2})
        {
          producer->SetOutput(mesh);input->getSourceProxy()->MarkModified(input->getSourceProxy());
          run(c);
          vtkNew<vtkPolyData> local;
          local->DeepCopy(vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0)));
          producer->SetOutput(duplicate);input->getSourceProxy()->MarkModified(input->getSourceProxy());
          run(c,false);
          auto* full=vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0));
          if (local->GetNumberOfCells()!=full->GetNumberOfCells() || local->GetNumberOfPoints()!=full->GetNumberOfPoints())
          { throw std::runtime_error("Local and full CGAL patches have different topology"); }
          vtkNew<vtkStaticPointLocator> locator;locator->SetDataSet(full);locator->BuildLocator();
          for (vtkIdType v=0;v<local->GetNumberOfPoints();++v)
          {
            double p[3],q[3];local->GetPoint(v,p);full->GetPoint(locator->FindClosestPoint(p),q);
            double distance=0;
            for (int a=0;a<3;++a) { distance+=(p[a]-q[a])*(p[a]-q[a]); }
            if (distance>1e-10) { throw std::runtime_error("Local fairing differs from the full CGAL patch"); }
          }
        }
      }
    }
    std::cerr<<"HOLE_FILL_APPLY_BENCH faces="<<mesh->GetNumberOfCells()<<" selected_cells="<<selectedIds.size()/2<<" ports="<<n
      <<" selection_c0_ms="<<first<<" selection_c1_ms="<<repeat<<" detected_c2_ms="<<detected<<" local_faces="<<detectedLocalFaces<<'\n';
  }
  catch(const std::exception& e) { std::cerr<<"HOLE_FILL_APPLY_FAIL "<<e.what()<<'\n';return 1; }
  return 0;
}
