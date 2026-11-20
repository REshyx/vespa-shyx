#ifndef vtkSHYXVmtkCenterlineAdapter_h
#define vtkSHYXVmtkCenterlineAdapter_h

#include "vtkvmtkPolyDataCenterlines.h"
#include "vtkSHYXVmtkVoronoiData.h"

#include <chrono>
#include <string>

class SHYXVmtkTimingLog;

// Opening Centerlines uses surface point seeds on a closed surface and traces the
// full Voronoi diagram without resampling. Reuse VMTK's endpoint and line ordering.
class vtkSHYXVmtkCenterlineAdapter final : public vtkvmtkPolyDataCenterlines
{
public:
  static vtkSHYXVmtkCenterlineAdapter* New();
  vtkTypeMacro(vtkSHYXVmtkCenterlineAdapter, vtkvmtkPolyDataCenterlines);

  void SetVoronoiData(std::shared_ptr<const SHYXVmtkVoronoiData> data);
  std::shared_ptr<const SHYXVmtkVoronoiData> GetVoronoiData() const { return this->Data; }
  void               SetDeferredLogging(bool value) { this->DeferredLogging = value; }
  const std::string& GetTimingLog() const { return this->TimingLog; }
  void SetDiskLog(const std::shared_ptr<SHYXVmtkTimingLog>& log) { this->DiskLog = log; }
  void SetLogContext(const std::string& context) { this->LogContext = context; }
  vtkSetMacro(UseOctreeDelaunay, bool);
  vtkSetClampMacro(DelaunayBackend, int, 0, 1);

protected:
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

private:
  void LogStage(const char* stage, std::chrono::steady_clock::time_point start,
    const std::string& details = {});
  std::shared_ptr<const SHYXVmtkVoronoiData> Data;
  bool                                       DeferredLogging = false;
  std::string                                TimingLog;
  std::shared_ptr<SHYXVmtkTimingLog>         DiskLog;
  std::string                                LogContext;
  bool                                       UseOctreeDelaunay = false;
  int                                        DelaunayBackend = 0;
};

#endif
