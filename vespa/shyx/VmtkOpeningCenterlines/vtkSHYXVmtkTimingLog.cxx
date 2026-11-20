#include "vtkSHYXVmtkTimingLog.h"
#include <vtkOutputWindow.h>

#include <iomanip>
#include <sstream>

SHYXVmtkTimingLog::SHYXVmtkTimingLog()
{
  if (this->Run.Id())
  {
    try
    {
      const auto path = vespa::Log::FilePath(vespa::LogChannel::Centerlines);
      const std::string message = "[SHYX VMTK Opening Centerlines] Timing log file = " +
        path.u8string() + "\n";
      vtkOutputWindowDisplayText(message.c_str());
    }
    catch (...) {}
  }
}

void SHYXVmtkTimingLog::Write(const std::string& message, bool display,
  const std::string& context)
{
  this->Run.Write(message, context);
  if (display)
    vtkOutputWindowDisplayText(message.c_str());
}

void SHYXVmtkTimingLog::Timing(const std::string& stage, double milliseconds,
  const std::string& details, bool display, const std::string& context)
{
  this->Run.Timing(stage, milliseconds, context);
  if (!details.empty())
    this->Run.Write(details, context);
  if (display)
  {
    std::ostringstream message;
    message << "[SHYX VMTK Opening Centerlines] " << stage << " = " << std::fixed
            << std::setprecision(3) << milliseconds << " ms" << details << '\n';
    vtkOutputWindowDisplayText(message.str().c_str());
  }
}
