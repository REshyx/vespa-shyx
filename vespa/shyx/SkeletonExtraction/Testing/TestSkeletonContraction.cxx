#include "vtkSHYXMeanCurvatureFlowSkeletonization.h"
#include "vtkCGALHelper.h"
#include "SkeletonTestMeshes.h"

#include <CGAL/Polygon_mesh_processing/connected_components.h>
#include <CGAL/Random.h>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
void Require(bool condition, const char* message)
{
  if (!condition)
    throw std::runtime_error(message);
}

// Capture exact compressed LHS structure/values and all three RHS vectors in
// every iteration. This detects differences hidden by float VTK output points.
using Snapshot = std::vector<unsigned char>;
std::vector<Snapshot>* ActiveTrace = nullptr;
void AppendBytes(Snapshot& snapshot, const void* data, std::size_t count)
{
  const auto* bytes = static_cast<const unsigned char*>(data);
  snapshot.insert(snapshot.end(), bytes, bytes + count);
}
class RecordingSolver : public CGAL::Eigen_solver_traits<
                          Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>>>
{
  using Base = CGAL::Eigen_solver_traits<Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>>>;
public:
  bool normal_equation_factor(const Matrix& matrix)
  {
    const auto& a = matrix.eigen_object();
    const Eigen::Index dims[] = { a.rows(), a.cols(), a.nonZeros() };
    Snapshot snapshot;
    AppendBytes(snapshot, dims, sizeof(dims));
    AppendBytes(snapshot, a.outerIndexPtr(), (a.outerSize() + 1) * sizeof(int));
    AppendBytes(snapshot, a.innerIndexPtr(), a.nonZeros() * sizeof(int));
    AppendBytes(snapshot, a.valuePtr(), a.nonZeros() * sizeof(double));
    ActiveTrace->push_back(std::move(snapshot));
    return Base::normal_equation_factor(matrix);
  }
  bool normal_equation_solver(const Vector& b, Vector& x)
  {
    Snapshot snapshot;
    AppendBytes(snapshot, b.data(), b.size() * sizeof(double));
    ActiveTrace->push_back(std::move(snapshot));
    return Base::normal_equation_solver(b, x);
  }
};

struct Result
{
  std::vector<Snapshot> Trace;
  std::vector<std::array<double, 3>> Points;
  std::vector<std::array<std::size_t, 2>> Edges;
  std::vector<std::vector<std::size_t>> Correspondence;
  bool Split = false;
  bool Collapsed = false;
  bool Fixed = false;
};

template<class Algorithm>
Result Run(const CGAL_Surface& surface, double length, bool medial, bool fixed)
{
  Result result;
  ActiveTrace = &result.Trace;
  CGAL::get_default_random() = CGAL::Random(1729);
  Algorithm algorithm(surface);
  algorithm.set_min_edge_length(length); // Same 0.001 * longest AABB side as filter.
  algorithm.set_is_medially_centered(medial);
  if (fixed)
  {
    const std::array<CGAL_Surface::Vertex_index, 1> verticesToFix = { *vertices(surface).first };
    algorithm.set_fixed_vertices(verticesToFix.begin(), verticesToFix.end());
  }
  const auto beforeVertices = num_vertices(algorithm.meso_skeleton());
  // The same original termination logic, with phase counts for coverage of IDs
  // allocated by splitting and holes left by collapses. No convergence changes.
  const double originalArea = CGAL::Polygon_mesh_processing::area(surface);
  double lastArea = 0;
  for (std::size_t iteration = 0; iteration < algorithm.max_iterations(); ++iteration)
  {
    algorithm.contract_geometry();
    const auto collapsed = algorithm.collapse_edges();
    const auto split = algorithm.split_faces();
    const auto newlyFixed = algorithm.detect_degeneracies();
    result.Collapsed |= collapsed > 0;
    result.Split |= split > 0;
    result.Fixed |= newlyFixed > 0;
    const double area = CGAL::Polygon_mesh_processing::area(algorithm.meso_skeleton());
    if (std::abs(lastArea - area) / originalArea < algorithm.area_variation_factor())
      break;
    lastArea = area;
  }
  typename Algorithm::Skeleton skeleton;
  algorithm.convert_to_skeleton(skeleton);
  for (auto v : CGAL::make_range(vertices(skeleton)))
  {
    const auto& point = skeleton[v].point;
    result.Points.push_back({ point.x(), point.y(), point.z() });
    std::vector<std::size_t> ids;
    for (auto original : skeleton[v].vertices)
      ids.push_back(original.idx());
    result.Correspondence.push_back(std::move(ids));
  }
  for (auto e : CGAL::make_range(edges(skeleton)))
    result.Edges.push_back({ source(e, skeleton), target(e, skeleton) });
  Require(beforeVertices > result.Points.size(), "mesh did not contract");
  return result;
}

void Compare(const char* name, vtkPolyData* input, bool medial, bool fixed)
{
  vtkCGALHelper::Vespa_surface mesh;
  Require(vtkCGALHelper::toCGAL(input, &mesh), "invalid generated mesh");
  Require(CGAL::is_closed(mesh.surface) && CGAL::is_triangle_mesh(mesh.surface), "mesh must be closed triangles");
  double bounds[6];
  input->GetBounds(bounds);
  const double length = 0.001 * std::max({ bounds[1] - bounds[0], bounds[3] - bounds[2], bounds[5] - bounds[4] });
  using Baseline = CGAL::Mean_curvature_flow_skeletonization<CGAL_Surface,
    CGAL::Default, CGAL::Default, RecordingSolver>;
  using Optimized = CGAL::SHYXMeanCurvatureFlowSkeletonization<CGAL_Surface,
    CGAL::Default, CGAL::Default, RecordingSolver>;
  const auto before = Run<Baseline>(mesh.surface, length, medial, fixed);
  const auto after = Run<Optimized>(mesh.surface, length, medial, fixed);
  Require(!before.Trace.empty() && before.Trace.size() % 4 == 0, "missing iteration trace");
  Require(before.Trace == after.Trace, "LHS/RHS iteration traces differ");
  Require(before.Points == after.Points, "double skeleton coordinates differ");
  Require(before.Edges == after.Edges, "skeleton connectivity differs");
  Require(before.Correspondence == after.Correspondence, "input vertex correspondence differs");
  Require(before.Collapsed && before.Split, "fixture must exercise both collapse and split");
  std::cout << name << " medial=" << medial << " fixed=" << fixed
            << " iterations=" << before.Trace.size() / 4
            << " points=" << before.Points.size() << " edges=" << before.Edges.size()
            << " split=" << before.Split << " collapse=" << before.Collapsed
            << " degeneracy_fixed=" << before.Fixed << " exact=1\n";
}
}

int TestSkeletonContraction(int, char**)
{
  try
  {
#if CGAL_VERSION_NR != 1060111000
    throw std::runtime_error("exact adapter regression requires CGAL 6.1.1");
#endif
    Compare("tube", SkeletonTube(28, 20, false), true, false);
    Compare("bent", SkeletonTube(36, 24, true), true, false);
    Compare("branch", SkeletonBranch(34), true, false);
    Compare("medial_off", SkeletonTube(28, 20, true), false, false);
    Compare("fixed_vertex", SkeletonTube(28, 20, true), true, true);
    return EXIT_SUCCESS;
  }
  catch (const std::exception& e)
  {
    std::cerr << "Skeleton regression failed: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
#ifdef VESPA_SKELETON_STANDALONE
int main(int argc, char** argv) { return TestSkeletonContraction(argc, argv); }
#endif
