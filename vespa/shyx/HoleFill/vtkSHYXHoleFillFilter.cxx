#include "vtkSHYXHoleFillFilter.h"

#include "vtkCGALHelper.h"
#include <vtkDataArraySelection.h>
#include <vtkMath.h>

#include <vtkAlgorithmOutput.h>
#include <vtkDataSet.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkPointData.h>
#include <vtkUnsignedCharArray.h>
#include <vtkIdList.h>
#include <vtkPoints.h>
#include <vtkStaticCleanPolyData.h>
#include <vtkStaticCellLinks.h>
#include <vtkWeakPointer.h>
#include <vtkSMPTools.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkExtractSelection.h>
#include <vtkGeometryFilter.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPolyData.h>
#include <vtkSelection.h>
#include <vtkSmartPointer.h>
#include <vtkThreshold.h>
#include <vtkTriangleFilter.h>

#include <CGAL/Polygon_mesh_processing/border.h>
#include <CGAL/boost/graph/Euler_operations.h>
#include <CGAL/Polygon_mesh_processing/orient_polygon_soup.h>
#include <CGAL/Polygon_mesh_processing/polygon_soup_to_polygon_mesh.h>
#include <CGAL/Polygon_mesh_processing/repair_polygon_soup.h>
#include <CGAL/Polygon_mesh_processing/triangulate_hole.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <exception>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

vtkStandardNewMacro(vtkSHYXHoleFillFilter);

namespace pmp = CGAL::Polygon_mesh_processing;

namespace
{

using Graph_halfedge = boost::graph_traits<CGAL_Surface>::halfedge_descriptor;

vtkSmartPointer<vtkPolyData> ForceDataSetToPolyData(vtkDataSet* ds)
{
  if (!ds)
  {
    return nullptr;
  }
  if (auto* pd = vtkPolyData::SafeDownCast(ds))
  {
    return pd;
  }

  vtkNew<vtkGeometryFilter> geometry;
  geometry->SetInputData(ds);
  geometry->Update();
  vtkPolyData* out = geometry->GetOutput();
  if (!out)
  {
    return nullptr;
  }

  vtkSmartPointer<vtkPolyData> copy = vtkSmartPointer<vtkPolyData>::New();
  copy->ShallowCopy(out);
  return copy;
}

/** Same extract-then-invert-insidedness pipeline as vtkCGALPatchFilling (original cell/point ids). */
vtkSmartPointer<vtkPolyData> RemoveSelection(vtkPolyData* mesh, vtkSelection* sel)
{
  if (!mesh)
  {
    return nullptr;
  }
  if (!sel || sel->GetNumberOfNodes() == 0)
  {
    return mesh;
  }

  vtkNew<vtkExtractSelection> extractSelection;
  extractSelection->SetInputData(0, mesh);
  extractSelection->SetInputData(1, sel);
  extractSelection->PreserveTopologyOn();
  vtkNew<vtkThreshold> threshold;
  threshold->SetInputConnection(extractSelection->GetOutputPort());
  threshold->SetInputArrayToProcess(
    0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_POINTS_THEN_CELLS, "vtkInsidedness");
  threshold->SetUpperThreshold(0.5);
  vtkNew<vtkDataSetSurfaceFilter> surface;
  surface->SetInputConnection(threshold->GetOutputPort());
  vtkNew<vtkTriangleFilter> tri;
  tri->SetInputConnection(surface->GetOutputPort());
  tri->Update();
  vtkPolyData* out = vtkPolyData::SafeDownCast(tri->GetOutput(0));
  if (!out)
  {
    return nullptr;
  }
  vtkSmartPointer<vtkPolyData> copy = vtkSmartPointer<vtkPolyData>::New();
  copy->ShallowCopy(out);
  return copy;
}

bool SoupOrientRepairToSurface(vtkPolyData* vtkMesh, vtkCGALHelper::Vespa_surface* cgalMesh,
  std::size_t* soupPtsAfter, std::size_t* soupFacesAfter, std::string* err)
{
  vtkCGALHelper::Vespa_soup soup;
  vtkCGALHelper::toCGAL(vtkMesh, &soup);
  try
  {
    (void)pmp::orient_polygon_soup(soup.points, soup.faces);
    pmp::repair_polygon_soup(soup.points, soup.faces);
    if (soupPtsAfter)
    {
      *soupPtsAfter = soup.points.size();
    }
    if (soupFacesAfter)
    {
      *soupFacesAfter = soup.faces.size();
    }
    if (!pmp::is_polygon_soup_a_polygon_mesh(soup.faces))
    {
      if (err)
      {
        *err = "polygon soup is not a polygon mesh after orient/repair_polygon_soup "
               "(non-manifold or inconsistent faces). Use SHYX Mesh Checker.";
      }
      return false;
    }
    pmp::polygon_soup_to_polygon_mesh(soup.points, soup.faces, cgalMesh->surface);
    cgalMesh->coords = get(CGAL::vertex_point, cgalMesh->surface);
  }
  catch (const std::exception& e)
  {
    if (err)
    {
      *err = e.what();
    }
    return false;
  }
  return true;
}

// Describe the prepared CGAL boundary, so discovery and filling use identical topology.
struct Opening
{
  Graph_halfedge Halfedge;
  std::string Name;
  double Area = 0.0;
  double Center[3] = {};
  double Normal[3] = {};
  double Radius = 0.0;
  std::size_t PointCount = 0;
};

struct PreparedSurface
{
  vtkSmartPointer<vtkPolyData> Mesh;
  vtkSmartPointer<vtkStaticCellLinks> Links;
  std::vector<Opening> Openings;
  std::vector<std::vector<vtkIdType>> RimVertices;
};

Opening DescribePoints(std::vector<std::array<double, 3>> points)
{
  Opening result;
  // Exact welding treats -0 and +0 as equal; keys must do so as well.
  for (auto& point : points) { for (double& value : point) { if (value == 0.0) { value = 0.0; } } }
  // Canonical starting vertex makes numeric accumulation independent of the
  // boundary enumerator's starting halfedge (including large world coordinates).
  std::rotate(points.begin(),std::min_element(points.begin(),points.end()),points.end());
  result.PointCount = points.size();
  // Subtract a local origin before summing to avoid cancellation far from the origin.
  for (const auto& p : points)
  {
    for (int a = 0; a < 3; ++a)
    {
      result.Center[a] += (p[a] - points.front()[a]) / points.size();
    }
  }
  for (int a = 0; a < 3; ++a)
  {
    result.Center[a] += points.front()[a];
  }
  for (std::size_t i = 0; i < points.size(); ++i)
  {
    double u[3], v[3], cross[3];
    for (int a = 0; a < 3; ++a)
    {
      u[a] = points[i][a] - result.Center[a];
      v[a] = points[(i + 1) % points.size()][a] - result.Center[a];
    }
    vtkMath::Cross(u, v, cross);
    for (int a = 0; a < 3; ++a)
    {
      // Border orientation is the orientation of the missing closing patch.
      result.Normal[a] += cross[a];
    }
    result.Radius = std::max(result.Radius, vtkMath::Norm(u));
  }
  result.Area = 0.5 * vtkMath::Normalize(result.Normal);
  // Geometry-based keys survive area sorting and avoid reusing checks on a different rim.
  std::sort(points.begin(), points.end());
  std::ostringstream signature;
  signature.imbue(std::locale::classic());
  signature << std::setprecision(17);
  for (const auto& p : points)
  {
    signature << p[0] << ',' << p[1] << ',' << p[2] << ';';
  }
  std::uint64_t hash = 14695981039346656037ull;
  for (unsigned char c : signature.str())
  {
    hash = (hash ^ c) * 1099511628211ull;
  }
  std::ostringstream name;
  name << "Opening " << std::hex << hash;
  result.Name = name.str();
  return result;
}

Opening DescribeOpening(const CGAL_Surface& surface, Graph_halfedge first)
{
  std::vector<std::array<double, 3>> points;
  auto h = first;
  do
  {
    const auto& p = surface.point(surface.source(h));
    points.push_back({ CGAL::to_double(p.x()), CGAL::to_double(p.y()), CGAL::to_double(p.z()) });
    h = surface.next(h);
  } while (h != first);
  auto result = DescribePoints(std::move(points));
  result.Halfedge = first;
  return result;
}

// Preview only: avoid constructing and exporting a complete CGAL Surface_mesh.
// Accept only consistently oriented, duplicate-free triangles after exact welding.
// Ambiguous topology takes the original CGAL repair path instead.
bool CollectFastOpenings(vtkPolyData* input, bool repair, std::vector<Opening>& openings,
  PreparedSurface* prepared = nullptr, bool describeOpenings = true)
{
  if (!input->GetPolys() || input->GetNumberOfPolys() != input->GetNumberOfCells() ||
      input->GetPolys()->GetMaxCellSize() != 3) { return false; }
  vtkNew<vtkPolyData> geometry;
  geometry->SetPoints(input->GetPoints());
  geometry->SetPolys(input->GetPolys());
  vtkNew<vtkStaticCleanPolyData> clean;
  vtkPolyData* mesh = geometry;
  if (repair)
  {
    clean->SetInputData(geometry);
    clean->ToleranceIsAbsoluteOn();
    clean->SetAbsoluteTolerance(0.0);
    clean->AveragePointDataOff();
    clean->Update();
    mesh = clean->GetOutput();
    if (mesh->GetNumberOfPolys() != input->GetNumberOfPolys()) { return false; }
  }
  vtkCellArray* polys = mesh->GetPolys();
  const vtkIdType count = polys->GetNumberOfCells();
  struct Edge { vtkIdType Source, Target; };
  std::vector<Edge> edges(static_cast<std::size_t>(count) * 3);
  std::atomic<bool> valid{true};
  {
    std::vector<std::array<vtkIdType, 3>> faces(static_cast<std::size_t>(count));
    vtkSMPTools::For(0, count, [&](vtkIdType begin, vtkIdType end) {
      for (vtkIdType c = begin; c < end; ++c)
      {
        if (polys->GetCellSize(c) != 3) { valid.store(false, std::memory_order_relaxed); continue; }
        vtkIdType ids[3], size;
        // This overload copies into caller-owned storage and is thread-safe
        // for both 32-bit and 64-bit vtkCellArray storage.
        polys->GetCellAtId(c, size, ids);
        if (ids[0] == ids[1] || ids[1] == ids[2] || ids[2] == ids[0])
        { valid.store(false, std::memory_order_relaxed); continue; }
        for (int v = 0; v < 3; ++v) { edges[3*c+v] = {ids[v], ids[(v+1)%3]}; }
        auto& face = faces[static_cast<std::size_t>(c)];
        face = {ids[0],ids[1],ids[2]};
        std::sort(face.begin(),face.end());
      }
    });
    if (!valid.load(std::memory_order_relaxed)) { return false; }
    vtkSMPTools::Sort(faces.begin(),faces.end());
    if (std::adjacent_find(faces.begin(),faces.end()) != faces.end()) { return false; }
  }
  auto key = [](const Edge& edge) { return std::minmax(edge.Source,edge.Target); };
  vtkSMPTools::Sort(edges.begin(),edges.end(),[&](const Edge& a,const Edge& b) { return key(a)<key(b); });
  std::unordered_map<vtkIdType,vtkIdType> next;
  std::unordered_set<vtkIdType> incoming;
  for (std::size_t i = 0; i < edges.size();)
  {
    std::size_t end = i + 1;
    while (end < edges.size() && key(edges[end]) == key(edges[i])) { ++end; }
    if (end-i == 1)
    {
      // Reverse the incident face edge to follow the missing closing patch.
      if (!next.emplace(edges[i].Target,edges[i].Source).second ||
          !incoming.insert(edges[i].Source).second) { return false; }
    }
    else if (end-i != 2 || edges[i].Source != edges[i+1].Target || edges[i].Target != edges[i+1].Source)
    { return false; }
    i = end;
  }
  if (!describeOpenings) { next.clear(); } // Selection-only mode never enumerates other openings.
  std::vector<std::vector<std::array<double,3>>> loops;
  std::vector<std::vector<vtkIdType>> rimVertices;
  while (!next.empty())
  {
    const vtkIdType first = next.begin()->first;
    vtkIdType current = first;
    std::vector<std::array<double,3>> points;
    std::vector<vtkIdType> vertices;
    do
    {
      auto it = next.find(current);
      if (it == next.end()) { return false; }
      std::array<double,3> p;
      mesh->GetPoint(current,p.data());
      points.push_back(p);
      if (prepared) { vertices.push_back(current); }
      current = it->second;
      next.erase(it);
    } while (current != first);
    if (points.size()<3) { return false; }
    loops.push_back(std::move(points));
    if (prepared) { rimVertices.push_back(std::move(vertices)); }
  }
  openings.resize(loops.size());
  vtkSMPTools::For(0,static_cast<vtkIdType>(loops.size()),[&](vtkIdType begin,vtkIdType end) {
    for (vtkIdType i = begin; i < end; ++i)
    { openings[i] = DescribePoints(std::move(loops[i])); }
  });
  if (prepared)
  {
    prepared->Mesh = vtkSmartPointer<vtkPolyData>::New();
    prepared->Mesh->ShallowCopy(mesh);
    prepared->Openings = openings;
    prepared->RimVertices = std::move(rimVertices);
    prepared->Links = vtkSmartPointer<vtkStaticCellLinks>::New();
    prepared->Links->SetDataSet(prepared->Mesh);
    prepared->Links->BuildLinks();
  }
  return true;
}

vtkSmartPointer<vtkUnsignedCharArray> SelectionMask(vtkPolyData* mesh, vtkSelection* selection)
{
  vtkNew<vtkUnsignedCharArray> mask;
  mask->SetName("__SHYX_selected_patch");
  mask->SetNumberOfTuples(mesh->GetNumberOfCells());
  mask->FillValue(0);
  if (!selection || selection->GetNumberOfNodes() == 0) { return mask; }
  vtkNew<vtkExtractSelection> extract;
  extract->SetInputData(0, mesh);
  extract->SetInputData(1, selection);
  extract->PreserveTopologyOn(); extract->Update();
  auto* result = vtkDataSet::SafeDownCast(extract->GetOutputDataObject(0));
  if (!result) { return nullptr; }
  auto* points = result->GetPointData()->GetArray("vtkInsidedness");
  auto* cells = result->GetCellData()->GetArray("vtkInsidedness");
  vtkNew<vtkIdList> ids;
  for (vtkIdType c = 0; c < mesh->GetNumberOfCells(); ++c)
  {
    bool remove = false;
    if (points)
    {
      mesh->GetCellPoints(c, ids);
      for (vtkIdType i = 0; i < ids->GetNumberOfIds(); ++i)
      { remove |= points->GetComponent(ids->GetId(i), 0) > 0.5; }
    }
    else if (cells) { remove = cells->GetComponent(c, 0) > 0.5; }
    mask->SetValue(c, remove);
  }
  return mask;
}

// Preserve pre-existing boundaries while replacing only selected faces. On the
// local path, only boundaries of the small support neighborhood are inspected.
bool ReplaceSelectedFaces(CGAL_Surface& surface, const std::vector<Graph_Faces>& selected,
  int continuity, std::vector<Graph_Faces>& patchFaces, bool& fairingOk)
{
  surface.set_recycle_garbage(false);
  std::unordered_set<Graph_Faces> selectedSet(selected.begin(), selected.end());
  std::vector<Graph_halfedge> oldRims;
  pmp::extract_boundary_cycles(surface, std::back_inserter(oldRims));
  std::unordered_set<std::size_t> untouched;
  std::vector<Graph_Faces> caps;
  for (auto rim : oldRims)
  {
    bool touchesSelection = false;
    for (auto h : CGAL::halfedges_around_face(rim, surface))
    { touchesSelection |= selectedSet.count(surface.face(surface.opposite(h))) != 0; }
    if (touchesSelection)
    {
      pmp::triangulate_hole(surface, rim,
        pmp::parameters::face_output_iterator(std::back_inserter(caps)));
      if (surface.is_border(rim)) { return false; }
    }
    else
    {
      for (auto h : CGAL::halfedges_around_face(rim, surface)) { untouched.insert(h.idx()); }
    }
  }
  for (auto face : selected) { CGAL::Euler::remove_face(surface.halfedge(face), surface); }
  std::vector<Graph_halfedge> rims;
  pmp::extract_boundary_cycles(surface, std::back_inserter(rims));
  std::vector<Graph_Verts> patchVertices;
  for (auto rim : rims)
  {
    bool old = false;
    for (auto h : CGAL::halfedges_around_face(rim, surface)) { old |= untouched.count(h.idx()) != 0; }
    if (old) { continue; }
    fairingOk &= std::get<0>(pmp::triangulate_refine_and_fair_hole(surface, rim,
      pmp::parameters::fairing_continuity(continuity)
        .face_output_iterator(std::back_inserter(patchFaces))
        .vertex_output_iterator(std::back_inserter(patchVertices))));
  }
  for (auto cap : caps) { CGAL::Euler::remove_face(surface.halfedge(cap), surface); }
  return true;
}

// Repair may renumber vertices/cells. Carry the selection through triangulation,
// then match only selected coordinate triples instead of storing every input face.
bool FillSelectedFallback(vtkPolyData* mesh, vtkUnsignedCharArray* mask, bool repair,
  int continuity, vtkPolyData* output, bool& fairingOk)
{
  vtkNew<vtkPolyData> tagged; tagged->ShallowCopy(mesh); tagged->GetCellData()->AddArray(mask);
  vtkNew<vtkTriangleFilter> tri; tri->SetInputData(tagged);
  tri->PassLinesOff(); tri->PassVertsOff(); tri->Update();
  auto* triangles = tri->GetOutput();
  auto* selectedMask = triangles->GetCellData()->GetArray(mask->GetName());
  using Key = std::array<std::array<double,3>,3>;
  auto canonical = [](Key key) { std::sort(key.begin(), key.end()); return key; };
  auto vtkKey = [&](vtkIdType cell) {
    vtkIdType ids[3], count; triangles->GetPolys()->GetCellAtId(cell, count, ids);
    Key key; for (int i = 0; i < 3; ++i) { triangles->GetPoint(ids[i], key[i].data()); }
    return canonical(key);
  };
  std::set<Key> keys;
  for (vtkIdType c = 0; c < triangles->GetNumberOfCells(); ++c)
  { if (selectedMask->GetComponent(c, 0) > 0.5) { keys.insert(vtkKey(c)); } }
  for (vtkIdType c = 0; c < triangles->GetNumberOfCells() && !keys.empty(); ++c)
  { if (selectedMask->GetComponent(c, 0) < 0.5) { keys.erase(vtkKey(c)); } }
  if (keys.empty()) { output->ShallowCopy(mesh); return true; }
  auto cgal = std::make_unique<vtkCGALHelper::Vespa_surface>();
  std::string error;
  if (repair ? !SoupOrientRepairToSurface(triangles, cgal.get(), nullptr, nullptr, &error)
             : !vtkCGALHelper::toCGAL(triangles, cgal.get())) { return false; }
  std::vector<Graph_Faces> selected;
  auto& surface = cgal->surface;
  for (auto face : surface.faces())
  {
    Key key; int i = 0;
    for (auto v : CGAL::vertices_around_face(surface.halfedge(face), surface))
    {
      const auto& p = surface.point(v);
      key[i++] = {{CGAL::to_double(p.x()),CGAL::to_double(p.y()),CGAL::to_double(p.z())}};
    }
    if (keys.count(canonical(key))) { selected.push_back(face); }
  }
  if (selected.empty()) { output->ShallowCopy(mesh); return true; }
  try
  {
    std::vector<Graph_Faces> patches;
    return ReplaceSelectedFaces(surface, selected, continuity, patches, fairingOk) &&
      vtkCGALHelper::toVTK(cgal.get(), output);
  }
  catch (const std::exception&) { return false; }
}

// Only the patch and three vertex rings enter CGAL. The rest of the surface is
// copied directly, so sparse fairing and conversion scale with the edited area.
bool FillLocal(PreparedSurface& prepared, vtkDataArraySelection* chosen, int continuity, vtkPolyData* output, bool& fairingOk,
  int& localFaceCount, const std::vector<vtkIdType>& removed = {})
{
  auto* mesh = prepared.Mesh.GetPointer();
  std::unordered_set<vtkIdType> context(removed.begin(), removed.end());
  std::unordered_set<std::string> chosenNames;
  if (chosen)
  {
    for (std::size_t rim = 0; rim < prepared.Openings.size(); ++rim)
    {
      if (!chosen->ArrayIsEnabled(prepared.Openings[rim].Name.c_str())) { continue; }
      chosenNames.insert(prepared.Openings[rim].Name);
      for (auto vertex : prepared.RimVertices[rim])
      {
        auto* cells = prepared.Links->GetCells(vertex);
        for (vtkIdType i = 0; i < prepared.Links->GetNcells(vertex); ++i) { context.insert(cells[i]); }
      }
    }
  }
  if (context.empty())
  {
    output->Initialize();
    output->CopyStructure(mesh);
    return true;
  }
  std::vector<vtkIdType> frontier(context.begin(), context.end());
  for (int ring = 0; ring < 3; ++ring)
  {
    std::vector<vtkIdType> next;
    for (auto face : frontier)
    {
      vtkIdType ids[3], count;
      mesh->GetPolys()->GetCellAtId(face, count, ids);
      for (int v = 0; v < 3; ++v)
      {
        auto* cells = prepared.Links->GetCells(ids[v]);
        for (vtkIdType i = 0; i < prepared.Links->GetNcells(ids[v]); ++i)
        {
          if (context.insert(cells[i]).second) { next.push_back(cells[i]); }
        }
      }
    }
    frontier = std::move(next);
  }
  localFaceCount = static_cast<int>(context.size());
  CGAL_Surface surface;
  // Keep original support descriptors stable while generating patch vertices.
  surface.set_recycle_garbage(false);
  std::unordered_map<vtkIdType, Graph_Verts> vertices;
  std::vector<vtkIdType> globalVertex;
  std::unordered_set<vtkIdType> removeSet(removed.begin(), removed.end());
  std::vector<Graph_Faces> selectedFaces;
  std::vector<vtkIdType> ordered(context.begin(), context.end());
  std::sort(ordered.begin(), ordered.end());
  for (auto face : ordered)
  {
    vtkIdType ids[3], count;
    mesh->GetPolys()->GetCellAtId(face, count, ids);
    std::array<Graph_Verts, 3> local;
    for (int v = 0; v < 3; ++v)
    {
      auto found = vertices.find(ids[v]);
      if (found == vertices.end())
      {
        double p[3]; mesh->GetPoint(ids[v], p);
        auto vertex = surface.add_vertex(CGAL_Kernel::Point_3(p[0], p[1], p[2]));
        vertices.emplace(ids[v], vertex);
        globalVertex.push_back(ids[v]);
        local[v] = vertex;
      }
      else { local[v] = found->second; }
    }
    const auto f = surface.add_face(local);
    if (f == CGAL_Surface::null_face()) { return false; }
    if (removeSet.count(face)) { selectedFaces.push_back(f); }
  }
  try
  {
    std::vector<Graph_Faces> patchFaces;
    if (!chosen)
    {
      if (!ReplaceSelectedFaces(surface, selectedFaces, continuity, patchFaces, fairingOk)) { return false; }
    }
    else
    {
    std::vector<Graph_halfedge> rims;
    pmp::extract_boundary_cycles(surface, std::back_inserter(rims));
    std::vector<Graph_Verts> patchVertices;
    std::size_t filled = 0;
    for (auto rim : rims)
    {
      if (!chosenNames.count(DescribeOpening(surface, rim).Name)) { continue; }
      ++filled;
      fairingOk &= std::get<0>(pmp::triangulate_refine_and_fair_hole(surface, rim,
        pmp::parameters::fairing_continuity(continuity)
          .face_output_iterator(std::back_inserter(patchFaces))
          .vertex_output_iterator(std::back_inserter(patchVertices))));
    }
    if (chosen && filled != chosenNames.size()) { return false; }
    }
    // Keep only generated patches; the support collar is not exported.
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    points->Allocate(mesh->GetNumberOfPoints() + static_cast<vtkIdType>(surface.number_of_vertices()));
    std::vector<vtkIdType> originalIds(mesh->GetNumberOfPoints(), -1);
    auto copyOriginal = [&](vtkIdType vertex) {
      auto& id = originalIds[vertex];
      if (id < 0) { double p[3]; mesh->GetPoint(vertex, p); id = points->InsertNextPoint(p); }
      return id;
    };
    vtkNew<vtkCellArray> cells;
    cells->AllocateEstimate(mesh->GetNumberOfCells() + static_cast<vtkIdType>(patchFaces.size()), 3);
    for (vtkIdType face = 0; face < mesh->GetNumberOfCells(); ++face)
    {
      if (removeSet.count(face)) { continue; }
      vtkIdType ids[3], count;
      mesh->GetPolys()->GetCellAtId(face, count, ids);
      for (int v = 0; v < 3; ++v) { ids[v] = copyOriginal(ids[v]); }
      cells->InsertNextCell(3, ids);
    }
    std::unordered_map<Graph_Verts, vtkIdType> newIds;
    for (auto face : patchFaces)
    {
      vtkIdType ids[3]; int i = 0;
      for (auto vertex : CGAL::vertices_around_face(surface.halfedge(face), surface))
      {
        if (vertex.idx() < globalVertex.size()) { ids[i++] = copyOriginal(globalVertex[vertex.idx()]); }
        else
        {
          auto found = newIds.find(vertex);
          if (found == newIds.end())
          {
            const auto& p = surface.point(vertex);
            const auto id = points->InsertNextPoint(CGAL::to_double(p.x()), CGAL::to_double(p.y()), CGAL::to_double(p.z()));
            found = newIds.emplace(vertex, id).first;
          }
          ids[i++] = found->second;
        }
      }
      cells->InsertNextCell(3, ids);
    }
    output->Initialize();
    output->SetPoints(points);
    output->SetPolys(cells);
    return true;
  }
  catch (const std::exception&) { return false; }
}

void PublishOpenings(std::vector<Opening>& openings, vtkDataArraySelection* selection, std::string& result)
{
  std::sort(openings.begin(), openings.end(), [](const Opening& a, const Opening& b) {
    return a.Area != b.Area ? a.Area > b.Area : a.Name < b.Name;
  });
  std::unordered_map<std::string, bool> previous;
  for (int i = 0; i < selection->GetNumberOfArrays(); ++i)
  {
    const char* name = selection->GetArrayName(i);
    previous[name] = selection->ArrayIsEnabled(name) != 0;
  }
  selection->RemoveAllArrays();
  std::ostringstream metadata;
  metadata.imbue(std::locale::classic());
  metadata << std::setprecision(17);
  for (const auto& opening : openings)
  {
    const auto found = previous.find(opening.Name);
    selection->AddArray(opening.Name.c_str(), found != previous.end() && found->second);
    metadata << opening.Name << '\t' << opening.Area << ' ' << opening.PointCount;
    for (double v : opening.Center) { metadata << ' ' << v; }
    for (double v : opening.Normal) { metadata << ' ' << v; }
    metadata << ' ' << opening.Radius << '\n';
  }
  result = metadata.str();
}

} // namespace

struct vtkSHYXHoleFillFilter::Internals
{
  vtkWeakPointer<vtkPolyData> Input;
  vtkWeakPointer<vtkSelection> Selection;
  vtkMTimeType InputTime = 0;
  vtkMTimeType SelectionTime = 0;
  bool Repair = false;
  bool HaveKey = false;
  bool DescribeOpenings = true;
  std::shared_ptr<PreparedSurface> Prepared;
  vtkSmartPointer<vtkPolyData> RemovedMesh;

  PreparedSurface* Prepare(vtkPolyData* input, vtkSelection* selection, bool repair, int& runs, bool describeOpenings = true)
  {
    const auto selectionTime = selection ? selection->GetMTime() : 0;
    if (!this->HaveKey || this->Input != input || this->InputTime != input->GetMTime() ||
        this->Selection != selection || this->SelectionTime != selectionTime || this->Repair != repair || this->DescribeOpenings != describeOpenings)
    {
      ++runs;
      this->Input = input;
      this->InputTime = input->GetMTime();
      this->Selection = selection;
      this->SelectionTime = selectionTime;
      this->Repair = repair;
      this->DescribeOpenings = describeOpenings;
      this->HaveKey = true;
      this->RemovedMesh = selection ? RemoveSelection(input, selection) : input;
      this->Prepared = std::make_shared<PreparedSurface>();
      std::vector<Opening> openings;
      if (!this->RemovedMesh || !CollectFastOpenings(this->RemovedMesh, repair, openings, this->Prepared.get(), describeOpenings))
      { this->Prepared.reset(); }
    }
    return this->Prepared.get();
  }
};

vtkSHYXHoleFillFilter::~vtkSHYXHoleFillFilter() = default;

//------------------------------------------------------------------------------
vtkSHYXHoleFillFilter::vtkSHYXHoleFillFilter()
{
  this->Internal = std::make_unique<Internals>();
  this->SetNumberOfInputPorts(2);
  this->OpeningSelection = vtkSmartPointer<vtkDataArraySelection>::New();
}

//------------------------------------------------------------------------------
void vtkSHYXHoleFillFilter::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "UseSelection: " << this->UseSelection << std::endl;
  os << indent << "EnableOpeningSelection: " << this->EnableOpeningSelection << std::endl;
  os << indent << "FairingContinuity: " << this->FairingContinuity << std::endl;
  os << indent << "RepairPolygonSoup: " << (this->RepairPolygonSoup ? "on" : "off") << std::endl;
}

vtkDataArraySelection* vtkSHYXHoleFillFilter::GetOpeningSelection()
{
  return this->OpeningSelection;
}

vtkMTimeType vtkSHYXHoleFillFilter::GetMTime()
{
  return std::max(this->Superclass::GetMTime(), this->OpeningSelection->GetMTime());
}

//------------------------------------------------------------------------------
void vtkSHYXHoleFillFilter::SetUpdateAttributes(bool update)
{
  if (update)
  {
    vtkWarningMacro("Unsupported: vtkSHYXHoleFillFilter does not interpolate attributes onto new "
                    "patch geometry (same behavior as vtkCGALPatchFilling).");
  }
  this->Superclass::SetUpdateAttributes(false);
}

//------------------------------------------------------------------------------
void vtkSHYXHoleFillFilter::SetSourceConnection(vtkAlgorithmOutput* algOutput)
{
  this->SetInputConnection(1, algOutput);
}

//------------------------------------------------------------------------------
int vtkSHYXHoleFillFilter::FillInputPortInformation(int port, vtkInformation* info)
{
  if (port == 0)
  {
    info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkDataSet");
  }
  else
  {
    info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkSelection");
    info->Set(vtkAlgorithm::INPUT_IS_OPTIONAL(), 1);
  }
  return 1;
}

//------------------------------------------------------------------------------
int vtkSHYXHoleFillFilter::RequestData(
  vtkInformation* vtkNotUsed(request), vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  this->LocalFillFaces = 0;
  this->FillExecutionPath = "CGAL full surface";
  if (this->DetectOpeningsOnly)
  {
    ++this->OpeningDetectionRuns;
    this->OpeningMetadata.clear();
    this->OpeningSelection->RemoveAllArrays();
    this->OpeningDetectionPath.clear();
  }
  vtkPolyData* output = vtkPolyData::GetData(outputVector, 0);
  if (!output)
  {
    vtkErrorMacro(<< "Null output.");
    return 0;
  }

  vtkDataSet* input = vtkDataSet::GetData(inputVector[0], 0);
  if (!input)
  {
    vtkErrorMacro(<< "Missing mesh input on port 0.");
    return 0;
  }

  vtkSmartPointer<vtkPolyData> mesh = ForceDataSetToPolyData(input);
  if (!mesh || mesh->GetNumberOfCells() == 0)
  {
    vtkErrorMacro(<< "Failed to convert input to a non-empty vtkPolyData surface.");
    return 0;
  }

  vtkInformation* selInfo = inputVector[1]->GetInformationObject(0);
  vtkSelection* inputSel = selInfo
    ? vtkSelection::SafeDownCast(selInfo->Get(vtkDataObject::DATA_OBJECT())) : nullptr;
  if (!this->DetectOpeningsOnly && this->UseSelection && !this->EnableOpeningSelection)
  {
    this->OpeningMetadata.clear();
    this->OpeningDetectionPath = "Local selection";
    ++this->OpeningListRevision;
    auto mask = SelectionMask(mesh, inputSel);
    if (!mask) { vtkErrorMacro(<< "Cannot evaluate Selection."); return 0; }
    std::vector<vtkIdType> removed;
    for (vtkIdType c = 0; c < mesh->GetNumberOfCells(); ++c)
    { if (mask->GetValue(c)) { removed.push_back(c); } }
    if (removed.empty()) { output->ShallowCopy(mesh); this->FillExecutionPath = "Pass through"; return 1; }
    auto* prepared = this->Internal->Prepare(mesh, nullptr, this->RepairPolygonSoup,
      this->FillPreparationRuns, false);
    bool fairingOk = true;
    if (prepared && FillLocal(*prepared, nullptr, this->FairingContinuity,
          output, fairingOk, this->LocalFillFaces, removed))
    { this->FillExecutionPath = "CGAL local patch"; }
    else
    {
      this->LocalFillFaces = 0; fairingOk = true;
      if (!FillSelectedFallback(mesh, mask, this->RepairPolygonSoup,
            this->FairingContinuity, output, fairingOk))
      { vtkErrorMacro(<< "Selected patch filling failed."); return 0; }
    }
    if (!fairingOk) { vtkWarningMacro(<< "Selected patch fairing failed. Try Fairing Continuity = 0."); }
    return 1;
  }
  if (!this->DetectOpeningsOnly)
  {
    auto* prepared = this->Internal->Prepare(mesh, this->UseSelection ? inputSel : nullptr,
      this->RepairPolygonSoup, this->FillPreparationRuns);
    if (prepared)
    {
      auto openings = prepared->Openings;
      PublishOpenings(openings, this->OpeningSelection, this->OpeningMetadata);
      ++this->OpeningListRevision;
      // The optional table restricts filling; without it every boundary is filled.
      // Keep stored table choices independent from the default fill-all operation.
      vtkNew<vtkDataArraySelection> allOpenings;
      auto* chosen = this->OpeningSelection.GetPointer();
      if (!this->EnableOpeningSelection)
      {
        for (const auto& opening : openings) { allOpenings->AddArray(opening.Name.c_str(), true); }
        chosen = allOpenings;
      }
      bool fairingOk = true;
      if (FillLocal(*prepared, chosen, this->FairingContinuity,
            output, fairingOk, this->LocalFillFaces))
      {
        this->FillExecutionPath = "CGAL local patch";
        this->OpeningDetectionPath = "VTK parallel";
        if (!fairingOk) { vtkWarningMacro(<< "Opening patch fairing failed. Try Fairing Continuity = 0."); }
        return 1;
      }
      this->LocalFillFaces = 0;
    }
  }
  if (this->UseSelection && inputSel)
  {
    mesh = RemoveSelection(mesh, inputSel);
    if (!mesh || mesh->GetNumberOfCells() == 0)
    {
      vtkErrorMacro(<< "Selection removal produced an empty surface.");
      return 0;
    }
  }

  this->OpeningDetectionPath = "CGAL";
  if (this->DetectOpeningsOnly)
  {
    std::vector<Opening> openings;
    if (CollectFastOpenings(mesh, this->RepairPolygonSoup, openings))
    {
      PublishOpenings(openings, this->OpeningSelection, this->OpeningMetadata);
      ++this->OpeningListRevision;
      this->OpeningDetectionPath = "VTK parallel";
      output->Initialize();
      return 1;
    }
  }

  const vtkIdType nPtsIn = mesh->GetNumberOfPoints();
  const vtkIdType nCellsIn = mesh->GetNumberOfCells();
  auto cgalMesh = std::make_unique<vtkCGALHelper::Vespa_surface>();
  std::size_t soupPts = 0;
  std::size_t soupFaces = 0;
  std::string err;
  if (this->RepairPolygonSoup
      ? !SoupOrientRepairToSurface(mesh, cgalMesh.get(), &soupPts, &soupFaces, &err)
      : !vtkCGALHelper::toCGAL(mesh, cgalMesh.get()))
  {
    vtkErrorMacro(<< "Soup repair / polygon_soup_to_polygon_mesh failed: " << err);
    return 0;
  }
  if (this->RepairPolygonSoup && (static_cast<vtkIdType>(soupPts) != nPtsIn || static_cast<vtkIdType>(soupFaces) != nCellsIn))
  {
    vtkWarningMacro(<< "repair_polygon_soup changed the mesh (points " << nPtsIn << " -> " << soupPts
                     << ", faces " << nCellsIn << " -> " << soupFaces
                     << "); filling holes on the repaired Surface_mesh (same as Mesh Checker port 0).");
  }

  const vtkIdType nFacesBeforeFill = static_cast<vtkIdType>(cgalMesh->surface.number_of_faces());
  bool fillOk = true;
  std::size_t nCycles = 0;
  std::size_t nSelected = 0;
  try
  {
    std::vector<Graph_halfedge> borderCycles;
    pmp::extract_boundary_cycles(cgalMesh->surface, std::back_inserter(borderCycles));
    nCycles = borderCycles.size();
    std::vector<Opening> openings(borderCycles.size());
    vtkSMPTools::For(0,static_cast<vtkIdType>(borderCycles.size()),[&](vtkIdType begin,vtkIdType end) {
      for (vtkIdType i = begin; i < end; ++i)
      { openings[i] = DescribeOpening(cgalMesh->surface, borderCycles[i]); }
    });
    PublishOpenings(openings, this->OpeningSelection, this->OpeningMetadata);
    ++this->OpeningListRevision;
    if (this->DetectOpeningsOnly)
    {
      output->Initialize();
      return 1;
    }
    std::vector<Graph_Verts> patch_vertices;
    std::vector<Graph_Faces> patch_facets;
    for (const auto& opening : openings)
    {
      if (this->EnableOpeningSelection && !this->OpeningSelection->ArrayIsEnabled(opening.Name.c_str()))
      {
        continue;
      }
      ++nSelected;
      auto h = opening.Halfedge;
      fillOk &= std::get<0>(pmp::triangulate_refine_and_fair_hole(cgalMesh->surface, h,
        pmp::parameters::fairing_continuity(this->FairingContinuity)
          .face_output_iterator(std::back_inserter(patch_facets))
          .vertex_output_iterator(std::back_inserter(patch_vertices))));
    }
  }
  catch (const std::exception& e)
  {
    vtkErrorMacro(<< "CGAL hole fill exception: " << e.what());
    return 0;
  }

  if (nCycles == 0)
  {
    vtkWarningMacro(<< "No boundary cycles after soup repair; output is the repaired mesh with no "
                       "new fill faces.");
  }
  else if (nSelected > 0 && !fillOk)
  {
    vtkWarningMacro(<< "triangulate_refine_and_fair_hole failed on at least one of " << nSelected
                     << " selected boundary cycle(s). Try Fairing Continuity = 0. Output may be unchanged or "
                        "only partially filled.");
  }

  if (!vtkCGALHelper::toVTK(cgalMesh.get(), output))
  {
    vtkErrorMacro(<< "Failed to convert filled CGAL surface back to vtkPolyData.");
    return 0;
  }

  if (nSelected > 0 && fillOk && output->GetNumberOfCells() == nFacesBeforeFill)
  {
    vtkWarningMacro(<< "Hole fill reported success on " << nCycles
                     << " cycle(s) but face count did not change (" << nFacesBeforeFill << ").");
  }
  return 1;
}
