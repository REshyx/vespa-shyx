#include "vtkSHYXVmtkCGALInsertion.h"
#include <CGAL/Delaunay_triangulation_3.h>
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Triangulation_vertex_base_with_info_3.h>
#include <tbb/task_arena.h>

#include <array>
#include <iostream>
#include <random>
#include <set>

using Kernel = CGAL::Exact_predicates_inexact_constructions_kernel;
using Vertex = CGAL::Triangulation_vertex_base_with_info_3<std::size_t, Kernel>;
using Tds = CGAL::Triangulation_data_structure_3<Vertex,
  CGAL::Delaunay_triangulation_cell_base_3<Kernel>, CGAL::Parallel_tag>;
using Locks = CGAL::Spatial_lock_grid_3<CGAL::Tag_non_blocking>;
using Dt = CGAL::Delaunay_triangulation_3<Kernel, Tds, CGAL::Default, Locks>;
using PointInfo = std::pair<Kernel::Point_3, std::size_t>;

void Require(bool ok, const char* message)
{
  if (!ok) throw std::runtime_error(message);
}

std::set<std::array<std::size_t, 4>> Cells(const Dt& dt)
{
  std::set<std::array<std::size_t, 4>> cells;
  for (auto cell = dt.finite_cells_begin(); cell != dt.finite_cells_end(); ++cell)
  {
    std::array<std::size_t, 4> ids;
    for (int i = 0; i < 4; ++i) ids[i] = cell->vertex(i)->info();
    std::sort(ids.begin(), ids.end());
    Require(cells.insert(ids).second, "Duplicate tetrahedron");
  }
  return cells;
}

int main()
{
  try
  {
    std::vector<PointInfo> original;
    std::mt19937 generator(391);
    std::uniform_real_distribution<double> random(-1, 1);
    for (std::size_t i = 0; i < 3000; ++i)
      original.emplace_back(Kernel::Point_3(random(generator),
        random(generator) * 0.02, random(generator) * 0.02), i);
    Dt reference;
    for (const auto& point : original)
      reference.insert(point.first)->info() = point.second;
    const auto expected = Cells(reference);
    for (unsigned attempts : {0u, 8u, 8u, 8u})
    {
      // All points share ONE spatial lock. This deliberately exercises maximum
      // contention, including forced fallback, rather than hoping for a race.
      Locks locks(CGAL::Bbox_3(-1, -1, -1, 1, 1, 1), 1);
      Dt dt(&locks);
      auto points = original;
      std::size_t lastProgress = 0;
      shyx::CGALInsertionProgress observer;
      observer.Prepared.store(points.size());
      std::size_t parallelBatches = 0, recoveredBatches = 0;
      observer.OnEvent = [&](const char* event, double)
      {
        if (std::string(event) == "parallel_batch_end") ++parallelBatches;
        if (std::string(event) == "serial_recovery_end") ++recoveredBatches;
      };
      tbb::task_arena arena(32);
      const auto stats = arena.execute([&]
      {
        return shyx::InsertCGALDelaunay(dt, points,
          [&](const shyx::CGALInsertionStats& progress)
          {
            Require(progress.Inserted > lastProgress, "Insertion made no progress");
            lastProgress = progress.Inserted;
          }, attempts, 512, &observer);
      });
      Require(stats.Inserted == original.size(), "Insertion lost points");
      Require(observer.Inserted.load() == original.size(), "Live progress lost completed points");
      Require(observer.LockFailures.load() == stats.LockFailures, "Live conflict counter disagrees");
      Require(observer.EarlyLockFailures.load() + observer.ZoneLockFailures.load() ==
        stats.LockFailures, "Lock failure categories disagree");
      Require(observer.Deferred.load() == stats.Deferred &&
        observer.Recovered.load() == stats.Deferred, "Recovery progress disagrees");
      Require(observer.ParallelProcessed.load() == original.size() - 100,
        "Parallel progress includes serial recovery twice");
      Require(observer.Stage.load() == shyx::CGALInsertionStage::Complete &&
        observer.CurrentSerialId.load() == -1, "Progress did not finish cleanly");
      Require(parallelBatches == 6 && recoveredBatches == 6, "Missing batch phase diagnostics");
      if (attempts == 0)
        Require(stats.Deferred == original.size() - 100, "Forced fallback was not exercised");
      Require(locks.check_if_all_cells_are_unlocked(), "Spatial lock leaked");
      Require(dt.number_of_vertices() == original.size(), "Missing vertices");
      Require(dt.is_valid(), "Invalid Delaunay triangulation after recovery");
      for (auto vertex = dt.finite_vertices_begin(); vertex != dt.finite_vertices_end(); ++vertex)
        Require(vertex->point() == original.at(vertex->info()).first, "Vertex info corrupted");
      Require(Cells(dt) == expected, "Recovered triangulation differs from sequential reference");
      std::cout << "attempts=" << attempts << " inserted=" << stats.Inserted
        << " lock_failures=" << stats.LockFailures << " deferred=" << stats.Deferred << '\n';
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
