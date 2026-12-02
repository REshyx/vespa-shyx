#include "vespaLog.h"

#include <vtkOutputWindow.h>

#include <array>
#include <atomic>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace vespa
{
namespace
{
thread_local std::array<const LogRun*, 4> CurrentRuns{};

int ProcessId()
{
#ifdef _WIN32
  return _getpid();
#else
  return static_cast<int>(getpid());
#endif
}

std::string Timestamp(bool filename = false)
{
  const auto now = std::chrono::system_clock::now();
  const auto time = std::chrono::system_clock::to_time_t(now);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
    now.time_since_epoch()).count() % 1000;
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &time);
#else
  gmtime_r(&time, &utc);
#endif
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << std::put_time(&utc, filename ? "%Y%m%dT%H%M%S" : "%Y-%m-%dT%H:%M:%S")
       << (filename ? '_' : '.') << std::setfill('0') << std::setw(3) << ms << 'Z';
  return text.str();
}

std::filesystem::path EnvironmentPath(const char* name)
{
#ifdef _WIN32
  // Windows paths come from the wide environment, not the current ANSI code page.
  const std::wstring wideName(name, name + std::char_traits<char>::length(name));
  const auto* value = _wgetenv(wideName.c_str());
  return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
#else
  const auto* value = std::getenv(name);
  return value && *value ? std::filesystem::u8path(value) : std::filesystem::path{};
#endif
}

std::filesystem::path DefaultDirectory()
{
#ifdef _WIN32
  auto root = EnvironmentPath("LOCALAPPDATA");
  if (!root.empty())
    return root / "VESPA" / "logs";
#else
  auto root = EnvironmentPath("XDG_STATE_HOME");
  if (!root.empty())
    return root / "VESPA" / "logs";
  root = EnvironmentPath("HOME");
  if (!root.empty())
    return root / ".local" / "state" / "VESPA" / "logs";
#endif
  return std::filesystem::temp_directory_path() / "VESPA" / "logs";
}

struct Sink
{
  std::filesystem::path Path;
  std::ofstream Stream;
  bool Failed = false;
};

struct State
{
  std::mutex Mutex;
  std::optional<LogOptions> Options;
  const std::string Session = Timestamp(true) + '_' + std::to_string(ProcessId());
  std::array<Sink, 4> Sinks;

  bool Enabled(LogChannel) const
  {
    if (this->Options)
      return this->Options->Enabled;
    if (const auto* enabled = std::getenv("VESPA_LOG_ENABLED"))
      return std::string_view(enabled) == "1";
    return true; // An unset VESPA_LOG_ENABLED has the same meaning as "1".
  }

  std::filesystem::path Path(LogChannel channel) const
  {
    // Only the legacy-only configuration retains the old full-file override.
    const auto directory = this->Options ? this->Options->Directory : EnvironmentPath("VESPA_LOG_DIR");
    if (!this->Options && !std::getenv("VESPA_LOG_ENABLED") && directory.empty() &&
      channel == LogChannel::Remesh)
    {
      const auto legacy = EnvironmentPath("VESPA_REMESH_TIMING_LOG");
      if (!legacy.empty())
        return legacy;
    }
    const char* names[] = { "remesh.log", "centerlines.log", "clebsch.log", "dye.log" };
    return (directory.empty() ? DefaultDirectory() : directory) / this->Session /
      names[static_cast<std::size_t>(channel)];
  }

  void Close()
  {
    for (auto& sink : this->Sinks)
    {
      sink.Stream.close();
      sink.Stream.clear();
      sink.Path.clear();
      sink.Failed = false;
    }
  }
};

State& SharedState()
{
  static State state;
  return state;
}

std::string Escape(std::string_view value)
{
  std::string result;
  for (char c : value)
  {
    switch (c)
    {
      case '\\': result += "\\\\"; break;
      case '"': result += "\\\""; break;
      case '\n': result += "\\n"; break;
      case '\r': result += "\\r"; break;
      case '\t': result += "\\t"; break;
      default: result += c;
    }
  }
  return result;
}

void WriteRecord(LogChannel channel, LogLevel level, std::uint64_t runId,
  std::string_view context, std::string_view message, std::string_view fields) noexcept
{
  try
  {
    std::string warning;
    {
      auto& state = SharedState();
      std::lock_guard<std::mutex> lock(state.Mutex);
      if (!state.Enabled(channel))
        return;
      auto& sink = state.Sinks[static_cast<std::size_t>(channel)];
      const auto path = state.Path(channel);
      if (path != sink.Path)
      {
        sink.Stream.close();
        sink.Stream.clear();
        sink.Path = path;
        sink.Failed = false;
      }
      if (sink.Failed)
        return;
      if (!sink.Stream.is_open())
      {
        std::error_code error;
        if (!path.parent_path().empty())
          std::filesystem::create_directories(path.parent_path(), error);
        if (!error)
          sink.Stream.open(path, std::ios::out | std::ios::app | std::ios::binary);
      }
      if (sink.Stream.is_open())
      {
        const char* levels[] = { "INFO", "WARN", "ERROR" };
        std::ostringstream prefix;
        prefix.imbue(std::locale::classic());
        prefix << Timestamp() << ' ' << levels[static_cast<std::size_t>(level)]
               << " pid=" << ProcessId() << " tid=" << std::this_thread::get_id()
               << " run=" << runId << " context=\"" << Escape(context) << "\" ";
        // Every physical line has metadata, including lines in old multi-line messages.
        do
        {
          const auto end = message.find_first_of("\r\n");
          const auto line = message.substr(0, end);
          if (!line.empty() || !fields.empty())
            sink.Stream << prefix.str() << fields << "message=\"" << Escape(line) << "\"\n";
          if (end == std::string_view::npos)
            break;
          const auto skip = message[end] == '\r' && end + 1 < message.size() &&
            message[end + 1] == '\n' ? 2 : 1;
          message.remove_prefix(end + skip);
        } while (!message.empty());
        sink.Stream.flush();
      }
      if (!sink.Stream.is_open() || !sink.Stream)
      {
        sink.Failed = true;
        warning = "[VESPA Log] Unable to write log: " + path.u8string() + '\n';
      }
    }
    // Observers may call the logger again. Never notify while holding its mutex.
    if (!warning.empty())
      vtkOutputWindowDisplayWarningText(warning.c_str());
  }
  catch (...)
  {
    // Diagnostics cannot replace algorithm results or exceptions.
  }
}
}

void Log::Configure(const LogOptions& options)
{
  auto& state = SharedState();
  std::lock_guard<std::mutex> lock(state.Mutex);
  state.Options = options;
  state.Close();
}

void Log::ResetConfiguration()
{
  auto& state = SharedState();
  std::lock_guard<std::mutex> lock(state.Mutex);
  state.Options.reset();
  state.Close();
}

bool Log::Enabled(LogChannel channel) noexcept
{
  try
  {
    auto& state = SharedState();
    std::lock_guard<std::mutex> lock(state.Mutex);
    return state.Enabled(channel);
  }
  catch (...) { return false; }
}

bool Log::Enabled() noexcept
{
  return Log::Enabled(LogChannel::Centerlines);
}

std::filesystem::path Log::FilePath(LogChannel channel)
{
  auto& state = SharedState();
  std::lock_guard<std::mutex> lock(state.Mutex);
  return state.Path(channel);
}

void Log::Write(LogChannel channel, LogLevel level, std::uint64_t runId,
  std::string_view context, std::string_view message) noexcept
{
  WriteRecord(channel, level, runId, context, message, {});
}

void Log::Timing(LogChannel channel, std::uint64_t runId, std::string_view context,
  std::string_view stage, double milliseconds) noexcept
{
  try
  {
    std::ostringstream fields;
    fields.imbue(std::locale::classic());
    fields << "stage=\"" << Escape(stage) << "\" duration_ms=" << std::fixed
           << std::setprecision(3) << milliseconds << ' ';
    WriteRecord(channel, LogLevel::Info, runId, context, {}, fields.str());
  }
  catch (...) {}
}

LogRun::LogRun(LogChannel channel, std::string_view name) noexcept
  : Channel(channel), Exceptions(std::uncaught_exceptions())
{
  try
  {
    if (Log::Enabled(channel))
    {
      static std::atomic<std::uint64_t> sequence{ 1 };
      this->Name = name;
      this->RunId = sequence.fetch_add(1);
      this->Write("begin");
    }
  }
  catch (...) {}
}

LogRun::~LogRun() noexcept
{
  this->Timing("Run total", std::chrono::duration<double, std::milli>(
    std::chrono::steady_clock::now() - this->Start).count());
  this->Write(std::uncaught_exceptions() > this->Exceptions ? "end (exception)" : "end");
}

void LogRun::Write(std::string_view message, std::string_view context, LogLevel level) const noexcept
{
  if (this->RunId)
    Log::Write(this->Channel, level, this->RunId, context.empty() ? this->Name : context, message);
}

void LogRun::Timing(std::string_view stage, double milliseconds, std::string_view context) const noexcept
{
  if (this->RunId)
    Log::Timing(this->Channel, this->RunId, context.empty() ? this->Name : context, stage, milliseconds);
}

LogScope::LogScope(const LogRun& run, std::string_view stage, std::string_view context)
  : Run(run), Stage(stage), Context(context)
{
}

LogScope::~LogScope() noexcept
{
  this->Run.Timing(this->Stage, std::chrono::duration<double, std::milli>(
    std::chrono::steady_clock::now() - this->Start).count(), this->Context);
}

LogContext::LogContext(LogChannel channel, const LogRun& run) noexcept
  : Channel(channel), Previous(CurrentRuns[static_cast<std::size_t>(channel)])
{
  CurrentRuns[static_cast<std::size_t>(channel)] = &run;
}

LogContext::~LogContext() noexcept
{
  CurrentRuns[static_cast<std::size_t>(this->Channel)] = this->Previous;
}

const LogRun* LogContext::Current(LogChannel channel) noexcept
{
  return CurrentRuns[static_cast<std::size_t>(channel)];
}
}
