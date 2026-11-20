#ifndef vtkSHYXVmtkCGALInsertion_h
#define vtkSHYXVmtkCGALInsertion_h

// Private insertion driver. CGAL's range insert retries lock conflicts forever.
// Use a non-blocking Lock_data_structure with this driver: each attempt releases
// every acquired lock, and deferred points are inserted only after workers join.
#include <CGAL/Spatial_sort_traits_adapter_3.h>
#include <CGAL/property_map.h>
#include <CGAL/spatial_sort.h>
#include <tbb/blocked_range.h>
#include <tbb/enumerable_thread_specific.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace shyx
{
enum class CGALInsertionStage
{
  PointPreparation, SpatialSort, SeedInsertion, ParallelInsertion, SerialRecovery,
  VTKExport, TriangulationCleanup, Complete
};

// Workers update counters only; logging callbacks run at joined stage boundaries.
// A file-only heartbeat may read these atomics without accessing CGAL containers.
struct CGALInsertionProgress
{
  using Clock = std::chrono::steady_clock;
  std::atomic<CGALInsertionStage> Stage{CGALInsertionStage::PointPreparation};
  std::atomic<std::size_t> Total{0}, Prepared{0}, Inserted{0}, ParallelProcessed{0};
  std::atomic<std::size_t> LockFailures{0}, Deferred{0}, Recovered{0};
  std::atomic<std::size_t> EarlyLockFailures{0}, ZoneLockFailures{0};
  std::atomic<std::size_t> ExportedCells{0}, TotalCells{0};
  std::atomic<std::size_t> Batch{0}, BatchBegin{0}, BatchEnd{0};
  std::atomic<std::int64_t> CurrentSerialId{-1};
  std::atomic<std::int64_t> StageStarted{0};
  std::function<void(const char*, double)> OnEvent;

  void Begin(CGALInsertionStage stage, const char* event)
  {
    this->StageStarted.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
      Clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
    this->Stage.store(stage, std::memory_order_relaxed);
    this->Event(event);
  }
  void Event(const char* event, double milliseconds = -1)
  {
    if (this->OnEvent) this->OnEvent(event, milliseconds);
  }
};

struct CGALInsertionStats
{
  std::size_t Inserted = 0;
  std::size_t LockFailures = 0;
  std::size_t Deferred = 0;
};

template <typename Triangulation, typename PointInfo, typename Progress>
CGALInsertionStats InsertCGALDelaunay(Triangulation& triangulation,
  std::vector<PointInfo>& points, Progress progress,
  unsigned int maxAttempts = 64, std::size_t batchSize = 65536,
  CGALInsertionProgress* observer = nullptr)
{
  if (batchSize == 0)
    throw std::invalid_argument("CGAL insertion batch size must be positive.");
  using Traits = CGAL::Spatial_sort_traits_adapter_3<typename Triangulation::Geom_traits,
    CGAL::First_of_pair_property_map<PointInfo>>;
  using Clock = std::chrono::steady_clock;
  auto elapsed = [](Clock::time_point start)
  { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
  if (observer)
  {
    observer->Total.store(points.size(), std::memory_order_relaxed);
    observer->Begin(CGALInsertionStage::SpatialSort, "spatial_sort_begin");
  }
  const auto sortStart = Clock::now();
  CGAL::spatial_sort<typename Triangulation::Concurrency_tag>(
    points.begin(), points.end(), Traits());
  if (observer)
  {
    observer->Event("spatial_sort_end", elapsed(sortStart));
    observer->Begin(CGALInsertionStage::SeedInsertion, "seed_insertion_begin");
  }

  CGALInsertionStats stats;
  const auto seedStart = Clock::now();
  typename Triangulation::Vertex_handle hint;
  const auto seedCount = (std::min)(points.size(), std::size_t(100));
  while (stats.Inserted < seedCount ||
    (triangulation.dimension() < 3 && stats.Inserted < points.size()))
  {
    const auto& point = points[stats.Inserted++];
    if (observer) observer->CurrentSerialId.store(
      static_cast<std::int64_t>(point.second), std::memory_order_relaxed);
    hint = triangulation.insert(point.first, hint);
    hint->info() = point.second;
    if (observer) observer->Inserted.store(stats.Inserted, std::memory_order_relaxed);
  }
  if (observer)
  {
    observer->CurrentSerialId.store(-1, std::memory_order_relaxed);
    observer->Event("seed_insertion_end", elapsed(seedStart));
  }
  if (triangulation.dimension() < 3)
    return stats; // The caller reports the dimensionality error.

  auto* locks = triangulation.get_lock_data_structure();
  tbb::enumerable_thread_specific<typename Triangulation::Vertex_handle> hints(hint);
  for (std::size_t begin = stats.Inserted; begin < points.size();)
  {
    const auto end = begin + (std::min)(batchSize, points.size() - begin);
    if (observer)
    {
      observer->Batch.fetch_add(1, std::memory_order_relaxed);
      observer->BatchBegin.store(begin, std::memory_order_relaxed);
      observer->BatchEnd.store(end, std::memory_order_relaxed);
      observer->Begin(CGALInsertionStage::ParallelInsertion, "parallel_batch_begin");
    }
    const auto parallelStart = Clock::now();
    std::vector<unsigned char> deferred(end - begin, 0);
    std::atomic<std::size_t> failures{0};
    tbb::parallel_for(tbb::blocked_range<std::size_t>(begin, end, 256),
      [&](const tbb::blocked_range<std::size_t>& range)
      {
        auto& localHint = hints.local();
        std::size_t localFailures = 0;
        for (auto i = range.begin(); i < range.end(); ++i)
        {
          bool inserted = false;
          unsigned int pointFailures = 0;
          unsigned int earlyFailures = 0, zoneFailures = 0;
          for (unsigned int attempt = 0; attempt < maxAttempts; ++attempt)
          {
            // Also release locks when a predicate/allocation throws. TBB joins
            // the remaining workers before propagating an exception to us.
            struct Unlock
            {
              Triangulation& Dt;
              ~Unlock() { this->Dt.unlock_all_elements(); }
            } unlock{triangulation};
            if (triangulation.try_lock_vertex(localHint) &&
              triangulation.try_lock_point(points[i].first))
            {
              bool couldLock = false;
              auto vertex = triangulation.insert(points[i].first, localHint, &couldLock);
              if (couldLock)
              {
                vertex->info() = points[i].second;
                localHint = vertex;
                inserted = true;
                break;
              }
              ++zoneFailures;
            }
            else ++earlyFailures;
            ++localFailures;
            ++pointFailures;
          }
          if (!inserted)
            deferred[i - begin] = 1;
          // Give other insertions a chance after releasing all spatial locks.
          if (!inserted)
            std::this_thread::yield();
          if (observer)
          {
            observer->LockFailures.fetch_add(pointFailures, std::memory_order_relaxed);
            observer->EarlyLockFailures.fetch_add(earlyFailures, std::memory_order_relaxed);
            observer->ZoneLockFailures.fetch_add(zoneFailures, std::memory_order_relaxed);
            if (inserted) observer->Inserted.fetch_add(1, std::memory_order_relaxed);
            else observer->Deferred.fetch_add(1, std::memory_order_relaxed);
            observer->ParallelProcessed.fetch_add(1, std::memory_order_relaxed);
          }
        }
        failures.fetch_add(localFailures, std::memory_order_relaxed);
      });
    stats.LockFailures += failures.load(std::memory_order_relaxed);
    if (!locks->check_if_all_cells_are_unlocked())
      throw std::runtime_error("CGAL insertion left a spatial lock held after workers joined.");
    if (observer)
    {
      observer->Event("parallel_batch_end", elapsed(parallelStart));
      observer->Begin(CGALInsertionStage::SerialRecovery, "serial_recovery_begin");
    }
    const auto recoveryStart = Clock::now();
    // No worker can access the triangulation now. A conflict cannot discard a
    // point or trigger another round of unbounded parallel retries.
    triangulation.set_lock_data_structure(nullptr);
    for (auto i = begin; i < end; ++i)
      if (deferred[i - begin])
      {
        if (observer) observer->CurrentSerialId.store(
          static_cast<std::int64_t>(points[i].second), std::memory_order_relaxed);
        hint = triangulation.insert(points[i].first, hint);
        hint->info() = points[i].second;
        ++stats.Deferred;
        if (observer)
        {
          observer->Recovered.fetch_add(1, std::memory_order_relaxed);
          observer->Inserted.fetch_add(1, std::memory_order_relaxed);
        }
      }
    triangulation.set_lock_data_structure(locks);
    if (observer)
    {
      observer->CurrentSerialId.store(-1, std::memory_order_relaxed);
      observer->Event("serial_recovery_end", elapsed(recoveryStart));
    }
    stats.Inserted = end;
    progress(stats);
    begin = end;
  }
  if (observer) observer->Begin(CGALInsertionStage::Complete, "insertion_complete");
  return stats;
}
}
#endif
