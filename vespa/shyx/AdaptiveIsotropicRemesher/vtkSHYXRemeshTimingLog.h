#ifndef vtkSHYXRemeshTimingLog_h
#define vtkSHYXRemeshTimingLog_h

#include "vespaLog.h"

#include <chrono>
#include <memory>
#include <string>
#include <utility>

namespace vespa_shyx_air_remesh_internals
{
inline std::filesystem::path RemeshTimingLogPath()
{
  return vespa::Log::FilePath(vespa::LogChannel::Remesh);
}

inline vespa::LogRun*& CurrentRemeshLogRun()
{
  static thread_local vespa::LogRun* run = nullptr;
  return run;
}

// Existing phase call sites stay small; nested phases inherit the outer run.
// Each background preview thread gets its own run, independent of the GUI thread.
class RemeshPhaseTimer
{
public:
  explicit RemeshPhaseTimer(std::string phase)
    : Phase(std::move(phase))
  {
    if (!CurrentRemeshLogRun())
    {
      this->OwnedRun = std::make_unique<vespa::LogRun>(vespa::LogChannel::Remesh, this->Phase);
      CurrentRemeshLogRun() = this->OwnedRun.get();
    }
    this->Run = CurrentRemeshLogRun();
    this->Context = std::make_unique<vespa::LogContext>(vespa::LogChannel::Remesh, *this->Run);
  }
  ~RemeshPhaseTimer() noexcept
  {
    this->Run->Timing(this->Phase, std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - this->Start).count());
    if (this->OwnedRun)
      CurrentRemeshLogRun() = nullptr;
  }
  RemeshPhaseTimer(const RemeshPhaseTimer&) = delete;
  RemeshPhaseTimer& operator=(const RemeshPhaseTimer&) = delete;

private:
  std::string Phase;
  std::unique_ptr<vespa::LogRun> OwnedRun;
  std::unique_ptr<vespa::LogContext> Context;
  vespa::LogRun* Run = nullptr;
  std::chrono::steady_clock::time_point Start = std::chrono::steady_clock::now();
};
}
#endif
