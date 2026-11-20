#include "vtkSHYXRemeshTimingLog.h"
#ifdef VESPA_TEST_CENTERLINE_LOG
#include "vtkSHYXVmtkTimingLog.h"
#endif

#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <thread>

using namespace vespa_shyx_air_remesh_internals;
namespace fs = std::filesystem;
namespace
{
void Check(bool value, const char* message)
{
  if (!value) throw std::runtime_error(message);
}
std::string Read(const fs::path& path)
{
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
}

int TestRemeshTimingLog(int, char**)
{
  try
  {
    const auto root = fs::temp_directory_path() / ("vespa-log-adapters-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    vespa::Log::Configure({true, root});
    {
      RemeshPhaseTimer total("Adaptive total");
      Check(vespa::LogContext::Current(vespa::LogChannel::Remesh) == CurrentRemeshLogRun(),
        "lower-level helpers cannot see the Apply run");
      { RemeshPhaseTimer phase("input conversion"); }
      { RemeshPhaseTimer phase("ICC sizing"); }
      std::thread preview([] {
        RemeshPhaseTimer total("Adaptive histogram preview");
        { RemeshPhaseTimer phase("preview sizing"); }
      });
      preview.join();
    }
    const auto path = RemeshTimingLogPath();
    const auto text = Read(path);
    Check(text.find("input conversion") != std::string::npos &&
      text.find("preview sizing") != std::string::npos, "phase logs missing");
    const std::regex runExpression("run=([0-9]+)");
    std::istringstream lines(text);
    std::string line, foregroundId, previewId;
    while (std::getline(lines, line))
    {
      std::smatch match;
      Check(std::regex_search(line, match, runExpression), "run ID missing");
      auto& expected = line.find("context=\"Adaptive histogram preview\"") != std::string::npos
        ? previewId : foregroundId;
      if (expected.empty()) expected = match[1].str();
      Check(expected == match[1].str(), "nested phases did not inherit run ID");
    }
    Check(!foregroundId.empty() && !previewId.empty() && foregroundId != previewId,
      "preview and filter share the same run ID");
    Check(CurrentRemeshLogRun() == nullptr, "run context leaked after normal completion");
    Check(vespa::LogContext::Current(vespa::LogChannel::Remesh) == nullptr,
      "helper context leaked after normal completion");
    try
    {
      RemeshPhaseTimer timer("exceptional phase");
      throw std::runtime_error("original error");
    }
    catch (const std::runtime_error& error)
    {
      Check(std::string(error.what()) == "original error", "logger replaced original exception");
    }
    Check(CurrentRemeshLogRun() == nullptr, "run context leaked after exception");
    Check(vespa::LogContext::Current(vespa::LogChannel::Remesh) == nullptr,
      "helper context leaked after exception");
    Check(Read(path).find("exceptional phase") != std::string::npos, "exceptional phase missing");
#ifdef VESPA_TEST_CENTERLINE_LOG
    {
      SHYXVmtkTimingLog centerlines;
      std::thread extra([&] {
        centerlines.Timing("Fast Marching", 12.5, "vertices=42", false, "Extra_1/inlet_A");
      });
      extra.join();
      centerlines.Write("tree complete", false);
    }
    const auto centerlineText = Read(vespa::Log::FilePath(vespa::LogChannel::Centerlines));
    Check(centerlineText.find("duration_ms=12.500") != std::string::npos &&
      centerlineText.find("Extra_1/inlet_A") != std::string::npos,
      "centerline adapter lost worker context or milliseconds");
#endif
    vespa::Log::Configure({false, root / "disabled"});
    { RemeshPhaseTimer timer("disabled phase"); }
#ifdef VESPA_TEST_CENTERLINE_LOG
    { SHYXVmtkTimingLog disabled; disabled.Write("display only", false); }
#endif
    Check(!fs::exists(root / "disabled"), "disabled adapters created files");
    vespa::Log::ResetConfiguration();
    Check(fs::equivalent(fs::absolute(root).parent_path(), fs::temp_directory_path()) &&
      root.filename().string().find("vespa-log-adapters-") == 0, "unsafe test cleanup path");
    fs::remove_all(root);
    std::cout << "PASS remesh nested runs, background preview, exception cleanup and log adapters\n";
    return 0;
  }
  catch (const std::exception& error)
  {
    vespa::Log::ResetConfiguration();
    std::cerr << error.what() << '\n';
    return 1;
  }
}
#ifdef VESPA_REMESH_STANDALONE
int main(int argc, char** argv) { return TestRemeshTimingLog(argc, argv); }
#endif
