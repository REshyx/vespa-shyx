#include "vtkSHYXRemeshWithEndpoint.h"

#include "vtkCGALHelper.h"

#include <vtkAlgorithm.h>
#include <vtkBoundingBox.h>
#include <vtkCleanPolyData.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkDataObject.h>
#include <vtkDataSet.h>
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkGeometryFilter.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkCellType.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkSmartPointer.h>
#include <vtkThreshold.h>
#include <vtkTriangleFilter.h>

#include <CGAL/Polygon_mesh_processing/remesh.h>
#include <CGAL/Polygon_mesh_processing/connected_components.h>
#include <CGAL/Polygon_mesh_processing/triangulate_hole.h>
#include <CGAL/Kernel/global_functions.h>
#include <CGAL/property_map.h>

#include <boost/property_map/property_map.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <exception>
#include <stdexcept>
#include <string>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

vtkStandardNewMacro(vtkSHYXRemeshWithEndpoint);

namespace pmp = CGAL::Polygon_mesh_processing;

#include "vtkSHYXAdaptiveIsotropicRemesherInternals.h"
#include "vtkSHYXFeatureAwareAdaptiveSizingField.h"
#include "vtkSHYXRemeshSizingCache.h"

using namespace vespa_shyx_air_remesh_internals;

namespace
{
/** Prefer cell data when both point and cell arrays match (same as feature-mask resolution). */
bool ResolveThresholdArray(vtkPolyData* pd, const char* arrayName, int& associationOut)
{
    associationOut = vtkDataObject::FIELD_ASSOCIATION_NONE;
    if (!pd || !arrayName || arrayName[0] == '\0')
    {
        return false;
    }
    vtkDataArray* const cellArr = pd->GetCellData()->GetArray(arrayName);
    vtkDataArray* const ptArr = pd->GetPointData()->GetArray(arrayName);
    const vtkIdType nCells = pd->GetNumberOfCells();
    const vtkIdType nPts = pd->GetNumberOfPoints();
    const bool cellOk = (cellArr != nullptr && cellArr->GetNumberOfTuples() == nCells);
    const bool pointOk = (ptArr != nullptr && ptArr->GetNumberOfTuples() == nPts);
    if (cellOk && pointOk)
    {
        associationOut = vtkDataObject::FIELD_ASSOCIATION_CELLS;
        return true;
    }
    if (cellOk)
    {
        associationOut = vtkDataObject::FIELD_ASSOCIATION_CELLS;
        return true;
    }
    if (pointOk)
    {
        associationOut = vtkDataObject::FIELD_ASSOCIATION_POINTS;
        return true;
    }
    return false;
}

/** Cell/point EndpointIndex as vtkIntArray (same type as vtkCGALVesselEndClipper). */
vtkIntArray* EnsureNamedIntArray(
    vtkFieldData* fd, const char* name, vtkIdType nTuples, int fillValue)
{
    if (!fd || !name || name[0] == '\0' || nTuples < 0)
    {
        return nullptr;
    }
    if (vtkIntArray* existing = vtkIntArray::SafeDownCast(fd->GetArray(name)))
    {
        if (existing->GetNumberOfTuples() == nTuples && existing->GetNumberOfComponents() >= 1)
        {
            return existing;
        }
    }
    vtkNew<vtkIntArray> created;
    created->SetName(name);
    created->SetNumberOfComponents(1);
    created->SetNumberOfTuples(nTuples);
    if (vtkDataArray* old = fd->GetArray(name))
    {
        const vtkIdType nCopy = (std::min)(nTuples, old->GetNumberOfTuples());
        for (vtkIdType i = 0; i < nCopy; ++i)
        {
            created->SetValue(i, static_cast<int>(std::lround(old->GetComponent(i, 0))));
        }
        for (vtkIdType i = nCopy; i < nTuples; ++i)
        {
            created->SetValue(i, fillValue);
        }
    }
    else
    {
        created->FillComponent(0, fillValue);
    }
    fd->RemoveArray(name);
    fd->AddArray(created);
    return created;
}
/**
 * Expansion-ratio sizing field for cap remesh.
 *
 * Seam vertices (cap vertices incident to a wall face) are seeded with the
 * average length of their adjacent wall edges. A BFS then propagates into the cap
 * interior, multiplying the size by \c expansionRatio at each hop.
 *
 * Two vertex membership maps are maintained throughout remeshing:
 *   - isCapVertMap_   : true for all cap vertices (seam + interior)
 *   - isInteriorCapMap_ : true for interior-only cap vertices (not seam)
 * Both are updated in register_split_vertex so that recompute() and collectCapFaces()
 * remain accurate after any number of split/collapse operations.
 */
class CapExpansionSizingField
{
public:
    using FT                  = double;
    using Point_3             = CGAL_Surface::Point;
    using vertex_descriptor   = CGAL_Surface::Vertex_index;
    using halfedge_descriptor = CGAL_Surface::Halfedge_index;
    using face_descriptor     = CGAL_Surface::Face_index;

    CapExpansionSizingField(CGAL_Surface& mesh,
        const std::unordered_set<std::size_t>& capFaceSet, double expansionRatio)
        : expansionRatio_(expansionRatio > 1.0 ? expansionRatio : 1.0)
    {
        sizeMap_ =
            mesh.add_property_map<vertex_descriptor, FT>("v:vespa_cap_size", FT(0)).first;
        isCapVertMap_ =
            mesh.add_property_map<vertex_descriptor, bool>("v:vespa_cap_is_vert", false).first;
        isInteriorCapMap_ =
            mesh.add_property_map<vertex_descriptor, bool>("v:vespa_cap_is_interior", false).first;
        buildSizes_(mesh, capFaceSet);
    }

    FT at(vertex_descriptor v, const CGAL_Surface& /*sm*/) const { return get(sizeMap_, v); }

    std::optional<FT> is_too_long(
        vertex_descriptor va, vertex_descriptor vb, const CGAL_Surface& sm) const
    {
        const FT s = (CGAL::min)(get(sizeMap_, va), get(sizeMap_, vb));
        const FT sqlen = CGAL::squared_distance(sm.point(va), sm.point(vb));
        const FT sqt = CGAL::square((FT(4) / FT(3)) * s);
        if (sqt > FT(0) && sqlen > sqt)
        {
            return sqlen / sqt;
        }
        return std::nullopt;
    }

    std::optional<FT> is_too_short(halfedge_descriptor h, const CGAL_Surface& sm) const
    {
        const auto va = sm.source(h);
        const auto vb = sm.target(h);
        const FT s = (CGAL::min)(get(sizeMap_, va), get(sizeMap_, vb));
        const FT sqlen = CGAL::squared_distance(sm.point(va), sm.point(vb));
        const FT sqt = CGAL::square((FT(4) / FT(5)) * s);
        if (sqt > FT(0) && sqlen < sqt)
        {
            return sqlen / sqt;
        }
        return std::nullopt;
    }

    Point_3 split_placement(halfedge_descriptor h, const CGAL_Surface& sm) const
    {
        return CGAL::midpoint(sm.point(sm.source(h)), sm.point(sm.target(h)));
    }

    /** Called by CGAL for every vertex inserted via edge split. */
    void register_split_vertex(vertex_descriptor v, const CGAL_Surface& sm)
    {
        // New vertex is always interior cap (seam edges are protected from splitting).
        put(isCapVertMap_,     v, true);
        put(isInteriorCapMap_, v, true);

        FT sg = FT(0);
        std::size_t n = 0;
        for (halfedge_descriptor ha : CGAL::halfedges_around_target(v, sm))
        {
            sg += get(sizeMap_, sm.source(ha));
            ++n;
        }
        if (n > 0)
        {
            put(sizeMap_, v, sg / FT(n));
        }
    }

    /**
     * Re-run BFS from seam vertices using the current mesh topology.
     * Seam sizes are re-derived from adjacent wall edge lengths (unchanged because seam
     * edges are constrained).  Interior cap vertices (added by previous splits) receive
     * updated sizes anchored to the actual BFS distance rather than interpolation drift.
     */
    void recompute(CGAL_Surface& mesh)
    {
        // Recompute seam sizes from current mesh geometry.
        std::unordered_map<std::size_t, FT> seamSizes;
        for (vertex_descriptor v : mesh.vertices())
        {
            if (!get(isCapVertMap_, v) || get(isInteriorCapMap_, v))
            {
                continue; // skip wall vertices and interior cap vertices
            }
            // v is a seam vertex: average of adjacent wall edge lengths.
            FT sumLen = FT(0);
            int wallCount = 0;
            for (halfedge_descriptor h : CGAL::halfedges_around_target(v, mesh))
            {
                if (!get(isCapVertMap_, mesh.source(h)))
                {
                    sumLen += CGAL::sqrt(
                        CGAL::squared_distance(mesh.point(v), mesh.point(mesh.source(h))));
                    ++wallCount;
                }
            }
            if (wallCount > 0)
            {
                seamSizes[static_cast<std::size_t>(v)] = sumLen / FT(wallCount);
            }
            else
            {
                // A wall ear can have only seam neighbours. Its wall-derived
                // seed is still valid when the protected seam stays fixed.
                seamSizes[static_cast<std::size_t>(v)] = get(sizeMap_, v);
            }
        }
        runBfs_(mesh, seamSizes);
    }

    /**
     * Return all current cap faces: every vertex is a cap vertex (seam or interior).
     * This legacy full-mesh recovery also keeps single-triangle fills that have no
     * Steiner / interior vertex. Protected local patches must instead use their face
     * patch map: a wall ear can also have three seam vertices.
     */
    std::vector<face_descriptor> collectCapFaces(const CGAL_Surface& mesh) const
    {
        std::vector<face_descriptor> result;
        for (face_descriptor f : mesh.faces())
        {
            if (f == CGAL_Surface::null_face())
            {
                continue;
            }
            bool allCap = true;
            bool anyVert = false;
            for (halfedge_descriptor h :
                CGAL::halfedges_around_face(mesh.halfedge(f), mesh))
            {
                anyVert = true;
                if (!get(isCapVertMap_, mesh.target(h)))
                {
                    allCap = false;
                    break;
                }
            }
            if (anyVert && allCap)
            {
                result.push_back(f);
            }
        }
        return result;
    }

private:
    void buildSizes_(CGAL_Surface& mesh, const std::unordered_set<std::size_t>& capFaceSet)
    {
        // --- Collect cap vertices and classify seam vs. interior ----------------
        std::unordered_set<std::size_t> capVertIdx;
        for (CGAL_Surface::Face_index f : mesh.faces())
        {
            if (capFaceSet.count(static_cast<std::size_t>(f)) == 0)
            {
                continue;
            }
            CGAL_Surface::Halfedge_index h = mesh.halfedge(f);
            for (int i = 0; i < 3; ++i)
            {
                capVertIdx.insert(static_cast<std::size_t>(mesh.target(h)));
                h = mesh.next(h);
            }
        }

        // Seed the membership maps.
        for (std::size_t vi : capVertIdx)
        {
            put(isCapVertMap_, vertex_descriptor(vi), true);
        }

        // --- Seed seam vertices with the average adjacent wall edge length ------
        std::unordered_map<std::size_t, FT> seamSizes;
        for (std::size_t vi : capVertIdx)
        {
            vertex_descriptor v(vi);
            bool touchesWall = false;
            for (face_descriptor f : CGAL::faces_around_target(mesh.halfedge(v), mesh))
            {
                if (f != CGAL_Surface::null_face() &&
                    capFaceSet.count(static_cast<std::size_t>(f)) == 0)
                {
                    touchesWall = true;
                    break;
                }
            }
            if (!touchesWall)
            {
                put(isInteriorCapMap_, v, true);
                continue;
            }
            FT sumLen = FT(0);
            int wallEdgeCount = 0;
            for (halfedge_descriptor h : CGAL::halfedges_around_target(v, mesh))
            {
                const std::size_t si = static_cast<std::size_t>(mesh.source(h));
                if (capVertIdx.count(si) == 0)
                {
                    sumLen += CGAL::sqrt(
                        CGAL::squared_distance(mesh.point(v), mesh.point(mesh.source(h))));
                    ++wallEdgeCount;
                }
            }
            if (wallEdgeCount > 0)
            {
                seamSizes[vi] = sumLen / FT(wallEdgeCount);
            }
            else
            {
                // All neighbours may also be seam vertices (a wall ear).
                // Use its incident wall edges rather than treating it as an
                // interior cap vertex and losing its original vertex ID.
                for (halfedge_descriptor h : CGAL::halfedges_around_target(v, mesh))
                {
                    const auto f0 = mesh.face(h);
                    const auto f1 = mesh.face(mesh.opposite(h));
                    if ((f0 != CGAL_Surface::null_face() &&
                            capFaceSet.count(static_cast<std::size_t>(f0)) == 0) ||
                        (f1 != CGAL_Surface::null_face() &&
                            capFaceSet.count(static_cast<std::size_t>(f1)) == 0))
                    {
                        sumLen += CGAL::sqrt(CGAL::squared_distance(
                            mesh.point(v), mesh.point(mesh.source(h))));
                        ++wallEdgeCount;
                    }
                }
                seamSizes[vi] = wallEdgeCount > 0 ? sumLen / FT(wallEdgeCount) : FT(1);
            }
        }

        runBfs_(mesh, seamSizes);
    }

    /** BFS from seam vertices, propagating size × expansionRatio_ per hop. */
    void runBfs_(CGAL_Surface& mesh, const std::unordered_map<std::size_t, FT>& seamSizes)
    {
        for (auto& [vi, sz] : seamSizes)
        {
            put(sizeMap_, vertex_descriptor(vi), sz);
        }

        std::queue<std::size_t> bfsQueue;
        std::unordered_set<std::size_t> visited;
        for (auto& [vi, sz] : seamSizes)
        {
            visited.insert(vi);
            bfsQueue.push(vi);
        }
        while (!bfsQueue.empty())
        {
            const std::size_t vi = bfsQueue.front();
            bfsQueue.pop();
            const FT parentSize = get(sizeMap_, vertex_descriptor(vi));
            for (halfedge_descriptor h :
                CGAL::halfedges_around_target(vertex_descriptor(vi), mesh))
            {
                const vertex_descriptor nbr = mesh.source(h);
                const std::size_t ni = static_cast<std::size_t>(nbr);
                if (!get(isInteriorCapMap_, nbr) || visited.count(ni) > 0)
                {
                    continue;
                }
                put(sizeMap_, nbr, parentSize * expansionRatio_);
                visited.insert(ni);
                bfsQueue.push(ni);
            }
        }

        // Safety fallback for any unreached interior cap vertex.
        FT fallback = FT(0);
        if (!seamSizes.empty())
        {
            for (auto& [vi, sz] : seamSizes)
            {
                fallback += sz;
            }
            fallback /= FT(seamSizes.size());
        }
        const FT safeDefault = fallback > FT(0) ? fallback : FT(1);
        for (vertex_descriptor v : mesh.vertices())
        {
            if (get(isInteriorCapMap_, v) && get(sizeMap_, v) == FT(0))
            {
                put(sizeMap_, v, safeDefault);
            }
        }
    }

    CGAL_Surface::Property_map<vertex_descriptor, FT>   sizeMap_;
    CGAL_Surface::Property_map<vertex_descriptor, bool> isCapVertMap_;
    CGAL_Surface::Property_map<vertex_descriptor, bool> isInteriorCapMap_;
    double expansionRatio_;
};

// Each protected cap owns its topology and a one-ring wall collar. The collar
// preserves the wall-edge sizing seeds; it is never remeshed or copied back.
// Workers never mutate the full Surface_mesh or invoke VTK progress callbacks.
std::vector<CGAL_Surface::Face_index> RemeshProtectedCaps(CGAL_Surface& full,
    const std::vector<CGAL_Surface::Face_index>& originalFaces,
    CGAL_Surface::Property_map<CGAL_Surface::Face_index, int> tags,
    vtkSHYXRemeshWithEndpoint* filter)
{
    RemeshPhaseTimer timer("Endpoint protected cap extraction/remesh/merge");
    using V = CGAL_Surface::Vertex_index;
    using F = CGAL_Surface::Face_index;
    const std::size_t invalidId = (std::numeric_limits<std::size_t>::max)();
    struct Work
    {
        CGAL_Surface Mesh;
        std::vector<F> Faces;
        std::exception_ptr Error;
        int Id = 0;
    };
    std::map<int, std::vector<F>> groups;
    for (F f : originalFaces)
        groups[get(tags, f)].push_back(f);
    std::vector<std::unique_ptr<Work>> jobs;
    for (const auto& group : groups)
    {
        auto job = std::make_unique<Work>();
        job->Id = group.first;
        std::set<F> facesToCopy(group.second.begin(), group.second.end());
        for (F f : group.second)
            for (V v : CGAL::vertices_around_face(full.halfedge(f), full))
                for (F adjacent : CGAL::faces_around_target(full.halfedge(v), full))
                    if (adjacent != CGAL_Surface::null_face() && get(tags, adjacent) == 0)
                        facesToCopy.insert(adjacent);
        std::set<V> verticesToCopy;
        for (F f : facesToCopy)
            for (V v : CGAL::vertices_around_face(full.halfedge(f), full))
                verticesToCopy.insert(v);
        job->Mesh.reserve(verticesToCopy.size(), facesToCopy.size() * 2, facesToCopy.size());
        auto globalIds = job->Mesh.add_property_map<V, std::size_t>("v:vespa_original_id", invalidId).first;
        auto patchIds = job->Mesh.add_property_map<F, int>("f:vespa_cap_patch", 0).first;
        std::map<V, V> local;
        for (V v : verticesToCopy)
        {
            V copied = job->Mesh.add_vertex(full.point(v));
            local.emplace(v, copied);
            put(globalIds, copied, v.idx());
        }
        for (F f : facesToCopy)
        {
            std::vector<V> triangle;
            for (V v : CGAL::vertices_around_face(full.halfedge(f), full))
                triangle.push_back(local.at(v));
            F copied = CGAL::Euler::add_face(triangle, job->Mesh);
            if (copied == CGAL_Surface::null_face())
                throw std::runtime_error("could not extract protected cap and wall collar");
            if (get(tags, f) == job->Id)
            {
                job->Faces.push_back(copied);
                put(patchIds, copied, 1);
            }
        }
        jobs.push_back(std::move(job));
    }
    const int iterations = filter->GetCapNumberOfIterations();
    const int relaxation = filter->GetCapNumberOfRelaxationSteps();
    const double expansion = filter->GetCapExpansionRatio();
    const bool refine = filter->GetCapRefineSizingField();
    const bool project = filter->GetRemeshDoProject();
    RemeshFor(static_cast<vtkIdType>(jobs.size()), [&](vtkIdType begin, vtkIdType end) {
        for (vtkIdType i = begin; i < end; ++i)
        {
            auto& job = *jobs[i];
            try
            {
                auto& mesh = job.Mesh;
                auto patchIds = *mesh.property_map<F, int>("f:vespa_cap_patch");
                std::unordered_set<std::size_t> capFaces;
                for (F f : job.Faces)
                    capFaces.insert(f.idx());
                CapExpansionSizingField sizing(mesh, capFaces, expansion);
                auto cap = *mesh.property_map<V, bool>("v:vespa_cap_is_vert");
                auto interior = *mesh.property_map<V, bool>("v:vespa_cap_is_interior");
                auto pinned = mesh.add_property_map<V, bool>("v:vespa_cap_pin", false).first;
                auto constrained = get(CGAL::edge_is_feature, mesh);
                for (V v : mesh.vertices())
                    put(pinned, v, get(cap, v) && !get(interior, v));
                for (auto e : mesh.edges())
                {
                    auto h = mesh.halfedge(e);
                    auto f0 = mesh.face(h), f1 = mesh.face(mesh.opposite(h));
                    const bool c0 = f0 != CGAL_Surface::null_face() && get(patchIds, f0) != 0;
                    const bool c1 = f1 != CGAL_Surface::null_face() && get(patchIds, f1) != 0;
                    put(constrained, e, c0 != c1);
                }
                auto parameters = pmp::parameters::number_of_iterations(1u)
                    .number_of_relaxation_steps(static_cast<unsigned int>(relaxation))
                    .protect_constraints(true).do_project(project)
                    .edge_is_constrained_map(constrained).vertex_is_constrained_map(pinned)
                    .face_patch_map(patchIds);
                for (int pass = 0; pass < iterations; ++pass)
                {
                    if (pass > 0 && refine)
                        sizing.recompute(mesh);
                    RunIsotropicRemesh(job.Faces, sizing, mesh, parameters, project);
                    if (mesh.has_garbage())
                        mesh.collect_garbage();
                    // CGAL propagates patch IDs through split/collapse/flip.
                    // Vertex membership alone also matches wall triangles
                    // whose three corners lie on the opening boundary.
                    job.Faces.clear();
                    for (F f : mesh.faces())
                        if (get(patchIds, f) == 1)
                            job.Faces.push_back(f);
                }
            }
            catch (...) { job.Error = std::current_exception(); }
        }
    }, 1);
    for (const auto& job : jobs)
        if (job->Error)
            std::rethrow_exception(job->Error);

    // All jobs succeeded before touching the shared wall. Seam vertices are
    // pinned and are reused by original ID, so merging cannot leave cracks.
    for (F f : originalFaces)
        CGAL::Euler::remove_face(full.halfedge(f), full);
    auto sizes = full.add_property_map<V, double>("v:vespa_cap_size", 0.0).first;
    auto cap = full.add_property_map<V, bool>("v:vespa_cap_is_vert", false).first;
    auto interior = full.add_property_map<V, bool>("v:vespa_cap_is_interior", false).first;
    for (const auto& job : jobs)
    {
        auto& mesh = job->Mesh;
        const auto globalIds = *mesh.property_map<V, std::size_t>("v:vespa_original_id");
        const auto localInterior = *mesh.property_map<V, bool>("v:vespa_cap_is_interior");
        const auto localSizes = *mesh.property_map<V, double>("v:vespa_cap_size");
        std::map<V, V> merged;
        for (F f : job->Faces)
        {
            std::vector<V> triangle;
            for (V v : CGAL::vertices_around_face(mesh.halfedge(f), mesh))
            {
                auto found = merged.find(v);
                if (found == merged.end())
                {
                    const bool isInterior = get(localInterior, v);
                    const auto originalId = get(globalIds, v);
                    V target = !isInterior && originalId != invalidId
                        ? V(static_cast<CGAL_Surface::size_type>(originalId))
                        : full.add_vertex(mesh.point(v));
                    put(cap, target, true);
                    put(interior, target, isInterior);
                    put(sizes, target, get(localSizes, v));
                    found = merged.emplace(v, target).first;
                }
                triangle.push_back(found->second);
            }
            F added = CGAL::Euler::add_face(triangle, full);
            if (added == CGAL_Surface::null_face())
                throw std::runtime_error("could not stitch protected cap to wall");
            put(tags, added, job->Id);
        }
    }
    if (full.has_garbage())
        full.collect_garbage();
    std::vector<F> result;
    for (F f : full.faces())
        if (get(tags, f) > 0)
            result.push_back(f);
    return result;
}

/**
 * After remesh: write per-vertex target size vs incident edge lengths onto \p surfaceOut point data.
 * Iterates CGAL::vertices in lockstep with vtkCGALHelper::toVTK point ids.
 */
void ExportSizingLengthMismatchDebug(const CGAL_Surface& sm, vtkPolyData* surfaceOut)
{
    if (!surfaceOut)
    {
        return;
    }

    const auto szMapOpt =
        sm.property_map<CGAL_Surface::Vertex_index, double>("v:vespa_size_global");
    if (!szMapOpt.has_value())
    {
        return;
    }

    const auto capSzOpt =
        sm.property_map<CGAL_Surface::Vertex_index, double>("v:vespa_cap_size");
    const auto capVertOpt =
        sm.property_map<CGAL_Surface::Vertex_index, bool>("v:vespa_cap_is_vert");

    const vtkIdType nPts = surfaceOut->GetNumberOfPoints();
    vtkNew<vtkDoubleArray> sizeTarget;
    sizeTarget->SetName("VespaSizeGlobal");
    sizeTarget->SetNumberOfComponents(1);
    sizeTarget->SetNumberOfTuples(nPts);

    vtkNew<vtkDoubleArray> meanLen;
    meanLen->SetName("VespaMeanEdgeLength");
    meanLen->SetNumberOfComponents(1);
    meanLen->SetNumberOfTuples(nPts);

    vtkNew<vtkDoubleArray> minLenArr;
    minLenArr->SetName("VespaMinEdgeLength");
    minLenArr->SetNumberOfComponents(1);
    minLenArr->SetNumberOfTuples(nPts);

    vtkNew<vtkDoubleArray> deltaMean;
    deltaMean->SetName("VespaEdgeLengthDelta");
    deltaMean->SetNumberOfComponents(1);
    deltaMean->SetNumberOfTuples(nPts);

    vtkNew<vtkDoubleArray> deltaMin;
    deltaMin->SetName("VespaMinEdgeLengthDelta");
    deltaMin->SetNumberOfComponents(1);
    deltaMin->SetNumberOfTuples(nPts);

    vtkNew<vtkDoubleArray> relDelta;
    relDelta->SetName("VespaEdgeLengthRelDelta");
    relDelta->SetNumberOfComponents(1);
    relDelta->SetNumberOfTuples(nPts);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<CGAL_Surface::Vertex_index> vertices;
    vertices.reserve(sm.number_of_vertices());
    for (auto v : sm.vertices())
        vertices.push_back(v);
    RemeshFor(static_cast<vtkIdType>(vertices.size()), [&](vtkIdType begin, vtkIdType end) {
        for (vtkIdType pid = begin; pid < end; ++pid)
        {
            const auto v = vertices[pid];
            double target = CGAL::to_double(get(*szMapOpt, v));
            if (capSzOpt.has_value() && capVertOpt.has_value() && get(*capVertOpt, v))
            {
                const double cs = CGAL::to_double(get(*capSzOpt, v));
                if (cs > 0.0)
                {
                    target = cs;
                }
            }

            double sumLen = 0.0;
            double minLen = std::numeric_limits<double>::infinity();
            int nEdges = 0;
            for (CGAL_Surface::Halfedge_index h : CGAL::halfedges_around_target(v, sm))
            {
                const CGAL_Surface::Vertex_index u = sm.source(h);
                const double len =
                    std::sqrt(CGAL::to_double(CGAL::squared_distance(sm.point(v), sm.point(u))));
                sumLen += len;
                minLen = (std::min)(minLen, len);
                ++nEdges;
            }

            const double mean = (nEdges > 0) ? (sumLen / static_cast<double>(nEdges)) : nan;
            if (nEdges == 0)
            {
                minLen = nan;
            }

            sizeTarget->SetValue(pid, target);
            meanLen->SetValue(pid, mean);
            minLenArr->SetValue(pid, minLen);
            const bool okTarget = (target > 0.0) && std::isfinite(mean);
            deltaMean->SetValue(pid, okTarget ? std::abs(mean - target) : nan);
            deltaMin->SetValue(
                pid, (target > 0.0 && std::isfinite(minLen)) ? std::abs(minLen - target) : nan);
            relDelta->SetValue(pid, okTarget ? std::abs(mean / target - 1.0) : nan);
        }
    });

    vtkPointData* const pd = surfaceOut->GetPointData();
    pd->AddArray(sizeTarget);
    pd->AddArray(meanLen);
    pd->AddArray(minLenArr);
    pd->AddArray(deltaMean);
    pd->AddArray(deltaMin);
    pd->AddArray(relDelta);
}

struct EdgeKey
{
    vtkIdType Lo;
    vtkIdType Hi;
    bool operator==(const EdgeKey& other) const { return this->Lo == other.Lo && this->Hi == other.Hi; }
};

struct EdgeKeyHash
{
    std::size_t operator()(const EdgeKey& key) const
    {
        return std::hash<vtkIdType>{}(key.Lo) ^ (std::hash<vtkIdType>{}(key.Hi) << 1);
    }
};

struct EdgeInfo
{
    int Count = 0;
    vtkIdType From = 0;
    vtkIdType To = 0;
};

/**
 * Same wall patch RequestData remeshes: optional inclusive [-1e200, -1e-9] marker cull, triangulate,
 * optional largest connected region with unused points dropped and no point merging.
 * Deep-copied so the caller does not depend on the local filter outputs.
 */
vtkSmartPointer<vtkPolyData> ExtractWallPatch(vtkPolyData* input, const char* epName,
    bool enableEndpointCull, bool allScalars, bool largestOnly)
{
    if (!input)
    {
        return nullptr;
    }
    const bool epNameEmpty = (epName == nullptr || epName[0] == '\0' ||
        std::strcmp(epName, "(None)") == 0 || std::strcmp(epName, "None") == 0);
    const bool useFullInputAsWall = (!enableEndpointCull || epNameEmpty);

    vtkNew<vtkThreshold> threshold;
    vtkNew<vtkGeometryFilter> geometry;
    vtkNew<vtkTriangleFilter> triangle;
    vtkPolyData* patchIn = nullptr;

    if (!useFullInputAsWall)
    {
        int scalarAssoc = vtkDataObject::FIELD_ASSOCIATION_NONE;
        if (ResolveThresholdArray(input, epName, scalarAssoc))
        {
            threshold->SetInputData(input);
            threshold->SetInputArrayToProcess(0, 0, 0, scalarAssoc, epName);
            threshold->SetThresholdFunction(vtkThreshold::THRESHOLD_BETWEEN);
            threshold->SetLowerThreshold(-1.0e200);
            threshold->SetUpperThreshold(-1.0e-9);
            threshold->SetSelectedComponent(0);
            threshold->SetComponentModeToUseSelected();
            threshold->SetAllScalars(allScalars ? 1 : 0);
            threshold->Update();
            vtkDataSet* const thOut = vtkDataSet::SafeDownCast(threshold->GetOutputDataObject(0));
            if (thOut && thOut->GetNumberOfCells() > 0)
            {
                geometry->SetInputConnection(threshold->GetOutputPort());
                triangle->SetInputConnection(geometry->GetOutputPort());
                triangle->Update();
                patchIn = vtkPolyData::SafeDownCast(triangle->GetOutputDataObject(0));
            }
        }
    }

    if (!patchIn)
    {
        triangle->SetInputData(input);
        triangle->Update();
        patchIn = vtkPolyData::SafeDownCast(triangle->GetOutputDataObject(0));
    }

    vtkNew<vtkPolyDataConnectivityFilter> largestRegionFilter;
    vtkNew<vtkCleanPolyData> largestRegionCleanUnused;
    if (largestOnly && patchIn && patchIn->GetNumberOfCells() > 0)
    {
        largestRegionFilter->SetInputData(patchIn);
        largestRegionFilter->SetExtractionModeToLargestRegion();
        largestRegionFilter->Update();
        largestRegionCleanUnused->SetInputConnection(largestRegionFilter->GetOutputPort());
        largestRegionCleanUnused->PointMergingOff();
        largestRegionCleanUnused->SetTolerance(0.0);
        largestRegionCleanUnused->SetToleranceIsAbsolute(true);
        largestRegionCleanUnused->ConvertPolysToLinesOff();
        largestRegionCleanUnused->ConvertLinesToPointsOff();
        largestRegionCleanUnused->ConvertStripsToPolysOff();
        largestRegionCleanUnused->Update();
        patchIn = vtkPolyData::SafeDownCast(largestRegionCleanUnused->GetOutput());
    }
    if (!patchIn || patchIn->GetNumberOfCells() == 0)
    {
        return nullptr;
    }
    vtkNew<vtkPolyData> copy;
    copy->DeepCopy(patchIn);
    return copy;
}

void CollectBoundaryLoops(
    vtkPolyData* patch, std::vector<vtkSHYXRemeshWithEndpoint::OpeningLoop>& loops)
{
    loops.clear();
    if (!patch || !patch->GetPoints() || patch->GetNumberOfCells() < 1)
    {
        return;
    }
    patch->BuildCells();
    vtkPoints* points = patch->GetPoints();
    std::unordered_map<EdgeKey, EdgeInfo, EdgeKeyHash> edges;
    const vtkIdType nCells = patch->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        const int cellType = patch->GetCellType(cid);
        if (cellType != VTK_TRIANGLE && cellType != VTK_QUAD && cellType != VTK_POLYGON)
        {
            continue;
        }
        vtkIdType npts = 0;
        const vtkIdType* pts = nullptr;
        if (!patch->GetCellPoints(cid, npts, pts) || !pts || npts < 3)
        {
            continue;
        }
        for (vtkIdType i = 0; i < npts; ++i)
        {
            const vtkIdType a = pts[i];
            const vtkIdType b = pts[(i + 1) % npts];
            if (a == b)
            {
                continue;
            }
            EdgeKey key;
            key.Lo = a < b ? a : b;
            key.Hi = a < b ? b : a;
            EdgeInfo& info = edges[key];
            if (info.Count == 0)
            {
                info.From = a;
                info.To = b;
            }
            ++info.Count;
        }
    }

    std::unordered_map<vtkIdType, vtkIdType> next;
    std::unordered_set<vtkIdType> ambiguous;
    for (const auto& item : edges)
    {
        if (item.second.Count != 1)
        {
            continue;
        }
        const vtkIdType from = item.second.To;
        const vtkIdType to = item.second.From;
        const auto existing = next.find(from);
        if (existing != next.end())
        {
            ambiguous.insert(from);
            continue;
        }
        next.emplace(from, to);
    }

    std::unordered_set<vtkIdType> visited;
    const vtkIdType nPts = points->GetNumberOfPoints();
    for (const auto& startEdge : next)
    {
        const vtkIdType start = startEdge.first;
        if (visited.find(start) != visited.end() || ambiguous.find(start) != ambiguous.end())
        {
            continue;
        }
        std::vector<vtkIdType> ring;
        vtkIdType cur = start;
        bool closed = false;
        bool bad = false;
        for (vtkIdType guard = 0; guard < nPts + 2 && static_cast<vtkIdType>(ring.size()) < nPts; ++guard)
        {
            if (!visited.insert(cur).second)
            {
                break;
            }
            if (ambiguous.find(cur) != ambiguous.end())
            {
                bad = true;
                break;
            }
            ring.push_back(cur);
            const auto step = next.find(cur);
            if (step == next.end())
            {
                break;
            }
            cur = step->second;
            if (cur == start)
            {
                closed = true;
                break;
            }
        }
        if (!closed || bad || ring.size() < 3)
        {
            continue;
        }

        vtkSHYXRemeshWithEndpoint::OpeningLoop loop;
        double lenSum = 0.0;
        int nEdges = 0;
        for (std::size_t i = 0; i < ring.size(); ++i)
        {
            double pa[3];
            double pb[3];
            points->GetPoint(ring[i], pa);
            points->GetPoint(ring[(i + 1) % ring.size()], pb);
            loop.Centroid[0] += pa[0];
            loop.Centroid[1] += pa[1];
            loop.Centroid[2] += pa[2];
            const double dx = pb[0] - pa[0];
            const double dy = pb[1] - pa[1];
            const double dz = pb[2] - pa[2];
            const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (len > 0.0)
            {
                lenSum += len;
                ++nEdges;
            }
        }
        if (nEdges <= 0)
        {
            continue;
        }
        const double n = static_cast<double>(ring.size());
        loop.Centroid[0] /= n;
        loop.Centroid[1] /= n;
        loop.Centroid[2] /= n;
        loop.MeanEdgeLength = lenSum / static_cast<double>(nEdges);
        loop.PointCount = static_cast<int>(ring.size());
        double bestD = std::numeric_limits<double>::infinity();
        loop.SamplePoint[0] = loop.Centroid[0];
        loop.SamplePoint[1] = loop.Centroid[1];
        loop.SamplePoint[2] = loop.Centroid[2];
        for (vtkIdType id : ring)
        {
            double p[3];
            points->GetPoint(id, p);
            const double dx = p[0] - loop.Centroid[0];
            const double dy = p[1] - loop.Centroid[1];
            const double dz = p[2] - loop.Centroid[2];
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < bestD)
            {
                bestD = d2;
                loop.SamplePoint[0] = p[0];
                loop.SamplePoint[1] = p[1];
                loop.SamplePoint[2] = p[2];
            }
        }
        loops.push_back(loop);
    }

    std::sort(loops.begin(), loops.end(),
        [](const vtkSHYXRemeshWithEndpoint::OpeningLoop& a,
            const vtkSHYXRemeshWithEndpoint::OpeningLoop& b) {
            if (a.Centroid[0] != b.Centroid[0])
            {
                return a.Centroid[0] < b.Centroid[0];
            }
            if (a.Centroid[1] != b.Centroid[1])
            {
                return a.Centroid[1] < b.Centroid[1];
            }
            return a.Centroid[2] < b.Centroid[2];
        });
}

constexpr int OpeningScaleStride = 5;

int PositiveEndpointId(vtkDataArray* arr, vtkIdType tuple)
{
    if (!arr || tuple < 0 || tuple >= arr->GetNumberOfTuples())
    {
        return 0;
    }
    const double value = arr->GetComponent(tuple, 0);
    if (!std::isfinite(value))
    {
        return 0;
    }
    const int id = static_cast<int>(std::lround(value));
    return id > 0 ? id : 0;
}

/**
 * One row per positive cell EndpointIndex. The seam is every edge with that id on exactly
 * one side (the ring between the cap and the wall). Extra open boundaries that are not a
 * tagged opening are not listed.
 */
bool CollectEndpointOpenings(vtkPolyData* input, const char* arrayName,
    std::vector<vtkSHYXRemeshWithEndpoint::OpeningLoop>& loops)
{
    loops.clear();
    if (!input || !input->GetPoints())
    {
        return false;
    }
    int assoc = vtkDataObject::FIELD_ASSOCIATION_NONE;
    if (!ResolveThresholdArray(input, arrayName, assoc))
    {
        return false;
    }
    vtkDataArray* arr = (assoc == vtkDataObject::FIELD_ASSOCIATION_CELLS)
        ? input->GetCellData()->GetArray(arrayName)
        : input->GetPointData()->GetArray(arrayName);
    if (!arr)
    {
        return false;
    }

    input->BuildCells();
    const bool cellAssoc = assoc == vtkDataObject::FIELD_ASSOCIATION_CELLS;
    const vtkIdType nCells = input->GetNumberOfCells();
    auto cellEndpoint = [&](vtkIdType cid) -> int {
        if (cellAssoc)
        {
            return PositiveEndpointId(arr, cid);
        }
        vtkIdType npts = 0;
        const vtkIdType* pts = nullptr;
        if (!input->GetCellPoints(cid, npts, pts) || !pts)
        {
            return 0;
        }
        int best = 0;
        for (vtkIdType i = 0; i < npts; ++i)
        {
            best = (std::max)(best, PositiveEndpointId(arr, pts[i]));
        }
        return best;
    };

    struct EdgeSides
    {
        int Count = 0;
        int Id0 = 0;
        int Id1 = 0;
        vtkIdType A = 0;
        vtkIdType B = 0;
    };
    std::unordered_map<EdgeKey, EdgeSides, EdgeKeyHash> edges;
    std::map<int, std::vector<vtkIdType>> cellsOfId;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        const int cellType = input->GetCellType(cid);
        if (cellType != VTK_TRIANGLE && cellType != VTK_QUAD && cellType != VTK_POLYGON)
        {
            continue;
        }
        const int id = cellEndpoint(cid);
        if (id > 0)
        {
            cellsOfId[id].push_back(cid);
        }
        vtkIdType npts = 0;
        const vtkIdType* pts = nullptr;
        if (!input->GetCellPoints(cid, npts, pts) || !pts || npts < 3)
        {
            continue;
        }
        for (vtkIdType i = 0; i < npts; ++i)
        {
            const vtkIdType a = pts[i];
            const vtkIdType b = pts[(i + 1) % npts];
            if (a == b)
            {
                continue;
            }
            EdgeKey key;
            key.Lo = a < b ? a : b;
            key.Hi = a < b ? b : a;
            EdgeSides& side = edges[key];
            if (side.Count == 0)
            {
                side.A = a;
                side.B = b;
                side.Id0 = id;
            }
            else if (side.Count == 1)
            {
                side.Id1 = id;
            }
            ++side.Count;
        }
    }
    if (cellsOfId.empty())
    {
        return false;
    }

    struct Acc
    {
        std::unordered_set<vtkIdType> Verts;
        double LenSum = 0.0;
        int NEdges = 0;
    };
    std::map<int, Acc> acc;
    for (const auto& item : cellsOfId)
    {
        acc[item.first];
    }
    vtkPoints* points = input->GetPoints();
    for (const auto& item : edges)
    {
        const EdgeSides& side = item.second;
        auto touches = [&](int id) {
            const bool on0 = side.Id0 == id;
            const bool on1 = side.Count > 1 && side.Id1 == id;
            return (on0 != on1) || (side.Count == 1 && on0);
        };
        double pa[3];
        double pb[3];
        points->GetPoint(side.A, pa);
        points->GetPoint(side.B, pb);
        const double dx = pb[0] - pa[0];
        const double dy = pb[1] - pa[1];
        const double dz = pb[2] - pa[2];
        const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
        for (const auto& idItem : cellsOfId)
        {
            if (!touches(idItem.first))
            {
                continue;
            }
            Acc& bucket = acc[idItem.first];
            bucket.Verts.insert(side.A);
            bucket.Verts.insert(side.B);
            if (len > 0.0)
            {
                bucket.LenSum += len;
                ++bucket.NEdges;
            }
        }
    }

    for (const auto& item : cellsOfId)
    {
        Acc& bucket = acc[item.first];
        if (!bucket.Verts.empty())
        {
            continue;
        }
        for (vtkIdType cid : item.second)
        {
            vtkIdType npts = 0;
            const vtkIdType* pts = nullptr;
            if (!input->GetCellPoints(cid, npts, pts) || !pts)
            {
                continue;
            }
            for (vtkIdType i = 0; i < npts; ++i)
            {
                bucket.Verts.insert(pts[i]);
            }
        }
    }

    loops.reserve(acc.size());
    for (const auto& item : acc)
    {
        const Acc& bucket = item.second;
        if (bucket.Verts.empty())
        {
            continue;
        }
        vtkSHYXRemeshWithEndpoint::OpeningLoop loop;
        loop.EndpointId = item.first;
        for (vtkIdType id : bucket.Verts)
        {
            double p[3];
            points->GetPoint(id, p);
            loop.Centroid[0] += p[0];
            loop.Centroid[1] += p[1];
            loop.Centroid[2] += p[2];
        }
        const double n = static_cast<double>(bucket.Verts.size());
        loop.Centroid[0] /= n;
        loop.Centroid[1] /= n;
        loop.Centroid[2] /= n;
        loop.PointCount = static_cast<int>(bucket.Verts.size());
        loop.MeanEdgeLength =
            bucket.NEdges > 0 ? bucket.LenSum / static_cast<double>(bucket.NEdges) : 0.0;
        double bestD = std::numeric_limits<double>::infinity();
        loop.SamplePoint[0] = loop.Centroid[0];
        loop.SamplePoint[1] = loop.Centroid[1];
        loop.SamplePoint[2] = loop.Centroid[2];
        for (vtkIdType id : bucket.Verts)
        {
            double p[3];
            points->GetPoint(id, p);
            const double dx = p[0] - loop.Centroid[0];
            const double dy = p[1] - loop.Centroid[1];
            const double dz = p[2] - loop.Centroid[2];
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < bestD)
            {
                bestD = d2;
                loop.SamplePoint[0] = p[0];
                loop.SamplePoint[1] = p[1];
                loop.SamplePoint[2] = p[2];
            }
        }
        loops.push_back(loop);
    }
    return !loops.empty();
}

} // namespace

//------------------------------------------------------------------------------
vtkSHYXRemeshWithEndpoint::vtkSHYXRemeshWithEndpoint()
{
    this->SizingCache = std::make_unique<vtkSHYXRemeshSizingCache>();
    this->SetNumberOfInputPorts(1);
    this->SetNumberOfOutputPorts(1);
    this->SetEndpointIndexArrayName("EndpointIndex");
}

//------------------------------------------------------------------------------
vtkSHYXRemeshWithEndpoint::~vtkSHYXRemeshWithEndpoint()
{
    this->SetEndpointIndexArrayName(nullptr);
}

//------------------------------------------------------------------------------
vtkDoubleArray* vtkSHYXRemeshWithEndpoint::GetHistogramSizes()
{
    return this->HistogramSizes;
}

unsigned long vtkSHYXRemeshWithEndpoint::GetSizingCurvatureBuildCount() const
{
    return this->SizingCache->CurvatureBuildCount;
}

double* vtkSHYXRemeshWithEndpoint::GetUncappedSizeHistCenters()
{
    return this->UncappedSizeHistCenters;
}

//------------------------------------------------------------------------------
double* vtkSHYXRemeshWithEndpoint::GetUncappedSizeHistCounts()
{
    return this->UncappedSizeHistCounts;
}

//------------------------------------------------------------------------------
double* vtkSHYXRemeshWithEndpoint::GetUncappedSizeHistRange()
{
    return this->UncappedSizeHistRange;
}

//------------------------------------------------------------------------------
int vtkSHYXRemeshWithEndpoint::GetUncappedSizeHistSampleCount()
{
    return this->UncappedSizeHistSampleCount;
}

//------------------------------------------------------------------------------
void vtkSHYXRemeshWithEndpoint::ClearUncappedSizeHistogram()
{
    for (int i = 0; i < UncappedSizeHistBinCount; ++i)
    {
        this->UncappedSizeHistCenters[i] = 0.0;
        this->UncappedSizeHistCounts[i] = 0.0;
    }
    this->UncappedSizeHistRange[0] = 0.0;
    this->UncappedSizeHistRange[1] = 0.0;
    this->UncappedSizeHistSampleCount = 0;
}

//------------------------------------------------------------------------------
void vtkSHYXRemeshWithEndpoint::FillUncappedSizeHistogram(const std::vector<double>& uncappedSizes)
{
    this->ClearUncappedSizeHistogram();
    double vmin = std::numeric_limits<double>::infinity();
    double vmax = -std::numeric_limits<double>::infinity();
    int nValid = 0;
    for (double v : uncappedSizes)
    {
        if (!std::isfinite(v) || !(v > 0.0))
        {
            continue;
        }
        vmin = (std::min)(vmin, v);
        vmax = (std::max)(vmax, v);
        ++nValid;
    }
    if (nValid < 1 || !std::isfinite(vmin) || !std::isfinite(vmax))
    {
        return;
    }
    if (!(vmax > vmin))
    {
        vmax = vmin + (std::max)(1.0e-12, std::abs(vmin) * 1.0e-9);
    }

    const double span = vmax - vmin;
    for (int i = 0; i < UncappedSizeHistBinCount; ++i)
    {
        this->UncappedSizeHistCenters[i] =
            vmin + (static_cast<double>(i) + 0.5) * span / UncappedSizeHistBinCount;
        this->UncappedSizeHistCounts[i] = 0.0;
    }
    for (double v : uncappedSizes)
    {
        if (!std::isfinite(v) || !(v > 0.0))
        {
            continue;
        }
        double t = (v - vmin) / span;
        t = (std::min)(1.0, (std::max)(0.0, t));
        int bin = static_cast<int>(t * (UncappedSizeHistBinCount - 1));
        if (bin < 0)
        {
            bin = 0;
        }
        else if (bin >= UncappedSizeHistBinCount)
        {
            bin = UncappedSizeHistBinCount - 1;
        }
        this->UncappedSizeHistCounts[bin] += 1.0;
    }
    this->UncappedSizeHistRange[0] = vmin;
    this->UncappedSizeHistRange[1] = vmax;
    this->UncappedSizeHistSampleCount = nValid;
}

//------------------------------------------------------------------------------
void vtkSHYXRemeshWithEndpoint::PrintSelf(ostream& os, vtkIndent indent)
{
    os << indent << "EnableEndpointCull: " << (this->EnableEndpointCull ? "on" : "off") << std::endl;
    os << indent << "EndpointIndexAllScalars: " << (this->EndpointIndexAllScalars ? "on" : "off")
       << std::endl;
    os << indent << "LargestConnectedRegionOnly: "
       << (this->LargestConnectedRegionOnly ? "on" : "off") << std::endl;
    if (const char* const na = this->GetEndpointIndexArrayName())
    {
        os << indent << "EndpointIndexArrayName: " << na << std::endl;
    }
    else
    {
        os << indent << "EndpointIndexArrayName: (null)" << std::endl;
    }
    os << indent << "MinEdgeLength: " << this->MinEdgeLength << std::endl;
    os << indent << "MaxEdgeLength: " << this->MaxEdgeLength << std::endl;
    os << indent << "AdaptiveTolerance: " << this->AdaptiveTolerance << std::endl;
    os << indent << "IccNeighborhoodMode: " << this->IccNeighborhoodMode << std::endl;
    os << indent << "IccNeighborhoodRings: " << this->IccNeighborhoodRings << std::endl;
    os << indent << "IccBallRadius: " << this->IccBallRadius << std::endl;
    os << indent << "AdaptiveSizingNeighborMaxRatio: " << this->AdaptiveSizingNeighborMaxRatio
       << std::endl;
    os << indent << "AnchorBoundarySize: " << (this->AnchorBoundarySize ? "on" : "off")
       << std::endl;
    os << indent << "BoundarySizeScale: " << this->BoundarySizeScale << std::endl;
    os << indent << "OpeningBoundaryScales: " << this->GetNumberOfOpeningBoundaryScales()
       << std::endl;
    os << indent << "ScaleToRange: " << (this->ScaleToRange ? "on" : "off") << std::endl;
    os << indent << "SizingFieldScale: " << this->SizingFieldScale << std::endl;
    os << indent << "RemeshRecomputeCurvatureEachIteration: "
       << (this->RemeshRecomputeCurvatureEachIteration ? "on" : "off") << std::endl;
    os << indent << "NumberOfIterations: " << this->NumberOfIterations << std::endl;
    os << indent << "NumberOfRelaxationSteps: " << this->NumberOfRelaxationSteps << std::endl;
    os << indent << "EnableWallRemesh: " << (this->EnableWallRemesh ? "on" : "off") << std::endl;
    os << indent << "RemeshProtectConstraints: " << (this->RemeshProtectConstraints ? "on" : "off")
       << std::endl;
    os << indent << "RemeshCollapseConstraints: " << (this->RemeshCollapseConstraints ? "on" : "off")
       << std::endl;
    os << indent << "RemeshRelaxConstraints: " << (this->RemeshRelaxConstraints ? "on" : "off")
       << std::endl;
    os << indent << "RemeshDoProject: " << (this->RemeshDoProject ? "on" : "off") << std::endl;
    os << indent << "EnableCapRemesh: " << (this->EnableCapRemesh ? "on" : "off") << std::endl;
    os << indent << "CapExpansionRatio: " << this->CapExpansionRatio << std::endl;
    os << indent << "CapNumberOfIterations: " << this->CapNumberOfIterations << std::endl;
    os << indent << "CapNumberOfRelaxationSteps: " << this->CapNumberOfRelaxationSteps << std::endl;
    os << indent << "CapRemeshProtectConstraints: "
       << (this->CapRemeshProtectConstraints ? "on" : "off") << std::endl;
    os << indent << "CapRefineSizingField: " << (this->CapRefineSizingField ? "on" : "off")
       << std::endl;
    os << indent << "UncappedSizeHistSampleCount: " << this->UncappedSizeHistSampleCount
       << std::endl;
    os << indent << "UncappedSizeHistRange: [" << this->UncappedSizeHistRange[0] << ", "
       << this->UncappedSizeHistRange[1] << "]" << std::endl;
    this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
void vtkSHYXRemeshWithEndpoint::SetNumberOfOpeningBoundaryScales(int n)
{
    if (n < 0)
    {
        n = 0;
    }
    const std::size_t want = static_cast<std::size_t>(n) * static_cast<std::size_t>(OpeningScaleStride);
    if (this->OpeningBoundaryScales.size() == want)
    {
        return;
    }
    this->OpeningBoundaryScales.resize(want, 0.0);
    this->Modified();
}

void vtkSHYXRemeshWithEndpoint::SetOpeningBoundaryScale(
    int index, double endpointId, double x, double y, double z, double scale)
{
    if (index < 0 || !std::isfinite(endpointId) || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(z) || !std::isfinite(scale))
    {
        return;
    }
    if (!(scale > 0.0))
    {
        scale = 1.0;
    }
    if (scale < 1.0e-6)
    {
        scale = 1.0e-6;
    }
    else if (scale > 1.0e6)
    {
        scale = 1.0e6;
    }
    if (index >= this->GetNumberOfOpeningBoundaryScales())
    {
        this->SetNumberOfOpeningBoundaryScales(index + 1);
    }
    double* slot =
        &this->OpeningBoundaryScales[static_cast<std::size_t>(index) * static_cast<std::size_t>(OpeningScaleStride)];
    if (slot[0] == endpointId && slot[1] == x && slot[2] == y && slot[3] == z && slot[4] == scale)
    {
        return;
    }
    slot[0] = endpointId;
    slot[1] = x;
    slot[2] = y;
    slot[3] = z;
    slot[4] = scale;
    this->Modified();
}

int vtkSHYXRemeshWithEndpoint::GetNumberOfOpeningBoundaryScales() const
{
    return static_cast<int>(this->OpeningBoundaryScales.size() / static_cast<std::size_t>(OpeningScaleStride));
}

bool vtkSHYXRemeshWithEndpoint::CollectOpeningLoops(
    vtkPolyData* input, std::vector<OpeningLoop>& loops) const
{
    loops.clear();
    if (CollectEndpointOpenings(input, this->EndpointIndexArrayName, loops))
    {
        return true;
    }
    vtkSmartPointer<vtkPolyData> patch = ExtractWallPatch(input, this->EndpointIndexArrayName,
        this->EnableEndpointCull, this->EndpointIndexAllScalars, this->LargestConnectedRegionOnly);
    if (!patch)
    {
        return false;
    }
    CollectBoundaryLoops(patch, loops);
    return true;
}

int vtkSHYXRemeshWithEndpoint::FillInputPortInformation(int port, vtkInformation* info)
{
    if (port == 0)
    {
        info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkPolyData");
        return 1;
    }
    return 0;
}

//------------------------------------------------------------------------------
int vtkSHYXRemeshWithEndpoint::RequestData(
    vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
    RemeshPhaseTimer totalTimer(this->HistogramOnly ? "Endpoint histogram preview" : "Endpoint total");
    vtkPolyData* input = vtkPolyData::GetData(inputVector[0]);
    vtkPolyData* output = vtkPolyData::GetData(outputVector, 0);
    if (!input || !output)
    {
        vtkErrorMacro("Missing input or output.");
        return 0;
    }

    this->ClearUncappedSizeHistogram();
    this->HistogramSizes = nullptr;
    this->SetProgressText("Preparing wall surface");
    this->UpdateProgress(0.01);

    if (this->AdaptiveTolerance <= 0.0)
    {
        vtkErrorMacro("AdaptiveTolerance must be positive, got " << this->AdaptiveTolerance);
        return 0;
    }
    if (this->EnableWallRemesh)
    {
        if (this->NumberOfIterations < 1)
        {
            vtkErrorMacro("NumberOfIterations must be >= 1.");
            return 0;
        }
        if (this->NumberOfRelaxationSteps < 0)
        {
            vtkErrorMacro(
                "NumberOfRelaxationSteps must be >= 0, got " << this->NumberOfRelaxationSteps);
            return 0;
        }
    }

    if (this->EnableCapRemesh && !this->HistogramOnly)
    {
        if (this->CapNumberOfIterations < 1 || this->CapNumberOfRelaxationSteps < 0)
        {
            vtkErrorMacro("CapNumberOfIterations must be >= 1 and CapNumberOfRelaxationSteps >= 0.");
            return 0;
        }
    }

    const char* epName = this->GetEndpointIndexArrayName();
    // Cull only when explicitly enabled; do not infer from array name alone (ArrayListDomain
    // often replaces "(None)" with the first cell array such as STLSolidLabeling).
    const std::string geometryOptions = std::string(epName ? epName : "") + ":" +
        std::to_string(this->EnableEndpointCull) + ":" +
        std::to_string(this->EndpointIndexAllScalars) + ":" +
        std::to_string(this->LargestConnectedRegionOnly);
    const bool reuseGeometry = this->SizingCache->Matches(input, geometryOptions);
    vtkSmartPointer<vtkPolyData> patchHolder;
    {
        RemeshPhaseTimer timer("Endpoint wall extraction");
        patchHolder = reuseGeometry ? this->SizingCache->Patch : ExtractWallPatch(input, epName,
            this->EnableEndpointCull, this->EndpointIndexAllScalars, this->LargestConnectedRegionOnly);
    }
    vtkPolyData* patchIn = patchHolder;
    if (!patchIn || patchIn->GetNumberOfCells() == 0)
    {
        vtkWarningMacro("Geometry/triangle extraction yielded no surface; passing input through.");
        output->ShallowCopy(input);
        return 1;
    }

    if (this->CheckAbort())
    {
        return 0;
    }
    this->SetProgressText("Converting to CGAL");
    this->UpdateProgress(0.08);

    double b[6];
    patchIn->GetBounds(b);
    vtkBoundingBox box;
    box.SetBounds(b);
    const double L = box.GetMaxLength();
    if (L <= 0.0)
    {
        vtkErrorMacro("Extracted patch has zero bounding-box extent.");
        return 0;
    }

    const double minLen = this->MinEdgeLength;
    const double maxLen = this->MaxEdgeLength;
    if (!(minLen > 0.0 && maxLen > minLen))
    {
        vtkErrorMacro("Need 0 < MinEdgeLength < MaxEdgeLength (got " << minLen << " / " << maxLen
                                                                      << ").");
        return 0;
    }

    std::unique_ptr<vtkCGALHelper::Vespa_surface> cgalMesh =
        std::make_unique<vtkCGALHelper::Vespa_surface>();
    // One Apply: toCGAL through toVTK. `step` names the phase that threw.
    std::string step = "Convert patch to CGAL";
    try
    {
        const CgalThrowOnError cgalErrors;
        {
            RemeshPhaseTimer timer("Endpoint input conversion");
            if (reuseGeometry)
                this->SizingCache->Restore(*cgalMesh);
            else
            {
                if (!vtkCGALHelper::toCGAL(patchIn, cgalMesh.get()))
                    throw std::runtime_error("conversion returned false (check triangles and manifold)");
                this->SizingCache->Store(input, geometryOptions, *cgalMesh);
                this->SizingCache->Patch = patchHolder;
            }
        }

        auto reportProgress = [this](double frac, const char* text) {
            this->SetProgressText(text);
            this->UpdateProgress(frac);
        };

        step = "Build ICC sizing field";
        reportProgress(0.10, "Computing ICC sizing field");

        std::vector<double> uncappedSizes;
        using SizingTy = FeatureAwareAdaptiveSizingField;
        const int iccRings = (this->IccNeighborhoodMode == 0) ? this->IccNeighborhoodRings : 0;
        const double iccRadius = (this->IccNeighborhoodMode == 1) ? this->IccBallRadius : -1.0;
        const bool reuseCurvatures = this->SizingCache->HasCurvatures(iccRings, iccRadius, {}, {});
        auto principal = cgalMesh->surface.add_property_map<CGAL_Surface::Vertex_index,
            std::array<double, 2>>("v:vespa_icc_principal", { 0.0, 0.0 }).first;
        if (reuseCurvatures)
        {
            this->SizingCache->RestoreCurvatures(cgalMesh->surface, principal);
            if (!this->HistogramOnly)
                PrepareIccVertexNormalsForAdaptiveSizing(cgalMesh->surface, nullptr);
        }
        else
            PrepareIccVertexNormalsForAdaptiveSizing(cgalMesh->surface, nullptr);
        std::optional<SizingTy> sizingStorage;
        // Anchor + Protect freezes the opening at its input edge length, so the scale is unused.
        // Otherwise the scale applies: curvature*scale when Anchor is off, edge-length*scale when on.
        // A non-empty per-opening list replaces the shared factor when the factors differ.
        const bool freezeOpening = this->AnchorBoundarySize && this->RemeshProtectConstraints;
        const double boundaryScale = freezeOpening ? 1.0 : this->BoundarySizeScale;
        std::vector<SizingTy::OpeningScaleSample> openingScales;
        if (this->AnchorBoundarySize && !freezeOpening)
        {
            const int nScales = this->GetNumberOfOpeningBoundaryScales();
            openingScales.reserve(static_cast<std::size_t>(nScales));
            for (int i = 0; i < nScales; ++i)
            {
                const double* slot = &this->OpeningBoundaryScales[static_cast<std::size_t>(i) *
                    static_cast<std::size_t>(OpeningScaleStride)];
                openingScales.push_back(
                    SizingTy::OpeningScaleSample{ slot[1], slot[2], slot[3], slot[4] });
            }
        }
        {
            RemeshPhaseTimer timer(reuseCurvatures ? "Endpoint cached sizing" : "Endpoint ICC sizing");
            sizingStorage.emplace(this->AdaptiveTolerance, std::make_pair(minLen, maxLen),
                cgalMesh->surface.faces(), cgalMesh->surface,
                static_cast<double>(this->AdaptiveSizingNeighborMaxRatio), this->ScaleToRange,
                &uncappedSizes, iccRadius, iccRings, this->SizingFieldScale, this->AnchorBoundarySize,
                boundaryScale, openingScales.empty() ? nullptr : &openingScales, &principal, reuseCurvatures);
        }
        if (!reuseCurvatures)
            this->SizingCache->StoreCurvatures(cgalMesh->surface, principal, iccRings, iccRadius, {}, {});
        this->FillUncappedSizeHistogram(uncappedSizes);

        if (this->HistogramOnly)
        {
            output->Initialize();
            this->HistogramSizes = vtkSmartPointer<vtkDoubleArray>::New();
            this->HistogramSizes->SetNumberOfTuples(cgalMesh->surface.number_of_vertices());
            vtkIdType i = 0;
            for (auto v : cgalMesh->surface.vertices())
                this->HistogramSizes->SetValue(i++, sizingStorage->at(v, cgalMesh->surface));
            return 1;
        }

        if (this->CheckAbort())
        {
            return 0;
        }

        auto featureEdges = get(CGAL::edge_is_feature, cgalMesh->surface);
        if (this->EnableWallRemesh)
        {
            // Pinned opening vertices. protect_constraints alone only blocks split/collapse of the
            // border edges; an incident wall edge can still collapse and delete the opening vertex.
            // vertex_is_constrained_map keeps that vertex and skips projection. Refreshed each
            // iteration because remesh inserts vertices (new ones default to unpinned).
            auto pinnedOpening =
                cgalMesh->surface.add_property_map<CGAL_Surface::Vertex_index, bool>(
                    "v:vespa_pin_opening", false).first;
            auto pinOpeningBoundary = [&]() {
                for (CGAL_Surface::Vertex_index v : cgalMesh->surface.vertices())
                {
                    boost::put(pinnedOpening, v, false);
                }
                for (CGAL_Surface::Edge_index e : cgalMesh->surface.edges())
                {
                    boost::put(featureEdges, e, false);
                }
                if (!this->RemeshProtectConstraints)
                {
                    return;
                }
                for (CGAL_Surface::Halfedge_index h : cgalMesh->surface.halfedges())
                {
                    if (!cgalMesh->surface.is_border(h))
                    {
                        continue;
                    }
                    boost::put(pinnedOpening, cgalMesh->surface.target(h), true);
                    boost::put(featureEdges, cgalMesh->surface.edge(h), true);
                }
            };

            SizingTy& sizing = *sizingStorage;
            auto wallPatchIds = cgalMesh->surface.add_property_map<CGAL_Surface::Face_index,
                std::size_t>("f:vespa_wall_patch", 0).first;
            pmp::connected_components(cgalMesh->surface, wallPatchIds);
            const auto remeshNp = [&](unsigned int iteration_count) {
                return pmp::parameters::number_of_iterations(iteration_count)
                    .number_of_relaxation_steps(static_cast<unsigned int>(this->NumberOfRelaxationSteps))
                    .protect_constraints(this->RemeshProtectConstraints)
                    .collapse_constraints(this->RemeshCollapseConstraints)
                    // Relax would slide opening vertices along the border. Protect means frozen.
                    .relax_constraints(this->RemeshProtectConstraints ? false
                                                                     : this->RemeshRelaxConstraints)
                    .do_split(true)
                    .do_collapse(true)
                    .do_flip(true)
                    .do_project(this->RemeshDoProject)
                    .edge_is_constrained_map(featureEdges)
                    .vertex_is_constrained_map(pinnedOpening);
            };

            const unsigned int remeshIterations = static_cast<unsigned int>(this->NumberOfIterations);
            const bool doCap = this->EnableCapRemesh;
            // Wall remesh occupies [wallStart, wallEnd); cap/export take the rest.
            const double wallStart = 0.15;
            const double wallEnd = doCap ? 0.62 : 0.90;

            // After isotropic_remeshing, Surface_mesh keeps removed v/e/f as garbage. A second
            // remesh (especially after recompute_curvature) on that uncompacted mesh can hang for
            // minutes while the same sizing on a fresh VTK→CGAL mesh finishes in seconds. Compact
            // before/after remesh and before recompute. Details: README.md §3.
            auto collectGarbageIfNeeded = [&]() {
                if (cgalMesh->surface.has_garbage())
                {
                    cgalMesh->surface.collect_garbage();
                }
            };

            for (unsigned int iter = 0; iter < remeshIterations; ++iter)
            {
                char msg[96];
                std::snprintf(msg, sizeof(msg), "Wall remesh %u/%u", iter + 1u, remeshIterations);
                const double frac = wallStart +
                    (wallEnd - wallStart) * (static_cast<double>(iter) /
                        static_cast<double>((std::max)(1u, remeshIterations)));
                reportProgress(frac, msg);

                if (this->RemeshRecomputeCurvatureEachIteration && iter > 0)
                {
                    step = "Wall curvature " + std::to_string(iter + 1) + "/" +
                        std::to_string(remeshIterations);
                    collectGarbageIfNeeded();
                    RemeshPhaseTimer curvatureTimer("Endpoint wall curvature " + std::to_string(iter + 1));
                    sizing.recompute_curvature(cgalMesh->surface);
                }
                step = "Wall remesh " + std::to_string(iter + 1) + "/" +
                    std::to_string(remeshIterations);
                collectGarbageIfNeeded();
                pinOpeningBoundary();
                RemeshPhaseTimer timer("Endpoint wall remesh " + std::to_string(iter + 1));
                RunIsotropicRemesh(cgalMesh->surface.faces(), sizing, cgalMesh->surface,
                    remeshNp(1).face_patch_map(wallPatchIds), this->RemeshDoProject,
                    "Endpoint wall remesh " + std::to_string(iter + 1));
                {
                    RemeshPhaseTimer garbageTimer("Endpoint wall remesh " + std::to_string(iter + 1) + " / garbage collection");
                    collectGarbageIfNeeded();
                }

                if (this->CheckAbort())
                {
                    return 0;
                }
            }
            reportProgress(wallEnd, "Wall remesh done");
        }

        // === Phase 2: Hole fill (FairingContinuity=0) + Cap remesh ===
        if (this->EnableCapRemesh)
        {
            // Reset feature edges after wall remesh (new edges default to false already,
            // but be explicit for safety).
            for (CGAL_Surface::Edge_index e : cgalMesh->surface.edges())
            {
                boost::put(featureEdges, e, false);
            }

            // Collect one representative border halfedge per open boundary loop.
            std::vector<CGAL_Surface::Halfedge_index> holeStarters;
            {
                std::set<CGAL_Surface::Halfedge_index> visited;
                for (CGAL_Surface::Halfedge_index h : cgalMesh->surface.halfedges())
                {
                    if (cgalMesh->surface.is_border(h) && visited.find(h) == visited.end())
                    {
                        holeStarters.push_back(h);
                        CGAL_Surface::Halfedge_index cur = h;
                        do
                        {
                            visited.insert(cur);
                            cur = cgalMesh->surface.next(cur);
                        } while (cur != h);
                    }
                }
            }

            if (!holeStarters.empty())
            {
                std::vector<CGAL_Surface::Face_index> allCapFaces;
                std::vector<CGAL_Surface::Vertex_index> allCapVertices;
                auto capFaceTagMap = cgalMesh->surface
                    .add_property_map<CGAL_Surface::Face_index, int>(
                        "f:vespa_cap_idx", 0)
                        .first;

                const std::size_t nHoles = holeStarters.size();
                for (std::size_t hi = 0; hi < nHoles; ++hi)
                {
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "Filling hole %zu/%zu", hi + 1, nHoles);
                    reportProgress(
                        0.62 + 0.08 * (static_cast<double>(hi) / static_cast<double>((std::max)(std::size_t{ 1 }, nHoles))),
                        msg);

                    std::vector<CGAL_Surface::Face_index> hf;
                    std::vector<CGAL_Surface::Vertex_index> hv;
                    step = "Fill hole " + std::to_string(hi + 1) + "/" + std::to_string(nHoles);
                    RemeshPhaseTimer fillTimer("Endpoint " + step);
                    pmp::triangulate_refine_and_fair_hole(
                        cgalMesh->surface, holeStarters[hi],
                        std::back_inserter(hf),
                        std::back_inserter(hv),
                        pmp::parameters::fairing_continuity(0u));
                    allCapFaces.insert(allCapFaces.end(), hf.begin(), hf.end());
                    allCapVertices.insert(allCapVertices.end(), hv.begin(), hv.end());
                    const int holeId = static_cast<int>(hi + 1);
                    for (CGAL_Surface::Face_index f : hf)
                    {
                        put(capFaceTagMap, f, holeId);
                    }

                    if (this->CheckAbort())
                    {
                        return 0;
                    }
                }

                if (!allCapFaces.empty())
                {
                    std::vector<CGAL_Surface::Face_index> capFaceList;
                    // With wall remesh disabled, cap work must preserve the entire wall,
                    // including seam connectivity and positions, regardless of the cap toggle.
                    if (this->CapRemeshProtectConstraints || !this->EnableWallRemesh)
                    {
                        step = "Remesh protected caps";
                        reportProgress(0.72, "Remeshing protected caps");
                        capFaceList = RemeshProtectedCaps(
                            cgalMesh->surface, allCapFaces, capFaceTagMap, this);
                    }
                    else
                    {
                        // Build cap face index set (used for seam marking and sizing field).
                        std::unordered_set<std::size_t> capFaceIdx;
                        capFaceIdx.reserve(allCapFaces.size());
                        for (CGAL_Surface::Face_index f : allCapFaces)
                        {
                            capFaceIdx.insert(static_cast<std::size_t>(f));
                        }

                        // Mark seam edges (wall ↔ cap boundary) as constrained so that
                        // protect_constraints keeps the cap stitched to the wall mesh.
                        for (CGAL_Surface::Edge_index e : cgalMesh->surface.edges())
                        {
                            const CGAL_Surface::Halfedge_index h0 = cgalMesh->surface.halfedge(e);
                            const CGAL_Surface::Halfedge_index h1 = cgalMesh->surface.opposite(h0);
                            const bool f0Cap = capFaceIdx.count(
                                static_cast<std::size_t>(cgalMesh->surface.face(h0))) > 0;
                            const bool f1Cap = capFaceIdx.count(
                                static_cast<std::size_t>(cgalMesh->surface.face(h1))) > 0;
                            boost::put(featureEdges, e, f0Cap != f1Cap);
                        }

                        // Expansion sizing field: seam size = adjacent wall edge length,
                        // grows by CapExpansionRatio per BFS hop into the cap interior.
                        CapExpansionSizingField capSizing(
                            cgalMesh->surface, capFaceIdx, this->CapExpansionRatio);

                        const unsigned int capIters =
                            static_cast<unsigned int>(this->CapNumberOfIterations);
                        const double capStart = 0.72;
                        const double capEnd = 0.94;

                        // Named-parameter builder (always single iteration, loops managed below).
                        const auto capNp = [&]() {
                            return pmp::parameters::number_of_iterations(1u)
                                .number_of_relaxation_steps(
                                    static_cast<unsigned int>(this->CapNumberOfRelaxationSteps))
                                .protect_constraints(this->CapRemeshProtectConstraints)
                                .do_split(true)
                                .do_collapse(true)
                                .do_flip(true)
                                .do_project(this->RemeshDoProject)
                                .edge_is_constrained_map(featureEdges);
                        };

                        // Same Surface_mesh garbage issue as wall multi-iter remesh (README §3).
                        auto collectGarbageIfNeededCap = [&]() {
                            if (cgalMesh->surface.has_garbage())
                            {
                                cgalMesh->surface.collect_garbage();
                            }
                        };

                        for (unsigned int pass = 0; pass < capIters; ++pass)
                        {
                            char msg[96];
                            std::snprintf(
                                msg, sizeof(msg), "Cap remesh %u/%u", pass + 1u, capIters);
                            const double frac = capStart +
                                (capEnd - capStart) * (static_cast<double>(pass) /
                                    static_cast<double>((std::max)(1u, capIters)));
                            reportProgress(frac, msg);

                            step = "Cap remesh " + std::to_string(pass + 1) + "/" +
                                std::to_string(capIters);
                            collectGarbageIfNeededCap();
                            if (pass == 0)
                            {
                                RunIsotropicRemesh(allCapFaces, capSizing, cgalMesh->surface,
                                    capNp(), this->RemeshDoProject);
                            }
                            else
                            {
                                if (this->CapRefineSizingField)
                                {
                                    step = "Cap sizing " + std::to_string(pass + 1) + "/" +
                                        std::to_string(capIters);
                                    capSizing.recompute(cgalMesh->surface);
                                    step = "Cap remesh " + std::to_string(pass + 1) + "/" +
                                        std::to_string(capIters);
                                }
                                auto currentCapFaces = capSizing.collectCapFaces(cgalMesh->surface);
                                RunIsotropicRemesh(currentCapFaces, capSizing, cgalMesh->surface,
                                    capNp(), this->RemeshDoProject);
                            }
                            collectGarbageIfNeededCap();

                            if (this->CheckAbort())
                            {
                                return 0;
                            }
                        }

                        capFaceList = capSizing.collectCapFaces(cgalMesh->surface);
                    }

                    step = "Tag cap regions";
                    reportProgress(0.95, "Tagging cap regions");

                    // Tag each disconnected cap patch with ids 1..n (multiple holes),
                    // ordered by total cap area descending (largest patch → 1).
                    // Union remeshed cap faces with any faces still carrying the
                    // fill-time hole id (survives when remesh does not replace a face).
                    {
                        std::unordered_set<std::size_t> seen;
                        seen.reserve(capFaceList.size() + 8);
                        for (CGAL_Surface::Face_index f : capFaceList)
                        {
                            seen.insert(static_cast<std::size_t>(f));
                        }
                        for (CGAL_Surface::Face_index f : cgalMesh->surface.faces())
                        {
                            if (get(capFaceTagMap, f) <= 0)
                            {
                                continue;
                            }
                            const std::size_t fi = static_cast<std::size_t>(f);
                            if (seen.insert(fi).second)
                            {
                                capFaceList.push_back(f);
                            }
                        }
                    }
                    std::unordered_set<std::size_t> capFaceSetForCC;
                    capFaceSetForCC.reserve(capFaceList.size());
                    for (CGAL_Surface::Face_index f : capFaceList)
                    {
                        capFaceSetForCC.insert(static_cast<std::size_t>(f));
                    }
                    std::unordered_set<std::size_t> visitedCapFace;
                    visitedCapFace.reserve(capFaceList.size());
                    int componentId = 0;
                    for (CGAL_Surface::Face_index f : capFaceList)
                    {
                        const std::size_t fi = static_cast<std::size_t>(f);
                        if (visitedCapFace.count(fi) > 0)
                        {
                            continue;
                        }
                        ++componentId;
                        std::queue<CGAL_Surface::Face_index> fq;
                        visitedCapFace.insert(fi);
                        fq.push(f);
                        while (!fq.empty())
                        {
                            const CGAL_Surface::Face_index cf = fq.front();
                            fq.pop();
                            put(capFaceTagMap, cf, componentId);
                            for (CGAL_Surface::Halfedge_index h :
                                CGAL::halfedges_around_face(
                                    cgalMesh->surface.halfedge(cf), cgalMesh->surface))
                            {
                                const CGAL_Surface::Halfedge_index hop =
                                    cgalMesh->surface.opposite(h);
                                const CGAL_Surface::Face_index adj =
                                    cgalMesh->surface.face(hop);
                                if (adj == CGAL_Surface::null_face())
                                {
                                    continue;
                                }
                                const std::size_t ai = static_cast<std::size_t>(adj);
                                if (capFaceSetForCC.count(ai) == 0 ||
                                    visitedCapFace.count(ai) > 0)
                                {
                                    continue;
                                }
                                visitedCapFace.insert(ai);
                                fq.push(adj);
                            }
                        }
                    }

                    // Remap component ids 1..n by total cap area (largest → 1).
                    if (componentId > 0)
                    {
                        const auto triangleArea = [](const CGAL_Surface& sm,
                                                      CGAL_Surface::Face_index f) -> double {
                            CGAL_Surface::Halfedge_index h = sm.halfedge(f);
                            const CGAL_Surface::Point& pa = sm.point(sm.source(h));
                            h = sm.next(h);
                            const CGAL_Surface::Point& pb = sm.point(sm.source(h));
                            h = sm.next(h);
                            const CGAL_Surface::Point& pc = sm.point(sm.source(h));
                            const double sq =
                                CGAL::to_double(CGAL::squared_area(pa, pb, pc));
                            return std::sqrt((std::max)(0.0, sq));
                        };

                        std::vector<double> areaByComp(
                            static_cast<std::size_t>(componentId + 1), 0.0);
                        for (CGAL_Surface::Face_index f : capFaceList)
                        {
                            const int tid = get(capFaceTagMap, f);
                            if (tid > 0 && tid <= componentId)
                            {
                                areaByComp[static_cast<std::size_t>(tid)] +=
                                    triangleArea(cgalMesh->surface, f);
                            }
                        }

                        std::vector<int> order(static_cast<std::size_t>(componentId));
                        for (int i = 0; i < componentId; ++i)
                        {
                            order[static_cast<std::size_t>(i)] = i + 1;
                        }
                        std::sort(order.begin(), order.end(),
                            [&](int a, int b) {
                                return areaByComp[static_cast<std::size_t>(a)] >
                                    areaByComp[static_cast<std::size_t>(b)];
                            });

                        std::vector<int> remap(
                            static_cast<std::size_t>(componentId + 1), 0);
                        for (int newId = 0; newId < componentId; ++newId)
                        {
                            remap[static_cast<std::size_t>(
                                order[static_cast<std::size_t>(newId)])] = newId + 1;
                        }

                        for (CGAL_Surface::Face_index f : capFaceList)
                        {
                            const int tid = get(capFaceTagMap, f);
                            if (tid > 0 && tid <= componentId)
                            {
                                put(capFaceTagMap, f, remap[static_cast<std::size_t>(tid)]);
                            }
                        }
                    }
                }
            }
        }
        step = "Write remeshed surface";
        this->SetProgressText("Writing output");
        this->UpdateProgress(0.97);

        // Cap-only work preserves the input wall coordinates without float down-casting.
        const int pointDataType = this->EnableWallRemesh ? VTK_FLOAT
                                                       : patchIn->GetPoints()->GetDataType();
        if (!WriteRemeshSurface(cgalMesh->surface, output, pointDataType))
        {
            throw std::runtime_error("toVTK returned false");
        }
        step = "Transfer input attributes";
        {
            RemeshPhaseTimer timer("Endpoint attribute transfer");
            this->interpolateAttributes(patchIn, output);
        }

        step = "Write EndpointIndex";

        // Always write cell/point "EndpointIndex" for downstream vascular filters.
        // Do not reuse EndpointIndexArrayName here: that picker is for INPUT cull only, and
        // ArrayListDomain often substitutes the first cell array (e.g. STLSolidLabeling) when
        // EnableEndpointCull is OFF — so the output would never contain an array named EndpointIndex.
        // interpolateAttributes only copies arrays that already exist on patchIn; a raw wall has none.
        {
            const char* const epOutName = "EndpointIndex";
            const auto capFaceTagOpt =
                cgalMesh->surface.property_map<CGAL_Surface::Face_index, int>("f:vespa_cap_idx");
            const auto capIntPtOpt = cgalMesh->surface.property_map<CGAL_Surface::Vertex_index, bool>(
                "v:vespa_cap_is_interior");

            vtkIntArray* cellArr = EnsureNamedIntArray(
                output->GetCellData(), epOutName, output->GetNumberOfCells(), -1);
            vtkIdType nTaggedCells = 0;
            if (cellArr && capFaceTagOpt.has_value())
            {
                vtkIdType cid = 0;
                const vtkIdType nCells = cellArr->GetNumberOfTuples();
                for (CGAL_Surface::Face_index f : cgalMesh->surface.faces())
                {
                    if (cid >= nCells)
                    {
                        break;
                    }
                    const int capTag = get(*capFaceTagOpt, f);
                    if (capTag > 0)
                    {
                        cellArr->SetValue(cid, capTag);
                        ++nTaggedCells;
                    }
                    ++cid;
                }
            }
            if (capFaceTagOpt.has_value() && nTaggedCells == 0)
            {
                vtkWarningMacro("Cap remesh produced no EndpointIndex-tagged fill faces; "
                    "filled patches may be missing from the output array.");
            }

            // Point data: interior cap only; seam stays -1 / interpolated wall value so wall
            // triangles that share the loop are not pulled into cap partitions.
            vtkIntArray* ptArr = EnsureNamedIntArray(
                output->GetPointData(), epOutName, output->GetNumberOfPoints(), -1);
            if (ptArr && capFaceTagOpt.has_value() && capIntPtOpt.has_value())
            {
                vtkIdType pid = 0;
                const vtkIdType nPts = ptArr->GetNumberOfTuples();
                for (CGAL_Surface::Vertex_index v : cgalMesh->surface.vertices())
                {
                    if (pid >= nPts)
                    {
                        break;
                    }
                    if (get(*capIntPtOpt, v))
                    {
                        int capTag = 0;
                        for (CGAL_Surface::Halfedge_index h :
                            CGAL::halfedges_around_target(v, cgalMesh->surface))
                        {
                            const CGAL_Surface::Face_index f = cgalMesh->surface.face(h);
                            if (f == CGAL_Surface::null_face())
                            {
                                continue;
                            }
                            const int tid = get(*capFaceTagOpt, f);
                            if (tid > 0)
                            {
                                capTag = tid;
                                break;
                            }
                        }
                        if (capTag > 0)
                        {
                            ptArr->SetValue(pid, capTag);
                        }
                    }
                    ++pid;
                }
            }
        }

        // Target size vs realized incident edge lengths on remeshed vertices (point data).
        step = "Export sizing debug";
        ExportSizingLengthMismatchDebug(cgalMesh->surface, output);

        this->SetProgressText("Done");
        this->UpdateProgress(1.0);
    }
    catch (const std::exception& e)
    {
        vtkErrorMacro("" << step.c_str() << ": " << e.what());
        output->Initialize();
        return 0;
    }
    catch (...)
    {
        vtkErrorMacro("" << step.c_str() << ": unknown C++ exception");
        output->Initialize();
        return 0;
    }

    return 1;
}
