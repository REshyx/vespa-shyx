// Copyright (c) 2015 GeometryFactory (France).
// All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later OR LicenseRef-Commercial
//
// Adapted from CGAL v6.1.1 Polygon_mesh_processing/remesh.h (Jane Tournois),
// commit 08b27d3db14039d926c3a89d12955aa28fd55171. The topology operations retain
// the upstream driver. Whole-mesh relaxation/projection can use the result-
// preserving VTK SMP helpers in vtkSHYXRemeshGeometry.h, independently of logging.
// https://github.com/CGAL/cgal/blob/v6.1.1/Polygon_mesh_processing/include/CGAL/Polygon_mesh_processing/remesh.h
// CGAL exposes no phase visitor. Keep the algorithm and parameter defaults in
// sync with that release; other versions use the public, uninstrumented API.
#ifndef vtkSHYXTimedIsotropicRemeshing_h
#define vtkSHYXTimedIsotropicRemeshing_h

#include "vtkSHYXRemeshTimingLog.h"
#include "vtkSHYXRemeshGeometry.h"
#include "vtkSHYXRemeshTopology.h"
#include <CGAL/Polygon_mesh_processing/remesh.h>
#include <CGAL/version.h>
#include <optional>

#if CGAL_VERSION_NR == 1060111000
namespace CGAL { namespace Polygon_mesh_processing {
template<typename PolygonMesh
       , typename FaceRange
       , typename SizingFunction
       , typename NamedParameters = parameters::Default_named_parameters
#ifndef DOXYGEN_RUNNING
       , typename = typename std::enable_if_t<!std::is_convertible_v<SizingFunction, double>>
#endif
       >
void vespa_timed_isotropic_remeshing(const FaceRange& faces
                       , SizingFunction& sizing
                       , PolygonMesh& pmesh
                       , const NamedParameters& np, const std::string& timingPrefix)
{
  if (std::begin(faces)==std::end(faces))
    return;

  using PhaseTimer = vespa_shyx_air_remesh_internals::RemeshPhaseTimer;
  std::optional<PhaseTimer> timer;
  timer.emplace(timingPrefix + " / parameters");
  auto phase = [&](const char* name, auto&& operation) {
    PhaseTimer scope(timingPrefix + " / " + name);
    operation();
  };

  typedef PolygonMesh PM;
  typedef typename boost::graph_traits<PM>::vertex_descriptor vertex_descriptor;
  typedef typename boost::graph_traits<PM>::edge_descriptor edge_descriptor;

  using parameters::get_parameter;
  using parameters::choose_parameter;


  static const bool need_aabb_tree =
    parameters::is_default_parameter<NamedParameters, internal_np::projection_functor_t>::value;

  typedef typename GetGeomTraits<PM, NamedParameters>::type GT;
  GT gt = choose_parameter<GT>(get_parameter(np, internal_np::geom_traits));

  typedef typename GetVertexPointMap<PM, NamedParameters>::type VPMap;
  VPMap vpmap = choose_parameter(get_parameter(np, internal_np::vertex_point),
                                 get_property_map(vertex_point, pmesh));

  typedef typename GetInitializedFaceIndexMap<PolygonMesh, NamedParameters>::type FIMap;
  FIMap fimap = CGAL::get_initialized_face_index_map(pmesh, np);

  typedef typename internal_np::Lookup_named_param_def <
      internal_np::edge_is_constrained_t,
      NamedParameters,
      Static_boolean_property_map<edge_descriptor, false> // default (no constraint pmap)
    > ::type ECMap;
  ECMap ecmap = choose_parameter(get_parameter(np, internal_np::edge_is_constrained),
                                 Static_boolean_property_map<edge_descriptor, false>());

  typedef typename internal_np::Lookup_named_param_def <
      internal_np::vertex_is_constrained_t,
      NamedParameters,
      Static_boolean_property_map<vertex_descriptor, false> // default (no constraint pmap)
    > ::type VCMap;
  VCMap vcmap = choose_parameter(get_parameter(np, internal_np::vertex_is_constrained),
                                 Static_boolean_property_map<vertex_descriptor, false>());

  bool protect = choose_parameter(get_parameter(np, internal_np::protect_constraints), false);
  typedef typename internal_np::Lookup_named_param_def <
      internal_np::face_patch_t,
      NamedParameters,
      internal::Connected_components_pmap<PM, FIMap>//default
    > ::type FPMap;
  FPMap fpmap = choose_parameter(
    get_parameter(np, internal_np::face_patch),
    internal::Connected_components_pmap<PM, FIMap>(faces, pmesh, ecmap, fimap,
      parameters::is_default_parameter<NamedParameters, internal_np::face_patch_t>::value && (need_aabb_tree
#if !defined(CGAL_NO_PRECONDITIONS)
      || protect // face patch map is used to identify patch border edges to check protected edges are short enough
#endif
    ) ) );

  auto shall_move = choose_parameter(get_parameter(np, internal_np::allow_move_functor),
                                     internal::Allow_all_moves());

#if !defined(CGAL_NO_PRECONDITIONS)
  if(protect)
  {
    std::string msg("Isotropic remeshing : protect_constraints cannot be set to");
    msg.append(" true with constraints larger than 4/3 * target_edge_length.");
    msg.append(" Remeshing aborted.");
    CGAL_precondition_msg(
      internal::constraints_are_short_enough(pmesh, ecmap, fpmap, sizing),
      msg.c_str());
  }
#endif


  timer.reset();
  timer.emplace(timingPrefix + " / construction");
  const bool optimizeGeometry = !vespa_shyx_air_remesh_internals::ReferenceRemeshGeometry() &&
    std::distance(std::begin(faces), std::end(faces)) ==
      std::distance(std::begin(CGAL::faces(pmesh)), std::end(CGAL::faces(pmesh)));
  const char* referenceTopology = std::getenv("VESPA_REMESH_REFERENCE_TOPOLOGY");
  const bool optimizeTopology = optimizeGeometry &&
    !(referenceTopology && std::string(referenceTopology) == "1");
  typename internal::VESPA_incremental_remesher<PM, VPMap, GT, ECMap, VCMap, FPMap, FIMap>
    remesher(pmesh, vpmap, gt, protect, ecmap, vcmap, fpmap, fimap,
      need_aabb_tree && !optimizeGeometry, optimizeTopology);
  timer.reset();
  std::unique_ptr<vespa_shyx_air_remesh_internals::RemeshProjection<PM, GT, FPMap>> projection;
  phase("initialization", [&] {
    remesher.init_remeshing(faces);
    if (optimizeGeometry && need_aabb_tree)
      projection = std::make_unique<vespa_shyx_air_remesh_internals::RemeshProjection<PM, GT, FPMap>>(remesher);
  });


  bool collapse_constraints = choose_parameter(get_parameter(np, internal_np::collapse_constraints), true);
  unsigned int nb_iterations = choose_parameter(get_parameter(np, internal_np::number_of_iterations), 1);
  bool smoothing_1d = choose_parameter(get_parameter(np, internal_np::relax_constraints), false);
  unsigned int nb_laplacian = choose_parameter(get_parameter(np, internal_np::number_of_relaxation_steps), 1);
  bool do_collapse = choose_parameter(get_parameter(np, internal_np::do_collapse), true);
  bool do_split = choose_parameter(get_parameter(np, internal_np::do_split), true);
  bool do_flip = choose_parameter(get_parameter(np, internal_np::do_flip), true);


  for (unsigned int i = 0; i < nb_iterations; ++i)
  {

    if(do_split)
     phase("split", [&] { remesher.split_long_edges(sizing); });
    if(do_collapse)
     phase("collapse", [&] { remesher.collapse_short_edges(sizing, collapse_constraints); });
    if(do_flip)
      phase("flip", [&] { remesher.flip_edges_for_valence_and_shape(); });
    phase("relaxation", [&] {
      if (optimizeGeometry)
        vespa_shyx_air_remesh_internals::RelaxRemeshVertices(remesher, pmesh, vpmap, gt,
          vcmap, sizing, shall_move, smoothing_1d, nb_laplacian, timingPrefix + " / relaxation");
      else
        remesher.tangential_relaxation_impl(smoothing_1d, nb_laplacian, sizing, shall_move);
    });
    if ( choose_parameter(get_parameter(np, internal_np::do_project), true) )
      phase("projection", [&] {
        if (projection)
          projection->Project(remesher, pmesh, vpmap, vcmap, fpmap);
        else
          remesher.project_to_surface(get_parameter(np, internal_np::projection_functor));
      });
  }

  timer.emplace(timingPrefix + " / cleanup");
}

}}
#endif
#endif
