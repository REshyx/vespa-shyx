#ifndef vtkSHYXVmtkTimingLog_h
#define vtkSHYXVmtkTimingLog_h

#include "vespaLog.h"
#include <string>

// A shared run context for this execution and its parallel Extra jobs.
class SHYXVmtkTimingLog
{
public:
  SHYXVmtkTimingLog();
  void Write(const std::string& message, bool display = true,
    const std::string& context = {});
  void Timing(const std::string& stage, double milliseconds,
    const std::string& details = {}, bool display = true,
    const std::string& context = {});

private:
  vespa::LogRun Run{vespa::LogChannel::Centerlines, "VMTK Opening Centerlines"};
};
#endif
