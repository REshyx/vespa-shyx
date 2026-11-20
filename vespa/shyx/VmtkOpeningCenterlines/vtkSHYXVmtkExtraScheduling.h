#ifndef vtkSHYXVmtkExtraScheduling_h
#define vtkSHYXVmtkExtraScheduling_h

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace shyx
{
struct VmtkExtraSchedule
{
  std::uint64_t BytesPerSolve = 1;
  std::uint64_t BudgetBytes = 0;
  std::size_t Workers = 0;
};

// Keep half of currently available memory for the rest of the application and
// simultaneous allocations. Unknown memory retains the previous 512 MiB budget.
inline VmtkExtraSchedule ScheduleVmtkExtras(std::uint64_t points,
  std::size_t jobs, std::size_t threads, std::optional<std::uint64_t> availableBytes)
{
  constexpr auto maximum = (std::numeric_limits<std::uint64_t>::max)();
  VmtkExtraSchedule result;
  result.BytesPerSolve = points > maximum / 40 ? maximum : (std::max)(std::uint64_t(1), points * 40);
  result.BudgetBytes = availableBytes ? *availableBytes / 2 : 512ULL * 1024 * 1024;
  const auto memoryWorkers = (std::max)(std::uint64_t(1), result.BudgetBytes / result.BytesPerSolve);
  result.Workers = static_cast<std::size_t>((std::min)({
    static_cast<std::uint64_t>(jobs), std::uint64_t(4),
    static_cast<std::uint64_t>((std::max)(std::size_t(1), threads)), memoryWorkers }));
  return result;
}
}
#endif
