#ifndef vtkSHYXRemeshExecution_h
#define vtkSHYXRemeshExecution_h

#include <vtkSMPTools.h>
#include <vtkCellArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include "vtkSHYXRemeshTimingLog.h"
#include "vtkSHYXTimedIsotropicRemeshing.h"

#include <utility>
#include <vector>
#include <CGAL/Polygon_mesh_processing/remesh.h>
#include <CGAL/Polygon_mesh_processing/compute_normal.h>

namespace vespa_shyx_air_remesh_internals
{
template <typename Mesh> bool WriteRemeshSurface(
  const Mesh& mesh, vtkPolyData* output, int pointDataType = VTK_FLOAT)
{
  vtkNew<vtkPoints> points;
  points->SetDataType(pointDataType);
  points->SetNumberOfPoints(static_cast<vtkIdType>(mesh.number_of_vertices()));
  std::vector<vtkIdType> pointIds(mesh.num_vertices(), -1);
  vtkIdType id = 0;
  for (auto v : mesh.vertices())
  {
    const auto& p = mesh.point(v);
    points->SetPoint(id, CGAL::to_double(p.x()), CGAL::to_double(p.y()), CGAL::to_double(p.z()));
    pointIds[v.idx()] = id++;
  }
  vtkNew<vtkCellArray> cells;
  cells->AllocateEstimate(static_cast<vtkIdType>(mesh.number_of_faces()), 3);
  std::vector<vtkIdType> corners;
  corners.reserve(3);
  for (auto f : mesh.faces())
  {
    corners.clear();
    for (auto h : CGAL::halfedges_around_face(mesh.halfedge(f), mesh))
      corners.push_back(pointIds[mesh.source(h).idx()]);
    cells->InsertNextCell(static_cast<vtkIdType>(corners.size()), corners.data());
  }
  output->Reset();
  output->SetPoints(points);
  output->SetPolys(cells);
  return true;
}

template <typename Faces, typename Sizing, typename Mesh, typename Parameters>
void RunIsotropicRemesh(const Faces& faces, Sizing& sizing, Mesh& mesh,
  const Parameters& parameters, bool project, const std::string& timingPrefix = {})
{
#if CGAL_VERSION_NR == 1060111000
  if (!timingPrefix.empty())
  {
    if (project)
      CGAL::Polygon_mesh_processing::vespa_timed_isotropic_remeshing(
        faces, sizing, mesh, parameters, timingPrefix);
    else
      CGAL::Polygon_mesh_processing::vespa_timed_isotropic_remeshing(faces, sizing, mesh,
        parameters.projection_functor([&mesh](auto v) { return mesh.point(v); }), timingPrefix);
    return;
  }
#endif
  if (project)
    CGAL::Polygon_mesh_processing::isotropic_remeshing(faces, sizing, mesh, parameters);
  else
    // CGAL 6.1 builds its projection trees even with do_project(false).
    // Providing an unused functor suppresses that construction entirely.
    CGAL::Polygon_mesh_processing::isotropic_remeshing(faces, sizing, mesh,
      parameters.projection_functor([&mesh](auto v) { return mesh.point(v); }));
}

// Use the host VTK backend, including its Sequential fallback. Do not introduce
// another thread pool into ParaView. Small jobs avoid scheduler overhead.
template <typename Function>
void RemeshFor(vtkIdType count, Function&& function, vtkIdType grain = 512)
{
#ifdef VESPA_USE_SMP
  if (count >= grain * 2)
  {
    vtkSMPTools::For(0, count, grain, std::forward<Function>(function));
    return;
  }
#endif
  function(0, count);
}

template <typename Mesh, typename NormalMap>
void ComputeRemeshVertexNormals(const Mesh& mesh, NormalMap normals)
{
  namespace pmp = CGAL::Polygon_mesh_processing;
  using Face = typename boost::graph_traits<Mesh>::face_descriptor;
  using Vertex = typename boost::graph_traits<Mesh>::vertex_descriptor;
  using Vector = typename CGAL::Kernel_traits<typename Mesh::Point>::Kernel::Vector_3;
  auto faceNormals = get(CGAL::dynamic_face_property_t<Vector>(), mesh);
  std::vector<Face> faceList;
  std::vector<Vertex> vertexList;
  for (auto f : mesh.faces())
    faceList.push_back(f);
  for (auto v : mesh.vertices())
    vertexList.push_back(v);
  RemeshFor(static_cast<vtkIdType>(faceList.size()), [&](vtkIdType begin, vtkIdType end) {
    for (vtkIdType i = begin; i < end; ++i)
      put(faceNormals, faceList[i], pmp::compute_face_normal(faceList[i], mesh));
  });
  RemeshFor(static_cast<vtkIdType>(vertexList.size()), [&](vtkIdType begin, vtkIdType end) {
    for (vtkIdType i = begin; i < end; ++i)
      put(normals, vertexList[i], pmp::compute_vertex_normal(vertexList[i], mesh,
        CGAL::parameters::face_normal_map(faceNormals)));
  });
}

}
#endif
