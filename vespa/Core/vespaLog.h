#ifndef vespaLog_h
#define vespaLog_h

#include "vtkVESPACoreModule.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace vespa
{
enum class LogChannel { Remesh, Centerlines, Clebsch, Dye };
enum class LogLevel { Info, Warning, Error };

struct LogOptions
{
  bool Enabled = false;
  std::filesystem::path Directory; // Root; a process-session subdirectory is added.
};

// One implementation in vtkVESPACore owns configuration and every channel stream.
// No files/directories are created while disabled. See Core/README.md.
class VTKVESPACORE_EXPORT Log
{
public:
  static void Configure(const LogOptions& options);
  static void ResetConfiguration(); // Resume environment configuration; close streams.
  static bool Enabled(LogChannel channel) noexcept;
  static bool Enabled() noexcept;
  static std::filesystem::path FilePath(LogChannel channel);
  static void Write(LogChannel channel, LogLevel level, std::uint64_t runId,
    std::string_view context, std::string_view message) noexcept;
  static void Timing(LogChannel channel, std::uint64_t runId, std::string_view context,
    std::string_view stage, double milliseconds) noexcept;
};

// A run may be shared by parallel workers. Its lifetime must encompass their work.
class VTKVESPACORE_EXPORT LogRun
{
public:
  explicit LogRun(LogChannel channel, std::string_view name) noexcept;
  ~LogRun() noexcept;
  LogRun(const LogRun&) = delete;
  LogRun& operator=(const LogRun&) = delete;
  std::uint64_t Id() const noexcept { return this->RunId; }
  void Write(std::string_view message, std::string_view context = {},
    LogLevel level = LogLevel::Info) const noexcept;
  void Timing(std::string_view stage, double milliseconds,
    std::string_view context = {}) const noexcept;

private:
  LogChannel Channel;
  std::uint64_t RunId = 0;
  std::string Name;
  std::chrono::steady_clock::time_point Start = std::chrono::steady_clock::now();
  int Exceptions = 0;
};

class VTKVESPACORE_EXPORT LogScope
{
public:
  LogScope(const LogRun& run, std::string_view stage, std::string_view context = {});
  ~LogScope() noexcept;
  LogScope(const LogScope&) = delete;
  LogScope& operator=(const LogScope&) = delete;

private:
  const LogRun& Run;
  std::string Stage, Context;
  std::chrono::steady_clock::time_point Start = std::chrono::steady_clock::now();
};

// Bind an existing run on this thread so lower-level helpers can add timings
// without depending on their caller. Bindings nest and never cross threads.
class VTKVESPACORE_EXPORT LogContext
{
public:
  LogContext(LogChannel channel, const LogRun& run) noexcept;
  ~LogContext() noexcept;
  LogContext(const LogContext&) = delete;
  LogContext& operator=(const LogContext&) = delete;
  static const LogRun* Current(LogChannel channel) noexcept;

private:
  LogChannel Channel;
  const LogRun* Previous;
};
}
#endif
