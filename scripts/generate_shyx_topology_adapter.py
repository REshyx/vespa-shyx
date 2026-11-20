"""Generate the version-pinned CGAL 6.1.1 topology adapter without editing CGAL."""
import argparse
import hashlib
from pathlib import Path


def replace_once(text, before, after):
    if text.count(before) != 1:
        raise RuntimeError('Unexpected upstream text: ' + before[:80])
    return text.replace(before, after, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    raw = Path(args.source).read_bytes()
    source = raw.decode('utf-8')
    expected = 'ff298d38a69983d2227a8180e63c2c0460136a514902f0c80071540269c38188'
    if hashlib.sha256(raw).hexdigest() != expected:
        raise RuntimeError('This adapter requires the unmodified CGAL 6.1.1 upstream header')
    begin = source.index('  template<typename PolygonMesh\n')
    end = source.index('  };//end class Incremental_remesher', begin)
    end += len('  };//end class Incremental_remesher')
    body = source[begin:end].replace('Incremental_remesher', 'VESPA_incremental_remesher')
    body = replace_once(body, 'const bool build_tree = true)',
                        'const bool build_tree = true, const bool optimize_topology = true)')
    body = replace_once(body, ', build_tree_(build_tree)',
                        ', build_tree_(build_tree)\n      , optimize_topology_(optimize_topology)')
    a = body.index('    template<typename SizingFunction>\n    void collapse_short_edges(')
    b = body.index('    void flip_edges_for_valence_and_shape()', a)
    collapse = body[a:b]
    collapse = replace_once(collapse,
        'boost::bimaps::multiset_of<FT, std::less<FT> > >',
        'boost::bimaps::multiset_of<FT, std::less<FT> >, std::pmr::polymorphic_allocator<std::byte> >')
    collapse = replace_once(collapse, '''      Boost_bimap short_edges;
      for(edge_descriptor e : edges(mesh_))
      {
        std::optional<FT> sqlen = sizing.is_too_short(halfedge(e, mesh_), mesh_);
        if(sqlen != std::nullopt
          && is_collapse_allowed(e, collapse_constraints))
          short_edges.insert(short_edge(halfedge(e, mesh_), sqlen.value()));
      }''', '''      // The pool is private to this queue and released after its nodes are destroyed.
      std::pmr::unsynchronized_pool_resource queue_pool;
      typename Boost_bimap::allocator_type queue_allocator(optimize_topology_
        ? static_cast<std::pmr::memory_resource*>(&queue_pool) : std::pmr::new_delete_resource());
      Boost_bimap short_edges(queue_allocator);
      if (optimize_topology_) prepare_boundary_cache(false);
      if (optimize_topology_)
      {
        std::vector<edge_descriptor> candidates;
        for (auto e : edges(mesh_)) candidates.push_back(e);
        std::vector<FT> priorities(candidates.size());
        std::vector<unsigned char> selected(candidates.size(), 0);
        {
          vespa_shyx_air_remesh_internals::RemeshPhaseTimer timer("Collapse candidate scan");
          vespa_shyx_air_remesh_internals::RemeshGeometryFor(candidates.size(), [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
            {
              const auto e = candidates[i];
              auto priority = sizing.is_too_short(halfedge(e, mesh_), mesh_);
              if (priority && is_collapse_allowed(e, collapse_constraints))
              {
                priorities[i] = *priority;
                selected[i] = 1;
              }
            }
          });
        }
        // Insertion order, equivalent-priority order and subsequent mutations stay upstream.
        vespa_shyx_air_remesh_internals::RemeshPhaseTimer timer("Collapse queue build");
        for (std::size_t i = 0; i < candidates.size(); ++i)
          if (selected[i]) short_edges.insert(short_edge(halfedge(candidates[i], mesh_), priorities[i]));
      }
      else
      {
        for (edge_descriptor e : edges(mesh_))
        {
          auto priority = sizing.is_too_short(halfedge(e, mesh_), mesh_);
          if (priority && is_collapse_allowed(e, collapse_constraints))
            short_edges.insert(short_edge(halfedge(e, mesh_), *priority));
        }
      }''')
    collapse = replace_once(collapse,
        '          vertex_descriptor vkept = CGAL::Euler::collapse_edge(e, mesh_, ecmap_);',
        '''          invalidate_checks();
          vertex_descriptor vkept = CGAL::Euler::collapse_edge(e, mesh_, ecmap_);''')
    collapse = replace_once(collapse, '\n#ifdef CGAL_DUMP_REMESHING_STEPS\n      dump("2-edge_collapse.off");', '''
      vertex_checks_cache_.reset();
      fixed_vertex_flags_cache_.reset();

#ifdef CGAL_DUMP_REMESHING_STEPS
      dump("2-edge_collapse.off");''')
    body = body[:a] + collapse + body[b:]
    a = body.index('    void flip_edges_for_valence_and_shape()')
    b = body.index('    template <class SizingFunction, typename AllowMoveFunctor>', a)
    flip = body[a:b]
    flip = replace_once(flip, '      const double cap_threshold = std::cos(160. / 180 * CGAL_PI);', '''      const double cap_threshold = std::cos(160. / 180 * CGAL_PI);
      if (optimize_topology_)
      {
        vespa_shyx_air_remesh_internals::RemeshPhaseTimer timer("Flip cache preparation");
        prepare_boundary_cache(true);
        face_normals_cache_.emplace(get(CGAL::dynamic_face_property_t<Vector_3>(), mesh_));
        face_normals_valid_.emplace(get(CGAL::dynamic_face_property_t<unsigned char>(), mesh_));
        face_shape_cache_.emplace(get(CGAL::dynamic_face_property_t<unsigned char>(), mesh_));
        target_valence_cache_.emplace(get(CGAL::dynamic_vertex_property_t<int>(), mesh_));
        flip_decision_cache_.emplace(get(CGAL::dynamic_edge_property_t<Flip_decision>(), mesh_));
        std::vector<vertex_descriptor> vertex_list;
        for (auto v : vertices(mesh_)) vertex_list.push_back(v);
        vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
          for (std::size_t i = begin; i < end; ++i)
            put(*target_valence_cache_, vertex_list[i], target_valence(vertex_list[i]));
        });
        std::vector<face_descriptor> face_list;
        for (auto f : faces(mesh_)) face_list.push_back(f);
        vespa_shyx_air_remesh_internals::RemeshGeometryFor(face_list.size(), [&](std::size_t begin, std::size_t end) {
          for (std::size_t i = begin; i < end; ++i)
          {
            compute_normal(face_list[i]);
            cached_badly_shaped(face_list[i], cap_threshold);
          }
        });
        std::vector<edge_descriptor> edge_list;
        for (auto e : edges(mesh_)) edge_list.push_back(e);
        vespa_shyx_air_remesh_internals::RemeshGeometryFor(edge_list.size(), [&](std::size_t begin, std::size_t end) {
          for (std::size_t i = begin; i < end; ++i)
            if (!is_border(edge_list[i], mesh_)) cached_should_flip(edge_list[i]);
        });
      }''')
    flip = replace_once(flip, 'internal::should_flip(e, mesh_, vpmap_, gt_)', 'cached_should_flip(e)')
    rbegin = flip.index('        std::array<halfedge_descriptor, 2> r1 =')
    rend = flip.index('        vertex_descriptor va =', rbegin)
    flip = flip[:rbegin] + '''        const bool bad1 = cached_badly_shaped(face(he, mesh_), cap_threshold);
        const bool bad2 = cached_badly_shaped(face(opposite(he, mesh_), mesh_), cap_threshold);
        const bool badly_shaped = bad1 || bad2;

''' + flip[rend:]
    for v in ('va', 'vb', 'vc', 'vd'):
        flip = flip.replace('target_valence(' + v + ')', 'cached_target_valence(' + v + ')')
    if flip.count('CGAL::Euler::flip_edge(he, mesh_);') != 2:
        raise RuntimeError('Unexpected flip/rollback sequence')
    flip = flip.replace('CGAL::Euler::flip_edge(he, mesh_);', 'cached_flip_edge(he);')
    # Release caches before a later topology/geometry stage can modify the mesh.
    anchor = '\n#ifdef CGAL_PMP_REMESHING_VERBOSE\n      std::cout << "\\r\\tdone'
    flip = replace_once(flip, anchor, '''
      face_normals_cache_.reset();
      face_normals_valid_.reset();
      face_shape_cache_.reset();
      target_valence_cache_.reset();
      flip_decision_cache_.reset();
      vertex_checks_cache_.reset();
      fixed_vertex_flags_cache_.reset();
''' + anchor)
    body = body[:a] + flip + body[b:]
    body = replace_once(body, "    bool is_corner(const vertex_descriptor& v) const\n    {", """    bool is_corner(const vertex_descriptor& v) const
    {
      if (vertex_checks_cache_ || fixed_vertex_flags_cache_) return (cached_vertex_flags(v) & 2) != 0;
      return is_corner_uncached(v);
    }

    bool is_corner_uncached(const vertex_descriptor& v) const
    {""")
    body = replace_once(body, "    bool is_on_patch_border(const vertex_descriptor& v) const\n    {", """    bool is_on_patch_border(const vertex_descriptor& v) const
    {
      if (vertex_checks_cache_ || fixed_vertex_flags_cache_) return (cached_vertex_flags(v) & 1) != 0;
      return is_on_patch_border_uncached(v);
    }

    bool is_on_patch_border_uncached(const vertex_descriptor& v) const
    {""")
    body = replace_once(body, "      put(halfedge_status_pmap_,h,s);", """      invalidate_checks();
      put(halfedge_status_pmap_,h,s);""")
    body = replace_once(body, "    void remove_border_face(const halfedge_descriptor h)\n    {", """    void remove_border_face(const halfedge_descriptor h)
    {
      invalidate_checks();""")
    body = replace_once(body, "            CGAL::Euler::flip_edge(hf, mesh_);", """            invalidate_checks();
            CGAL::Euler::flip_edge(hf, mesh_);""")
    body = replace_once(body, '''      return compute_face_normal(f, mesh_, parameters::vertex_point_map(vpmap_).geom_traits(gt_));''', '''      if (face_normals_cache_ && get(*face_normals_valid_, f))
        return get(*face_normals_cache_, f);
      const auto normal = compute_face_normal(f, mesh_, parameters::vertex_point_map(vpmap_).geom_traits(gt_));
      if (face_normals_cache_)
      {
        put(*face_normals_cache_, f, normal);
        put(*face_normals_valid_, f, 1);
      }
      return normal;''')
    body = replace_once(body, '''      std::vector<bool> initialized(nb_patches,false);
      std::vector<Vector_3> normal_per_patch(nb_patches);''', '''      std::vector<unsigned char> local_initialized;
      std::vector<Vector_3> local_normals;
      auto& initialized = optimize_topology_ ? normal_check_initialized_ : local_initialized;
      auto& normal_per_patch = optimize_topology_ ? normal_check_values_ : local_normals;
      initialized.resize(nb_patches);
      std::fill(initialized.begin(), initialized.end(), 0);
      normal_per_patch.resize(nb_patches);''')
    helpers = '''
    using Normal_cache = typename boost::property_map<PM, CGAL::dynamic_face_property_t<Vector_3>>::type;
    using Face_flags = typename boost::property_map<PM, CGAL::dynamic_face_property_t<unsigned char>>::type;
    using Vertex_values = typename boost::property_map<PM, CGAL::dynamic_vertex_property_t<int>>::type;
    struct Vertex_check
    {
      std::uint64_t generation = 0;
      unsigned char flags = 0;
    };
    using Vertex_checks = typename boost::property_map<PM, CGAL::dynamic_vertex_property_t<Vertex_check>>::type;
    using Vertex_flags = typename boost::property_map<PM, CGAL::dynamic_vertex_property_t<unsigned char>>::type;
    struct Flip_decision
    {
      std::array<vertex_descriptor, 4> vertices;
      bool result = false;
    };
    using Flip_decisions = typename boost::property_map<PM, CGAL::dynamic_edge_property_t<Flip_decision>>::type;
    bool optimize_topology_;
    mutable std::optional<Normal_cache> face_normals_cache_;
    mutable std::optional<Face_flags> face_normals_valid_;
    mutable std::optional<Face_flags> face_shape_cache_;
    std::optional<Vertex_values> target_valence_cache_;
    mutable std::optional<Flip_decisions> flip_decision_cache_;
    mutable std::optional<Vertex_checks> vertex_checks_cache_;
    std::optional<Vertex_flags> fixed_vertex_flags_cache_;
    std::uint64_t checks_generation_ = 1;
    mutable std::vector<unsigned char> normal_check_initialized_;
    mutable std::vector<Vector_3> normal_check_values_;

    unsigned char vertex_flags_uncached(vertex_descriptor v) const
    {
      if (!has_border_) return 0;
      bool boundary = false;
      unsigned int features = 0;
      for (auto h : halfedges_around_target(v, mesh_))
      {
        const auto s = status(h), so = status(opposite(h, mesh_));
        const bool patch_border = s == PATCH_BORDER || so == PATCH_BORDER;
        boundary = boundary || patch_border;
        if (features < 3 && (patch_border || s == MESH_BORDER || so == MESH_BORDER || s == ISOLATED_CONSTRAINT))
          ++features;
      }
      return (boundary ? 1 : 0) | ((features == 1 || features > 2) ? 2 : 0);
    }
    unsigned char cached_vertex_flags(vertex_descriptor v) const
    {
      unsigned char flags;
      if (fixed_vertex_flags_cache_)
        flags = get(*fixed_vertex_flags_cache_, v);
      else
      {
        auto& value = get(*vertex_checks_cache_, v);
        if (value.generation != checks_generation_)
        {
          value.flags = vertex_flags_uncached(v);
          value.generation = checks_generation_;
        }
        flags = value.flags;
      }
#ifdef VESPA_REMESH_VALIDATE_TOPOLOGY_CACHE
      if (((flags & 1) != 0) != is_on_patch_border_uncached(v) ||
          ((flags & 2) != 0) != is_corner_uncached(v))
        throw std::logic_error("topology vertex cache differs from uncached predicates");
#endif
      return flags;
    }
    void prepare_boundary_cache(bool fixed)
    {
      if (!has_border_) return;
      // Flip never changes boundary incidence: a compact byte per vertex avoids
      // carrying collapse's generation tags through its hottest read-only checks.
      if (fixed)
        fixed_vertex_flags_cache_.emplace(get(CGAL::dynamic_vertex_property_t<unsigned char>(), mesh_));
      else
        vertex_checks_cache_.emplace(get(CGAL::dynamic_vertex_property_t<Vertex_check>(), mesh_));
      std::vector<vertex_descriptor> vertex_list;
      for (auto v : vertices(mesh_)) vertex_list.push_back(v);
      vespa_shyx_air_remesh_internals::RemeshGeometryFor(vertex_list.size(), [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i)
        {
          const auto v = vertex_list[i];
          const auto flags = vertex_flags_uncached(v);
          if (fixed)
            put(*fixed_vertex_flags_cache_, v, flags);
          else
          {
            auto& value = get(*vertex_checks_cache_, v);
            value.flags = flags;
            value.generation = checks_generation_;
          }
        }
      });
    }
    void invalidate_checks()
    {
      // No local-neighborhood assumption: all cached flags expire on every
      // status/graph change during collapse. Flip keeps boundary incidence fixed.
      if (vertex_checks_cache_) ++checks_generation_;
    }

    bool cached_should_flip(edge_descriptor e) const
    {
      if (!flip_decision_cache_) return internal::should_flip(e, mesh_, vpmap_, gt_);
      const auto h = halfedge(e, mesh_);
      const std::array<vertex_descriptor, 4> vertices = { target(h, mesh_),
        target(next(h, mesh_), mesh_), source(h, mesh_), target(next(opposite(h, mesh_), mesh_), mesh_) };
      auto& cached = get(*flip_decision_cache_, e);
      // Positions do not change during flip. Checking all four ordered IDs also
      // covers accepted flips and rollbacks without assuming restored anchors.
      if (cached.vertices != vertices)
      {
        cached.vertices = vertices;
        cached.result = internal::should_flip(e, mesh_, vpmap_, gt_);
      }
      return cached.result;
    }

    bool cached_badly_shaped(face_descriptor f, double cap_threshold) const
    {
      if (face_shape_cache_ && get(*face_shape_cache_, f))
        return get(*face_shape_cache_, f) == 2;
      const auto result = internal::is_badly_shaped(f, mesh_, vpmap_, vcmap_, ecmap_, gt_,
        4, cap_threshold, 0, 0);
      const bool bad = result[0] != boost::graph_traits<PM>::null_halfedge() ||
        result[1] != boost::graph_traits<PM>::null_halfedge();
      if (face_shape_cache_) put(*face_shape_cache_, f, bad ? 2 : 1);
      return bad;
    }
    int cached_target_valence(vertex_descriptor v) const
    {
      return target_valence_cache_ ? get(*target_valence_cache_, v) : target_valence(v);
    }
    void cached_flip_edge(halfedge_descriptor h)
    {
      if (face_normals_cache_)
      {
        for (auto f : { face(h, mesh_), face(opposite(h, mesh_), mesh_) })
        {
          put(*face_normals_valid_, f, 0);
          put(*face_shape_cache_, f, 0);
        }
      }
      CGAL::Euler::flip_edge(h, mesh_);
    }
'''
    body = replace_once(body, '    PolygonMesh& mesh_;', helpers + '\n    PolygonMesh& mesh_;')
    header = '''// Copyright (c) 2015 GeometryFactory (France). All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later OR LicenseRef-Commercial
// Generated by scripts/generate_shyx_topology_adapter.py from CGAL 6.1.1.
// Upstream: Polygon_mesh_processing/internal/Isotropic_remeshing/remesh_impl.h
// Author: Jane Tournois. All topology decisions, tie order and commits retain
// the upstream implementation; changes are confined to allocation/caching and
// the initial read-only candidate scan. Do not edit the generated body directly.
// Source SHA256: ''' + hashlib.sha256(raw).hexdigest() + '''
#ifndef vtkSHYXRemeshTopology_h
#define vtkSHYXRemeshTopology_h
#include "vtkSHYXRemeshGeometry.h"
#include <CGAL/Polygon_mesh_processing/remesh.h>
#include <memory_resource>
#include <cstdint>
#include <stdexcept>
#if CGAL_VERSION_NR == 1060111000
namespace CGAL { namespace Polygon_mesh_processing { namespace internal {
'''
    Path(args.output).write_text(header + body + '\n}}}\n#endif\n#endif\n', encoding='utf-8')


if __name__ == '__main__':
    main()
