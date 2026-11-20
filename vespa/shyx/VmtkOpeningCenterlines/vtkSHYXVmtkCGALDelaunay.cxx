#include "vtkSHYXVmtkCGALDelaunay.h"
#include "vtkSHYXVmtkTimingLog.h"

#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkUnstructuredGrid.h>

#include <stdexcept>

#ifdef VESPA_VMTK_CGAL_PARALLEL
#include "vtkSHYXVmtkCGALInsertion.h"
#include <CGAL/Delaunay_triangulation_3.h>
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Triangulation_vertex_base_with_info_3.h>

#include <tbb/info.h>
#include <tbb/task_arena.h>

#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <functional>
#include <iomanip>
#include <mutex>
#include <memory>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

namespace
{
const char* CGALStageName(shyx::CGALInsertionStage stage)
{
  using Stage = shyx::CGALInsertionStage;
  switch (stage)
  {
    case Stage::PointPreparation: return "point_preparation";
    case Stage::SpatialSort: return "spatial_sort";
    case Stage::SeedInsertion: return "seed_insertion";
    case Stage::ParallelInsertion: return "parallel_insertion";
    case Stage::SerialRecovery: return "serial_recovery";
    case Stage::VTKExport: return "vtk_export";
    case Stage::TriangulationCleanup: return "triangulation_cleanup";
    case Stage::Complete: return "complete";
  }
  return "unknown";
}

std::string CGALProgressMessage(const shyx::CGALInsertionProgress& progress,
  const char* event, std::chrono::steady_clock::time_point start,
  double milliseconds = -1, double unchangedSeconds = -1)
{
  const auto now = std::chrono::steady_clock::now();
  const auto total = progress.Total.load(std::memory_order_relaxed);
  const auto inserted = progress.Inserted.load(std::memory_order_relaxed);
  const auto deferred = progress.Deferred.load(std::memory_order_relaxed);
  const auto recovered = progress.Recovered.load(std::memory_order_relaxed);
  const auto stageStart = progress.StageStarted.load(std::memory_order_relaxed);
  std::ostringstream message;
  message << "[SHYX VMTK Opening Centerlines] CGAL event=" << event
    << "  phase=" << CGALStageName(progress.Stage.load(std::memory_order_relaxed))
    << std::fixed << std::setprecision(3)
    << "  elapsed_s=" << std::chrono::duration<double>(now - start).count();
  if (stageStart)
    message << "  phase_elapsed_s=" << (std::chrono::duration_cast<std::chrono::nanoseconds>(
      now.time_since_epoch()).count() - stageStart) / 1e9;
  if (milliseconds >= 0) message << "  duration_ms=" << milliseconds;
  message << "  prepared=" << progress.Prepared.load(std::memory_order_relaxed)
    << "  inserted=" << inserted << '/' << total
    << "  percent=" << (total ? 100.0 * inserted / total : 0.0)
    << "  batch=" << progress.Batch.load(std::memory_order_relaxed)
    << "  sorted_range=[" << progress.BatchBegin.load(std::memory_order_relaxed)
    << ',' << progress.BatchEnd.load(std::memory_order_relaxed) << ')'
    << "  parallel_processed=" << progress.ParallelProcessed.load(std::memory_order_relaxed)
    << "  lock_failures=" << progress.LockFailures.load(std::memory_order_relaxed)
    << "  early_lock_failures=" << progress.EarlyLockFailures.load(std::memory_order_relaxed)
    << "  zone_lock_failures=" << progress.ZoneLockFailures.load(std::memory_order_relaxed)
    << "  deferred=" << deferred << "  serial_recovered=" << recovered
    << "  serial_remaining=" << (deferred >= recovered ? deferred - recovered : 0)
    << "  current_serial_id=" << progress.CurrentSerialId.load(std::memory_order_relaxed)
    << "  exported_cells=" << progress.ExportedCells.load(std::memory_order_relaxed)
    << '/' << progress.TotalCells.load(std::memory_order_relaxed);
  if (unchangedSeconds >= 0)
    message << "  no_completed_point_change_for_s=" << unchangedSeconds;
  message << '\n';
  return message.str();
}

// File-only background logging: never call the Qt/VTK output window or inspect
// CGAL topology from a monitoring thread. Destruction stops and joins immediately.
class CGALHeartbeat
{
public:
  CGALHeartbeat(const shyx::CGALInsertionProgress& progress, SHYXVmtkTimingLog& log,
    std::chrono::steady_clock::time_point start)
    : Progress(progress), Log(log), Start(start), Exceptions(std::uncaught_exceptions())
  {
    if (!vespa::Log::Enabled(vespa::LogChannel::Centerlines)) return;
    this->Worker = std::thread([this]
    {
      std::unique_lock<std::mutex> lock(this->Mutex);
      auto lastInserted = this->Progress.Inserted.load(std::memory_order_relaxed);
      auto lastChange = this->Start;
      while (!this->Wake.wait_for(lock, std::chrono::seconds(5), [this] { return this->Stop; }))
      {
        lock.unlock();
        try
        {
          const auto inserted = this->Progress.Inserted.load(std::memory_order_relaxed);
          const auto now = std::chrono::steady_clock::now();
          if (inserted != lastInserted) { lastChange = now; lastInserted = inserted; }
          this->Log.Write(CGALProgressMessage(this->Progress, "heartbeat", this->Start,
            -1, std::chrono::duration<double>(now - lastChange).count()), false);
        }
        catch (...) {} // Diagnostic failures cannot cancel the computation.
        lock.lock();
      }
    });
  }
  ~CGALHeartbeat()
  {
    if (this->Worker.joinable())
    {
      { std::lock_guard<std::mutex> lock(this->Mutex); this->Stop = true; }
      this->Wake.notify_one();
      this->Worker.join();
    }
    if (std::uncaught_exceptions() > this->Exceptions)
      try { this->Log.Write(CGALProgressMessage(this->Progress, "aborted", this->Start), false); }
      catch (...) {}
  }
private:
  const shyx::CGALInsertionProgress& Progress;
  SHYXVmtkTimingLog& Log;
  std::chrono::steady_clock::time_point Start;
  int Exceptions;
  std::mutex Mutex;
  std::condition_variable Wake;
  bool Stop = false;
  std::thread Worker;
};
}
#endif

bool SHYXHasCGALParallelDelaunay()
{
#ifdef VESPA_VMTK_CGAL_PARALLEL
  return true;
#else
  return false;
#endif
}

vtkSmartPointer<vtkUnstructuredGrid> SHYXBuildCGALParallelDelaunay(vtkPolyData* surface,
  std::vector<vtkIdType>& pointRepresentatives, SHYXVmtkTimingLog& timingLog)
{
#ifdef VESPA_VMTK_CGAL_PARALLEL
  using Clock = std::chrono::steady_clock;
  using Kernel = CGAL::Exact_predicates_inexact_constructions_kernel;
  using Vertex = CGAL::Triangulation_vertex_base_with_info_3<vtkIdType, Kernel>;
  using Cell = CGAL::Delaunay_triangulation_cell_base_3<Kernel>;
  using Tds = CGAL::Triangulation_data_structure_3<Vertex, Cell, CGAL::Parallel_tag>;
  using Locks = CGAL::Spatial_lock_grid_3<CGAL::Tag_non_blocking>;
  using Triangulation = CGAL::Delaunay_triangulation_3<Kernel, Tds, CGAL::Default, Locks>;

  struct PointHash
  {
    size_t operator()(const std::array<double, 3>& point) const
    {
      size_t seed = 0;
      for (double value : point)
        seed ^= std::hash<double>{}(value) + 0x9e3779b9U + (seed << 6) + (seed >> 2);
      return seed;
    }
  };

  const auto prepareStart = Clock::now();
  const vtkIdType numberOfPoints = surface->GetNumberOfPoints();
  shyx::CGALInsertionProgress diagnostic;
  diagnostic.Total.store(numberOfPoints, std::memory_order_relaxed);
  diagnostic.OnEvent = [&](const char* event, double milliseconds)
  { timingLog.Write(CGALProgressMessage(diagnostic, event, prepareStart, milliseconds)); };
  diagnostic.Begin(shyx::CGALInsertionStage::PointPreparation, "point_preparation_begin");
  CGALHeartbeat heartbeat(diagnostic, timingLog, prepareStart);
  std::vector<std::pair<Kernel::Point_3, vtkIdType>> points;
  points.reserve(numberOfPoints);
  pointRepresentatives.resize(numberOfPoints);
  {
    // Resolve duplicate IDs before parallel insertion: otherwise the winning info
    // for coincident points depends on scheduling and may lose a surface seed.
    std::unordered_map<std::array<double, 3>, vtkIdType, PointHash> representatives;
    representatives.reserve(numberOfPoints);
    for (vtkIdType id = 0; id < numberOfPoints; ++id)
    {
      std::array<double, 3> point;
      surface->GetPoint(id, point.data());
      for (double value : point)
        if (!std::isfinite(value))
          throw std::runtime_error("CGAL Delaunay requires finite surface point coordinates.");
      const auto entry = representatives.emplace(point, id);
      pointRepresentatives[id] = entry.first->second;
      if (entry.second)
        points.emplace_back(Kernel::Point_3(point[0], point[1], point[2]), id);
      if ((id + 1) % 4096 == 0)
        diagnostic.Prepared.store(id + 1, std::memory_order_relaxed);
    }
  }
  diagnostic.Prepared.store(numberOfPoints, std::memory_order_relaxed);
  diagnostic.Total.store(points.size(), std::memory_order_relaxed);
  diagnostic.Event("point_preparation_end", std::chrono::duration<double, std::milli>(
    Clock::now() - prepareStart).count());
  timingLog.Timing("CGAL point preparation", std::chrono::duration<double, std::milli>(
    Clock::now() - prepareStart).count(), "  unique_points=" + std::to_string(points.size()) +
      "  exact_duplicates=" + std::to_string(numberOfPoints - points.size()));

  double bounds[6];
  surface->GetBounds(bounds);
  // A nonzero box is required by the spatial lock grid, even for planar input
  // that is subsequently rejected by the triangulation dimension check.
  for (int axis = 0; axis < 3; ++axis)
    if (bounds[2 * axis] == bounds[2 * axis + 1])
    {
      bounds[2 * axis] -= 1.0;
      bounds[2 * axis + 1] += 1.0;
    }
  Triangulation::Lock_data_structure locks(CGAL::Bbox_3(
    bounds[0], bounds[2], bounds[4], bounds[1], bounds[3], bounds[5]), 50);
  auto triangulationStorage = std::make_unique<Triangulation>(&locks);
  auto& triangulation = *triangulationStorage;
  {
    std::ostringstream message;
    message << "[SHYX VMTK Opening Centerlines] CGAL spatial lock grid: cells_per_axis=50"
      << "  cells=125000  bounds=[" << bounds[0] << ',' << bounds[1] << "; "
      << bounds[2] << ',' << bounds[3] << "; " << bounds[4] << ',' << bounds[5] << "]\n";
    timingLog.Write(message.str());
  }
  const auto insertStart = Clock::now();
  // Bound local concurrency without changing ParaView's global TBB settings.
  const int concurrency = (std::min)(8, tbb::info::default_concurrency());
  timingLog.Write("[SHYX VMTK Opening Centerlines] CGAL insertion begin: lock=non_blocking"
    "  max_attempts=64  batch_size=65536  arena_concurrency=" +
    std::to_string(concurrency) + "\n");
  tbb::task_arena arena(concurrency);
  auto lastProgress = insertStart;
  const auto stats = arena.execute([&]
  {
    return shyx::InsertCGALDelaunay(triangulation, points,
      [&](const shyx::CGALInsertionStats& progress)
      {
        const auto now = Clock::now();
        if (now - lastProgress >= std::chrono::seconds(1) || progress.Inserted == points.size())
        {
          timingLog.Write("[SHYX VMTK Opening Centerlines] CGAL insertion progress: " +
            std::to_string(progress.Inserted) + "/" + std::to_string(points.size()) +
            "  lock_failures=" + std::to_string(progress.LockFailures) +
            "  serial_deferred=" + std::to_string(progress.Deferred) + "\n");
          lastProgress = now;
        }
      }, 64, 65536, &diagnostic);
  });
  timingLog.Timing("CGAL parallel insertion", std::chrono::duration<double, std::milli>(
    Clock::now() - insertStart).count(), "  tbb_max_concurrency=" +
      std::to_string(tbb::info::default_concurrency()) + "  arena_concurrency=" +
      std::to_string(concurrency) + "  lock_failures=" + std::to_string(stats.LockFailures) +
      "  serial_deferred=" + std::to_string(stats.Deferred));
  if (triangulation.dimension() != 3)
    throw std::runtime_error("CGAL Delaunay requires a three-dimensional surface point set.");
  if (triangulation.number_of_vertices() != points.size())
    throw std::runtime_error("CGAL Delaunay did not retain all unique surface points.");

  const auto exportStart = Clock::now();
  diagnostic.Begin(shyx::CGALInsertionStage::VTKExport, "vtk_export_begin");
  auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
  // No Steiner/bounding points and no renumbering: normals, caps and seeds retain
  // their surface IDs. CGAL finite cells have positive tetrahedron orientation.
  grid->SetPoints(surface->GetPoints());
  auto cells = vtkSmartPointer<vtkCellArray>::New();
  const auto numberOfCells = static_cast<vtkIdType>(triangulation.number_of_finite_cells());
  diagnostic.TotalCells.store(numberOfCells, std::memory_order_relaxed);
  cells->AllocateExact(numberOfCells, 4 * numberOfCells);
  vtkIdType exportedCells = 0;
  for (auto cell = triangulation.finite_cells_begin();
       cell != triangulation.finite_cells_end(); ++cell)
  {
    vtkIdType ids[4];
    for (int corner = 0; corner < 4; ++corner)
      ids[corner] = cell->vertex(corner)->info();
    cells->InsertNextCell(4, ids);
    if (++exportedCells % 4096 == 0)
      diagnostic.ExportedCells.store(exportedCells, std::memory_order_relaxed);
  }
  diagnostic.ExportedCells.store(exportedCells, std::memory_order_relaxed);
  grid->SetCells(VTK_TETRA, cells);
  timingLog.Timing("CGAL VTK export", std::chrono::duration<double, std::milli>(
    Clock::now() - exportStart).count());
  diagnostic.Event("vtk_export_end", std::chrono::duration<double, std::milli>(
    Clock::now() - exportStart).count());
  diagnostic.Begin(shyx::CGALInsertionStage::TriangulationCleanup, "triangulation_cleanup_begin");
  const auto cleanupStart = Clock::now();
  triangulationStorage.reset();
  diagnostic.Event("triangulation_cleanup_end", std::chrono::duration<double, std::milli>(
    Clock::now() - cleanupStart).count());
  diagnostic.Begin(shyx::CGALInsertionStage::Complete, "complete");
  return grid;
#else
  (void)surface;
  (void)pointRepresentatives;
  (void)timingLog;
  throw std::runtime_error(
    "CGAL parallel Delaunay is unavailable; rebuild with CGAL and CGAL::TBB_support.");
#endif
}
