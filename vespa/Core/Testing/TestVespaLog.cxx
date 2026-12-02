#include "vespaLog.h"
#include <vtksys/SystemTools.hxx>
#include <vtkCallbackCommand.h>
#include <vtkCommand.h>
#include <vtkNew.h>
#include <vtkOutputWindow.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace vespa;
namespace
{
void Check(bool value, const char* message)
{
  if (!value) throw std::runtime_error(message);
}
std::string Read(const fs::path& path)
{
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
struct Environment
{
  std::string Name, Value;
  bool Present;
  explicit Environment(const char* name)
    : Name(name), Present(vtksys::SystemTools::GetEnv(name, this->Value)) {}
  ~Environment()
  {
    if (Present) vtksys::SystemTools::PutEnv(Name + '=' + Value);
    else vtksys::SystemTools::UnPutEnv(Name);
  }
};
}

int TestVespaLog(int, char**)
{
  Environment enabled("VESPA_LOG_ENABLED"), directory("VESPA_LOG_DIR"),
    legacy("VESPA_REMESH_TIMING"), legacyPath("VESPA_REMESH_TIMING_LOG");
  try
  {
    const auto scratch = fs::temp_directory_path() / ("vespa-log-tests-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto root = scratch / fs::u8path(u8"日志 路径");
    vtksys::SystemTools::UnPutEnv("VESPA_LOG_ENABLED");
    vtksys::SystemTools::UnPutEnv("VESPA_REMESH_TIMING");
    vtksys::SystemTools::UnPutEnv("VESPA_REMESH_TIMING_LOG");
    const auto defaultRoot = scratch / "default";
    vtksys::SystemTools::PutEnv("VESPA_LOG_DIR=" + defaultRoot.u8string());
    Log::ResetConfiguration();
    Check(Log::Enabled(), "logging is not on by default");
    Check(!fs::exists(defaultRoot), "querying default configuration created directories");
    for (auto channel :
      { LogChannel::Remesh, LogChannel::Centerlines, LogChannel::Clebsch, LogChannel::Dye })
    {
      Check(Log::Enabled(channel), "default global enable omitted a log channel");
      LogRun run(channel, "default execution");
      Check(run.Id() != 0, "default run lacks ID");
      run.Write("default logging without enable environment variable");
    }
    const auto defaultPath = Log::FilePath(LogChannel::Centerlines);
    Check(Read(defaultPath).find("default logging without enable environment variable") !=
      std::string::npos, "default records were not written/flushed");
    Check(std::distance(fs::directory_iterator(defaultPath.parent_path()),
      fs::directory_iterator{}) == 4, "default logging did not create all four files");

    vtksys::SystemTools::PutEnv("VESPA_LOG_ENABLED=0");
    vtksys::SystemTools::PutEnv("VESPA_LOG_DIR=" + root.u8string());
    Check(!Log::Enabled(), "explicit disable did not override the global default");
    for (auto channel :
      { LogChannel::Remesh, LogChannel::Centerlines, LogChannel::Clebsch, LogChannel::Dye })
    {
      LogRun run(channel, "disabled");
      run.Write("must not write");
      Log::Write(channel, LogLevel::Info, 0, {}, "direct write while disabled");
    }
    Check(!fs::exists(root), "disabled logging created directories");

    vtksys::SystemTools::PutEnv("VESPA_LOG_ENABLED=1");
    fs::path session;
    std::vector<std::uint64_t> runIds;
    for (auto channel :
      { LogChannel::Remesh, LogChannel::Centerlines, LogChannel::Clebsch, LogChannel::Dye })
    {
      LogRun run(channel, "first execution");
      Check(run.Id() != 0, "enabled run lacks ID");
      runIds.push_back(run.Id());
      run.Write("first line\r\nsecond line\nthird line", "quoted \"context\"\t");
      { LogScope scope(run, "test stage"); }
      const auto path = Log::FilePath(channel);
      Check(path.parent_path().parent_path() == root, "wrong root directory");
      if (session.empty()) session = path.parent_path();
      Check(session == path.parent_path(), "channels do not share a session directory");
      Check(Read(path).find("third line") != std::string::npos, "records were not immediately flushed");
    }
    Check(runIds[0] != runIds[1] && runIds[1] != runIds[2], "run IDs are not distinct");
    Check(std::distance(fs::directory_iterator(session), fs::directory_iterator{}) == 4,
      "expected exactly four files");
    const auto path = Log::FilePath(LogChannel::Clebsch);
    const auto before = Read(path);
    {
      LogRun run(LogChannel::Clebsch, "second execution");
      std::vector<std::thread> threads;
      for (int thread = 0; thread < 4; ++thread)
        threads.emplace_back([&run, thread] {
          for (int i = 0; i < 50; ++i)
            run.Write("worker=" + std::to_string(thread) + " record=" + std::to_string(i), "Extra_1/inlet_A");
        });
      for (auto& thread : threads) thread.join();
      const auto after = Read(path);
      Check(after.compare(0, before.size(), before) == 0, "a subsequent run overwrote old records");
      for (int thread = 0; thread < 4; ++thread)
        for (int i = 0; i < 50; ++i)
        {
          const auto record = "message=\"worker=" + std::to_string(thread) + " record=" + std::to_string(i) + "\"";
          const auto first = after.find(record);
          Check(first != std::string::npos && after.find(record, first + 1) == std::string::npos,
            "concurrent record missing or duplicated");
        }
    }
    const std::regex format(R"(^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z (INFO|WARN|ERROR) pid=\d+ tid=\S+ run=\d+ context=".*" .*$)");
    for (const auto& entry : fs::directory_iterator(session))
    {
      std::istringstream stream(Read(entry.path()));
      std::string line;
      while (std::getline(stream, line))
        Check(std::regex_match(line, format), "invalid or interleaved physical record");
    }
    Check(before.find("duration_ms=") != std::string::npos, "timing is not in milliseconds");
    Check(before.find("quoted \\\"context\\\"\\t") != std::string::npos, "context escaping failed");

    vtksys::SystemTools::PutEnv("VESPA_REMESH_TIMING=1");
    vtksys::SystemTools::PutEnv("VESPA_LOG_ENABLED=0");
    const auto stopped = Read(path);
    { LogRun run(LogChannel::Clebsch, "disabled after writing"); }
    Check(!Log::Enabled(LogChannel::Remesh), "legacy flag bypassed global disable");
    Check(Read(path) == stopped, "disabled logger continued writing");
    const auto overrideRoot = scratch / "configured";
    Log::Configure({true, overrideRoot});
    Check(Log::Enabled(), "C++ configuration did not override environment");
    { LogRun run(LogChannel::Remesh, "C++ override"); }
    Check(fs::exists(Log::FilePath(LogChannel::Remesh)), "C++ configuration did not write");
    Log::Configure({false, scratch / "never-created"});
    { LogRun run(LogChannel::Remesh, "C++ disable"); }
    Check(!fs::exists(scratch / "never-created"), "C++ disable created a directory");

    Log::ResetConfiguration();
    vtksys::SystemTools::UnPutEnv("VESPA_LOG_ENABLED");
    vtksys::SystemTools::UnPutEnv("VESPA_LOG_DIR");
    const auto legacyFile = scratch / "legacy" / fs::u8path(u8"旧日志.log");
    vtksys::SystemTools::PutEnv("VESPA_REMESH_TIMING_LOG=" + legacyFile.u8string());
    Check(Log::Enabled(LogChannel::Remesh) && Log::Enabled(LogChannel::Centerlines) &&
      Log::Enabled(LogChannel::Clebsch), "legacy remesh flag changed global default logging");
    { LogRun run(LogChannel::Remesh, "legacy"); }
    Check(Read(legacyFile).find("legacy") != std::string::npos, "legacy file override failed");
    vtksys::SystemTools::PutEnv("VESPA_LOG_DIR=" + root.u8string());
    Check(Log::FilePath(LogChannel::Remesh).parent_path() == session, "new directory did not override legacy path");
    vtksys::SystemTools::PutEnv("VESPA_LOG_ENABLED=1");
    Check(Log::Enabled(LogChannel::Centerlines), "global enable did not enable centerlines");

    const auto blocked = scratch / "blocked";
    { std::ofstream file(blocked); file << "unchanged"; }
    Log::Configure({true, blocked / "child"});
    int warnings = 0;
    vtkNew<vtkCallbackCommand> observer;
    observer->SetClientData(&warnings);
    observer->SetCallback([](vtkObject*, unsigned long, void* data, void*) {
      ++*static_cast<int*>(data);
      // Reenter to verify notification does not hold the logger mutex.
      Log::Enabled();
    });
    const auto tag = vtkOutputWindow::GetInstance()->AddObserver(vtkCommand::WarningEvent, observer);
    {
      LogRun run(LogChannel::Remesh, "unwritable");
      run.Write("second failure");
    }
    vtkOutputWindow::GetInstance()->RemoveObserver(tag);
    Check(warnings == 1, "file failure was not reported exactly once");
    Check(Read(blocked) == "unchanged", "file failure modified an unrelated file");

    Log::Configure({true, root});
    try
    {
      LogRun run(LogChannel::Clebsch, "exception check");
      LogScope scope(run, "exceptional stage");
      throw std::runtime_error("original exception");
    }
    catch (const std::runtime_error& error)
    {
      Check(std::string(error.what()) == "original exception", "logging replaced algorithm exception");
    }
    Check(Read(path).find("end (exception)") != std::string::npos, "exceptional run completion missing");
    Log::ResetConfiguration();
    // Only remove this test's explicitly resolved, uniquely named scratch directory.
    Check(fs::equivalent(fs::absolute(scratch).parent_path(), fs::temp_directory_path()) &&
      scratch.filename().string().find("vespa-log-tests-") == 0, "unsafe test cleanup path");
    fs::remove_all(scratch);
    std::cout << "PASS defaults, four files, Unicode paths, append/flush, run IDs, concurrent "
                 "writes, format, switches, legacy compatibility, failure and exception handling\n";
    return 0;
  }
  catch (const std::exception& error)
  {
    Log::ResetConfiguration();
    std::cerr << error.what() << '\n';
    return 1;
  }
}

#ifdef VESPA_LOG_STANDALONE
int main(int argc, char** argv) { return TestVespaLog(argc, argv); }
#endif
