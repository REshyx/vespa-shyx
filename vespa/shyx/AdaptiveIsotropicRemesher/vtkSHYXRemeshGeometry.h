// Copyright (c) 2015-2023 GeometryFactory (France). All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later OR LicenseRef-Commercial
// Derived from CGAL 6.1.1 tangential_relaxation.h (Jane Tournois, Ivan Paden).
// https://github.com/CGAL/cgal/blob/v6.1.1/Polygon_mesh_processing/include/CGAL/Polygon_mesh_processing/tangential_relaxation.h
// Retains neighbor summation order and serial inversion checks. Only read-only
// normals/target computations and independent surface projections use VTK SMP.
#ifndef vtkSHYXRemeshGeometry_h
#define vtkSHYXRemeshGeometry_h
#include "vtkSHYXRemeshTimingLog.h"
#include <vtkSMPTools.h>
#include <CGAL/Polygon_mesh_processing/tangential_relaxation.h>
#include <CGAL/AABB_tree.h>
#include <CGAL/AABB_traits_3.h>
#include <CGAL/AABB_triangle_primitive_3.h>
#include <CGAL/version.h>
#include <map>
#include <memory>
#include <vector>
#include <cstdlib>
#include <array>
#include <stdexcept>

namespace vespa_shyx_air_remesh_internals
{
template <typename Function>
void RemeshGeometryFor(std::size_t count, Function&& function)
{
#ifdef VESPA_USE_SMP
  if (count >= 1024)
  {
    vtkSMPTools::For(0, static_cast<vtkIdType>(count), 512,
      [&](vtkIdType begin, vtkIdType end) { function(static_cast<std::size_t>(begin), static_cast<std::size_t>(end)); });
    return;
  }
#endif
  function(0, count);
}
inline bool ReferenceRemeshGeometry()
{
  const char* value = std::getenv("VESPA_REMESH_REFERENCE");
  return value && std::string(value) == "1";
}
inline bool ReferenceRemeshMoves()
{
  const char* value = std::getenv("VESPA_REMESH_REFERENCE_MOVES");
  return value && std::string(value) == "1";
}
}

#if CGAL_VERSION_NR == 1060111000
namespace CGAL { namespace Polygon_mesh_processing {
template <typename VertexRange,
          class TriangleMesh,
          typename CGAL_NP_TEMPLATE_PARAMETERS>
void vespa_parallel_tangential_relaxation(const VertexRange& vertices,
                           TriangleMesh& tm,
                           const CGAL_NP_CLASS& np, const std::string& timingPrefix)
{
  typedef typename boost::graph_traits<TriangleMesh>::vertex_descriptor vertex_descriptor;
  typedef typename boost::graph_traits<TriangleMesh>::halfedge_descriptor halfedge_descriptor;
  typedef typename boost::graph_traits<TriangleMesh>::edge_descriptor edge_descriptor;

  using parameters::get_parameter;
  using parameters::choose_parameter;
  using parameters::is_default_parameter;

  typedef typename GetGeomTraits<TriangleMesh, CGAL_NP_CLASS>::type GT;
  GT gt = choose_parameter(get_parameter(np, internal_np::geom_traits), GT());

  typedef typename GetVertexPointMap<TriangleMesh, CGAL_NP_CLASS>::type VPMap;
  VPMap vpm = choose_parameter(get_parameter(np, internal_np::vertex_point),
                               get_property_map(vertex_point, tm));

  typedef Static_boolean_property_map<edge_descriptor, false> Default_ECM;
  typedef typename internal_np::Lookup_named_param_def <
      internal_np::edge_is_constrained_t,
      CGAL_NP_CLASS,
      Static_boolean_property_map<edge_descriptor, false> // default (no constraint)
    > ::type ECM;
  ECM ecm = choose_parameter(get_parameter(np, internal_np::edge_is_constrained),
                             Default_ECM());

  typedef typename internal_np::Lookup_named_param_def <
      internal_np::vertex_is_constrained_t,
      CGAL_NP_CLASS,
      Static_boolean_property_map<vertex_descriptor, false> // default (no constraint)
    > ::type VCM;
  VCM vcm = choose_parameter(get_parameter(np, internal_np::vertex_is_constrained),
                             Static_boolean_property_map<vertex_descriptor, false>());

  typedef typename internal_np::Lookup_named_param_def <
      internal_np::sizing_function_t,
      CGAL_NP_CLASS,
      Uniform_sizing_field<TriangleMesh, VPMap>
    > ::type SizingFunction;
  SizingFunction sizing = choose_parameter(get_parameter(np, internal_np::sizing_function),
                                           Uniform_sizing_field<TriangleMesh, VPMap>(-1, vpm));

  const bool relax_constraints = choose_parameter(get_parameter(np, internal_np::relax_constraints), false);
  const unsigned int nb_iterations = choose_parameter(get_parameter(np, internal_np::number_of_iterations), 1);

  typedef typename GT::Vector_3 Vector_3;
  typedef typename GT::Point_3 Point_3;

  typedef typename boost::graph_traits<TriangleMesh>::face_descriptor face_descriptor;
  std::vector<vertex_descriptor> vertex_list(std::begin(vertices), std::end(vertices));
  std::vector<face_descriptor> face_list;
  for (auto f : faces(tm)) face_list.push_back(f);
  auto face_normals = get(CGAL::dynamic_face_property_t<Vector_3>(), tm);
  auto vnormals = get(CGAL::dynamic_vertex_property_t<Vector_3>(), tm);

  auto check_normals_reference = [&](vertex_descriptor v)
  {
    bool first_run = true;
    Vector_3 prev = NULL_VECTOR, first = NULL_VECTOR;
    halfedge_descriptor first_h = boost::graph_traits<TriangleMesh>::null_halfedge();
    for (halfedge_descriptor hd : CGAL::halfedges_around_target(v, tm))
    {
      if (is_border(hd, tm)) continue;

      Vector_3 n = compute_face_normal(face(hd, tm), tm, np);
      if (n == CGAL::NULL_VECTOR) //for degenerate faces
        continue;

      if (first_run)
      {
        first_run = false;
        first = n;
        first_h = hd;
      }
      else
      {
        if (!get(ecm, edge(hd, tm)))
          if (to_double(n * prev) <= 0)
            return false;
      }
      prev = n;
    }

    if (first_run)
      return true; //vertex incident only to degenerate faces

    if (!get(ecm, edge(first_h, tm)))
      if (to_double(first * prev) <= 0)
        return false;

    return true;
  };

  const bool optimize_moves = !vespa_shyx_air_remesh_internals::ReferenceRemeshMoves();
  std::vector<std::size_t> fan_offsets;
  std::vector<std::array<vertex_descriptor, 3>> fan_triangles;
  std::vector<unsigned char> fan_constraints;
  if (optimize_moves && nb_iterations != 0)
  {
    vespa_shyx_air_remesh_internals::RemeshPhaseTimer phase(timingPrefix + " / move stencil preparation");
    // Topology and the remesher's edge-status constraints stay fixed throughout
    // relaxation. Keep the original incident-face order and each face's own
    // anchor; even cyclically rotating a triangle can change floating-point bits.
    fan_offsets.resize(vertex_list.size() + 1, 0);
    vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i)
      {
        std::size_t count = 0;
        if (CGAL::internal::is_isolated(vertex_list[i], tm)) continue;
        for (auto h : CGAL::halfedges_around_target(vertex_list[i], tm))
          if (!is_border(h, tm)) ++count;
        fan_offsets[i + 1] = count;
      }
    });
    for (std::size_t i = 1; i < fan_offsets.size(); ++i)
      fan_offsets[i] += fan_offsets[i - 1];
    fan_triangles.resize(fan_offsets.back());
    fan_constraints.resize(fan_offsets.back());
    vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i)
      {
        auto offset = fan_offsets[i];
        if (fan_offsets[i + 1] == offset) continue;
        for (auto h : CGAL::halfedges_around_target(vertex_list[i], tm))
        {
          if (is_border(h, tm)) continue;
          const auto anchor = halfedge(face(h, tm), tm);
          CGAL_assertion(next(next(next(anchor, tm), tm), tm) == anchor);
          fan_triangles[offset] = { source(anchor, tm), target(anchor, tm), target(next(anchor, tm), tm) };
          fan_constraints[offset] = get(ecm, edge(h, tm));
          ++offset;
        }
      }
    });
  }
  auto check_normals_stencil = [&](std::size_t index)
  {
    bool first_run = true;
    Vector_3 prev = NULL_VECTOR, first = NULL_VECTOR;
    bool first_constrained = false;
    for (auto i = fan_offsets[index]; i < fan_offsets[index + 1]; ++i)
    {
      const auto& triangle = fan_triangles[i];
      // Same triangle_normal, zero-vector addition, normalization and dot-product
      // expressions as compute_face_normal. Positions are always read live after
      // the current tentative move, including all earlier serial commits.
      Vector_3 n = gt.construct_sum_of_vectors_3_object()(
        gt.construct_vector_3_object()(CGAL::NULL_VECTOR),
        internal::triangle_normal(get(vpm, triangle[0]), get(vpm, triangle[1]), get(vpm, triangle[2]), gt));
      if (!gt.equal_3_object()(n, CGAL::NULL_VECTOR)) internal::normalize(n, gt);
      if (n == CGAL::NULL_VECTOR) continue;
      if (first_run)
      {
        first_run = false;
        first = n;
        first_constrained = fan_constraints[i] != 0;
      }
      else if (!fan_constraints[i] && to_double(n * prev) <= 0)
        return false;
      prev = n;
    }
    return first_run || first_constrained || !(to_double(first * prev) <= 0);
  };
  auto check_normals = [&](std::size_t index)
  {
    if (!optimize_moves) return check_normals_reference(vertex_list[index]);
    const bool result = check_normals_stencil(index);
#ifdef VESPA_REMESH_VALIDATE_MOVE_CHECKS
    if (result != check_normals_reference(vertex_list[index]))
      throw std::logic_error("relaxation stencil differs from original inversion check");
#endif
    return result;
  };

  typedef typename internal_np::Lookup_named_param_def <
      internal_np::allow_move_functor_t,
      CGAL_NP_CLASS,
      internal::Allow_all_moves// default
    > ::type Shall_move;
  Shall_move shall_move = choose_parameter(get_parameter(np, internal_np::allow_move_functor),
                                           internal::Allow_all_moves());

  for (unsigned int nit = 0; nit < nb_iterations; ++nit)
  {

    std::vector<Point_3> new_locations(vertex_list.size());
    std::vector<unsigned char> valid(vertex_list.size(), 0);
    auto gt_barycenter = gt.construct_barycenter_3_object();
    auto gt_project = gt.construct_projected_point_3_object();

    // at each vertex, compute vertex normal
    {
      vespa_shyx_air_remesh_internals::RemeshPhaseTimer phase(
        timingPrefix + " / normals " + std::to_string(nit + 1));
      vespa_shyx_air_remesh_internals::RemeshGeometryFor(face_list.size(), [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i)
          put(face_normals, face_list[i], compute_face_normal(face_list[i], tm, np));
      });
      vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i)
          put(vnormals, vertex_list[i], compute_vertex_normal(vertex_list[i], tm, np.face_normal_map(face_normals)));
      });
    }

    // at each vertex, compute barycenter of neighbors
    {
    vespa_shyx_air_remesh_internals::RemeshPhaseTimer phase(
      timingPrefix + " / targets " + std::to_string(nit + 1));
    vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
    for (std::size_t index = begin; index < end; ++index)
    {
      const vertex_descriptor v = vertex_list[index];
      auto store = [&](const Vector_3& normal, const Point_3& barycenter) {
        new_locations[index] = barycenter + (normal * Vector_3(barycenter, get(vpm, v))) * normal;
        valid[index] = 1;
      };
      if (get(vcm, v) || CGAL::internal::is_isolated(v, tm))
        continue;

      // collect hedges to detect if we have to handle boundary cases
      std::vector<halfedge_descriptor> interior_hedges, border_halfedges;
      for(halfedge_descriptor h : halfedges_around_target(v, tm))
      {
        if (is_border_edge(h, tm) || get(ecm, edge(h, tm)))
          border_halfedges.push_back(h);
        else
          interior_hedges.push_back(h);
      }

      if (border_halfedges.empty())
      {
        const Vector_3& vn = get(vnormals, v);
        Vector_3 move = CGAL::NULL_VECTOR;
        if constexpr (std::is_same_v<SizingFunction, Uniform_sizing_field<TriangleMesh, VPMap>>)
        {
          unsigned int star_size = 0;
          for(halfedge_descriptor h :interior_hedges)
          {
            move = move + Vector_3(get(vpm, v), get(vpm, source(h, tm)));
            ++star_size;
          }
          CGAL_assertion(star_size > 0); //isolated vertices have already been discarded
          move = (1. / static_cast<double>(star_size)) * move;
        }
        else
        {
          auto gt_centroid = gt.construct_centroid_3_object();
          auto gt_area = gt.compute_area_3_object();
          double weight = 0;
          for(halfedge_descriptor h :interior_hedges)
          {
            // calculate weight
            // need v, v1 and v2
            const vertex_descriptor v1 = target(next(h, tm), tm);
            const vertex_descriptor v2 = source(h, tm);

            const double tri_area = gt_area(get(vpm, v), get(vpm, v1), get(vpm, v2));
            const double face_weight = tri_area
                                       / (1. / 3. * (sizing.at(v, tm)
                                                   + sizing.at(v1, tm)
                                                   + sizing.at(v2, tm)));
            weight += face_weight;

            const Point_3 centroid = gt_centroid(get(vpm, v), get(vpm, v1), get(vpm, v2));
            move = move + Vector_3(get(vpm, v), centroid) * face_weight;
          }
          move = move / weight; //todo ip: what if weight ends up being close to 0?
        }
        store(vn, get(vpm, v) + move);
      }
      else
      {
        if (!relax_constraints) continue;
        Vector_3 vn(NULL_VECTOR);

        if (border_halfedges.size() == 2)// corners are constrained
        {
          vertex_descriptor ph0 = source(border_halfedges[0], tm);
          vertex_descriptor ph1 = source(border_halfedges[1], tm);
          double dot = to_double(Vector_3(get(vpm, v), get(vpm, ph0))
                                 * Vector_3(get(vpm, v), get(vpm, ph1)));
          // \todo shouldn't it be an input parameter?
          //check squared cosine is < 0.25 (~120 degrees)
          if (0.25 < dot*dot / ( squared_distance(get(vpm,ph0), get(vpm, v)) *
                                 squared_distance(get(vpm,ph1), get(vpm, v))) )
          {
            typename GT::Point_3 bary = gt_barycenter(get(vpm, ph0), 0.25, get(vpm, ph1), 0.25, get(vpm, v), 0.5);
            // to avoid shrinking of borders, we project back onto the incident segments
            typename GT::Segment_3 s1(get(vpm, ph0), get(vpm,v)),
                                   s2(get(vpm, ph1), get(vpm,v));

            typename GT::Point_3 p1 = gt_project(s1, bary), p2 = gt_project(s2, bary);

            bary = squared_distance(p1, bary)<squared_distance(p2,bary)? p1:p2;
            store(vn, bary);
          }
        }
      }
    }

    });
    }

    // perform moves
    vespa_shyx_air_remesh_internals::RemeshPhaseTimer apply_phase(
      timingPrefix + " / serial apply " + std::to_string(nit + 1));
    for (std::size_t index = 0; index < vertex_list.size(); ++index)
    {
      if (!valid[index]) continue;
      const std::pair<vertex_descriptor, Point_3> vp(vertex_list[index], new_locations[index]);
      const Point_3 initial_pos = get(vpm, vp.first); // make a copy on purpose
      const Vector_3 move(initial_pos, vp.second);

      put(vpm, vp.first, vp.second);

      //check that no inversion happened
      double frac = 1.;
      while (frac > 0.03 //5 attempts maximum
             && (   !check_normals(index)
                    || !shall_move(vp.first, initial_pos, get(vpm, vp.first)))) //if a face has been inverted
      {
        frac = 0.5 * frac;
        put(vpm, vp.first, initial_pos + frac * move);//shorten the move by 2
      }
      if (frac <= 0.02)
        put(vpm, vp.first, initial_pos);//cancel move
    }
  }//end for loop (nit == nb_iterations)

}

}}

namespace vespa_shyx_air_remesh_internals
{
// These public status predicates cover the five CGAL 6.1.1 halfedge states.
template <typename Remesher, typename Halfedge>
bool RemeshOnPatch(const Remesher& remesher, Halfedge h)
{
  return !remesher.is_on_mesh(h) && !remesher.is_on_border(h) &&
    !remesher.is_on_patch_border(h) && !remesher.is_an_isolated_constraint(h);
}

template <typename Remesher, typename Mesh, typename VPMap, typename GT,
  typename VCMap, typename Sizing, typename AllowMove>
void RelaxRemeshVertices(const Remesher& remesher, Mesh& mesh, VPMap points, const GT& traits,
  VCMap pinned, const Sizing& sizing, const AllowMove& allowMove,
  bool relaxConstraints, unsigned int iterations, const std::string& prefix)
{
  using Edge = typename boost::graph_traits<Mesh>::edge_descriptor;
  using Vertex = typename boost::graph_traits<Mesh>::vertex_descriptor;
  auto constrainedEdge = [&](Edge e) {
    return remesher.is_on_border(e) || remesher.is_on_patch_border(e);
  };
  auto constrainedVertex = [&](Vertex v) {
    if (get(pinned, v)) return true;
    for (auto h : CGAL::halfedges_around_target(v, mesh))
      if (!RemeshOnPatch(remesher, h) &&
        !(relaxConstraints && remesher.is_on_patch_border(h))) return true;
    return false;
  };
  auto parameters = CGAL::parameters::number_of_iterations(iterations)
    .vertex_point_map(points).geom_traits(traits)
    .edge_is_constrained_map(boost::make_function_property_map<Edge>(constrainedEdge))
    .vertex_is_constrained_map(boost::make_function_property_map<Vertex>(constrainedVertex))
    .relax_constraints(relaxConstraints).allow_move_functor(allowMove);
  if constexpr (std::is_same_v<Sizing, CGAL::Polygon_mesh_processing::Uniform_sizing_field<Mesh, VPMap>>)
    CGAL::Polygon_mesh_processing::vespa_parallel_tangential_relaxation(
      CGAL::vertices(mesh), mesh, parameters, prefix);
  else
    CGAL::Polygon_mesh_processing::vespa_parallel_tangential_relaxation(
      CGAL::vertices(mesh), mesh, parameters.sizing_function(sizing), prefix);
}

template <typename Mesh, typename GT, typename PatchMap>
class RemeshProjection
{
  using Patch = typename boost::property_traits<PatchMap>::value_type;
  using Triangles = std::vector<typename GT::Triangle_3>;
  using Primitive = CGAL::AABB_triangle_primitive_3<GT, typename Triangles::const_iterator>;
  using Tree = CGAL::AABB_tree<CGAL::AABB_traits_3<GT, Primitive>>;
  std::map<Patch, std::size_t> Indices;
  std::vector<std::unique_ptr<Tree>> Trees;

public:
  template <typename Remesher>
  explicit RemeshProjection(const Remesher& remesher)
  {
    const auto& triangles = remesher.input_triangles();
    const auto& patches = remesher.input_patch_ids();
    for (const auto& id : patches)
      if (this->Indices.find(id) == this->Indices.end())
      {
        const auto index = this->Indices.size();
        this->Indices.emplace(id, index);
        this->Trees.push_back(std::make_unique<Tree>());
      }
    auto triangle = triangles.begin();
    for (std::size_t i = 0; i < patches.size(); ++i, ++triangle)
      this->Trees[this->Indices.at(patches[i])]->insert(triangle);
    for (auto& tree : this->Trees)
    {
      tree->build();
      // Matches closest_point's default lazy acceleration, before worker queries.
      tree->accelerate_distance_queries();
    }
  }

  template <typename Remesher, typename VPMap, typename VCMap>
  void Project(Remesher& remesher, Mesh& mesh, VPMap points, VCMap pinned, PatchMap patches) const
  {
    using Vertex = typename boost::graph_traits<Mesh>::vertex_descriptor;
    using Point = typename GT::Point_3;
    auto projected = get(CGAL::dynamic_vertex_property_t<Point>(), mesh);
    std::vector<Vertex> vertices;
    for (auto v : CGAL::vertices(mesh)) vertices.push_back(v);
    RemeshGeometryFor(vertices.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i)
      {
        const auto v = vertices[i];
        const auto point = get(points, v);
        put(projected, v, point);
        if (get(pinned, v) || CGAL::internal::is_isolated(v, mesh)) continue;
        bool eligible = true;
        for (auto h : CGAL::halfedges_around_target(v, mesh))
          if (!RemeshOnPatch(remesher, h)) { eligible = false; break; }
        if (!eligible) continue;
        const auto f = face(halfedge(v, mesh), mesh);
        const auto index = this->Indices.find(get(patches, f));
        if (index != this->Indices.end())
          put(projected, v, this->Trees[index->second]->closest_point(point));
      }
    });
    // Keep CGAL's own eligibility checks and vertex commit order.
    remesher.project_to_surface([&](Vertex v) { return get(projected, v); });
  }
};
}
#endif
#endif
