#include "vtkSHYXVmtkExtraScheduling.h"
#include <iostream>
#include <stdexcept>

int main()
{
  try
  {
    constexpr std::uint64_t MiB = 1024 * 1024, GiB = 1024 * MiB;
    const auto large = shyx::ScheduleVmtkExtras(11439872, 2, 32, 12 * GiB);
    if (large.Workers != 2) throw std::runtime_error("Large mesh extras did not run concurrently");
    const auto low = shyx::ScheduleVmtkExtras(11439872, 2, 32, GiB);
    if (low.Workers != 1) throw std::runtime_error("Low available RAM was ignored");
    const auto unknown = shyx::ScheduleVmtkExtras(11439872, 2, 32, std::nullopt);
    if (unknown.Workers != 1 || unknown.BudgetBytes != 512 * MiB)
      throw std::runtime_error("Unknown memory did not retain the conservative fallback");
    if (shyx::ScheduleVmtkExtras(1000, 20, 32, 12 * GiB).Workers != 4 ||
      shyx::ScheduleVmtkExtras(1000, 20, 1, 12 * GiB).Workers != 1 ||
      shyx::ScheduleVmtkExtras(1000, 0, 32, 12 * GiB).Workers != 0)
      throw std::runtime_error("CPU, job count or maximum concurrency bound was ignored");
    const auto overflow = shyx::ScheduleVmtkExtras(
      (std::numeric_limits<std::uint64_t>::max)(), 2, 32, 12 * GiB);
    if (overflow.Workers != 1 || overflow.BytesPerSolve !=
      (std::numeric_limits<std::uint64_t>::max)())
      throw std::runtime_error("Working memory estimate overflowed");
    if (shyx::ScheduleVmtkExtras(1000, 2, 0, 0).Workers != 1)
      throw std::runtime_error("Serial fallback failed under zero resources");
    std::cout << "PASS available RAM, low/unknown memory, CPU/job bounds and overflow\n";
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
