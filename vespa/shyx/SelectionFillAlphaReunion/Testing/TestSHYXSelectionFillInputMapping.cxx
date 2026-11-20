#include "vtkSHYXSelectionFillAlphaReunionFilter.h"

#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkIdTypeArray.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSelection.h>
#include <vtkSelectionNode.h>
#include <vtkSmartPointer.h>
#include <vtkUnstructuredGrid.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{
vtkSmartPointer<vtkSelection> Selection(int field, std::initializer_list<vtkIdType> ids)
{
  vtkNew<vtkIdTypeArray> values;
  for (vtkIdType id : ids)
    values->InsertNextValue(id);
  vtkNew<vtkSelectionNode> node;
  node->SetFieldType(field);
  node->SetContentType(vtkSelectionNode::INDICES);
  node->SetSelectionList(values);
  auto selection = vtkSmartPointer<vtkSelection>::New();
  selection->AddNode(node);
  return selection;
}

vtkSmartPointer<vtkPolyData> Tetrahedron(double scale, bool strips, bool open)
{
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  points->InsertNextPoint(0.0, 0.0, 0.0);
  points->InsertNextPoint(scale, 0.0, 0.0);
  points->InsertNextPoint(0.0, scale, 0.0);
  points->InsertNextPoint(0.0, 0.0, scale);
  const vtkIdType triangles[4][3] = { { 0, 2, 1 }, { 0, 1, 3 }, { 0, 3, 2 }, { 1, 2, 3 } };
  vtkNew<vtkCellArray> faces;
  for (int i = 0; i < (open ? 3 : 4); ++i)
    faces->InsertNextCell(3, triangles[i]);
  auto surface = vtkSmartPointer<vtkPolyData>::New();
  surface->SetPoints(points);
  if (strips)
    surface->SetStrips(faces);
  else
    surface->SetPolys(faces);
  return surface;
}

bool CheckLengths(vtkPolyData* result, double alpha, double offset)
{
  auto* a = result->GetFieldData()->GetArray("SHYXSelectionFillAlpha");
  auto* o = result->GetFieldData()->GetArray("SHYXSelectionFillOffset");
  return a && o && std::abs(a->GetTuple1(0) - alpha) < 1e-12 &&
    std::abs(o->GetTuple1(0) - offset) < 1e-12 && result->GetNumberOfPolys() > 0;
}
}

int TestSHYXSelectionFillInputMapping(int, char*[])
{
  // Select original volume cell 1. Its exterior is four faces, whose ids are not cell id 1.
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  for (double x : { 0.0, 10.0 })
  {
    points->InsertNextPoint(x, 0.0, 0.0);
    points->InsertNextPoint(x + 1.0, 0.0, 0.0);
    points->InsertNextPoint(x, 1.0, 0.0);
    points->InsertNextPoint(x, 0.0, 1.0);
  }
  vtkNew<vtkUnstructuredGrid> volume;
  volume->SetPoints(points);
  const vtkIdType first[4] = { 0, 1, 2, 3 };
  const vtkIdType second[4] = { 4, 5, 6, 7 };
  volume->InsertNextCell(VTK_TETRA, 4, first);
  volume->InsertNextCell(VTK_TETRA, 4, second);
  vtkNew<vtkSHYXSelectionFillAlphaReunionFilter> repair;
  repair->SetUpdateAttributes(false);
  repair->SetEnableBridgeCleanup(false);
  repair->SetFairingContinuity(0);
  repair->SetAlpha(0.2);
  repair->SetOffset(0.15);
  repair->SetInputDataObject(0, volume);
  repair->SetInputDataObject(1, Selection(vtkSelectionNode::CELL, { 1 }));
  repair->Update();
  double bounds[6];
  repair->GetOutput()->GetBounds(bounds);
  if (repair->GetOutput()->GetNumberOfPolys() == 0 || std::abs(bounds[0]) > 1e-6 ||
    bounds[1] < 11.05)
  {
    std::cerr << "Selecting volume cell 1 must wrap the second tetrahedron and preserve the first: "
              << "polys=" << repair->GetOutput()->GetNumberOfPolys()
              << ", x bounds=" << bounds[0] << ',' << bounds[1] << ".\n";
    return EXIT_FAILURE;
  }
  if (!CheckLengths(repair->GetOutput(), 0.2, 0.15))
    return EXIT_FAILURE;

  // Appending later verts/lines places them BEFORE the first input's polygons/strips.
  // They must not steal the selected ids, and non-surface noise must not enter CGAL.
  vtkNew<vtkPoints> noisePoints;
  noisePoints->InsertNextPoint(50.0, 0.0, 0.0);
  noisePoints->InsertNextPoint(51.0, 0.0, 0.0);
  vtkNew<vtkCellArray> vertices;
  const vtkIdType vertex = 0;
  vertices->InsertNextCell(1, &vertex);
  vtkNew<vtkCellArray> lines;
  const vtkIdType line[2] = { 0, 1 };
  lines->InsertNextCell(2, line);
  vtkNew<vtkPolyData> noise;
  noise->SetPoints(noisePoints);
  noise->SetVerts(vertices);
  noise->SetLines(lines);
  for (bool strips : { false, true })
  {
    repair->RemoveAllInputConnections(0);
    repair->RemoveAllInputConnections(1);
    repair->AddInputDataObject(0, Tetrahedron(1.0, strips, false));
    repair->AddInputDataObject(0, noise);
    repair->AddInputDataObject(1, Selection(vtkSelectionNode::CELL, { 0, 1, 2, 3 }));
    vtkNew<vtkSelection> empty;
    repair->AddInputDataObject(1, empty);
    repair->SetSkipAlphaWrapping(true);
    repair->Update();
    repair->GetOutput()->GetBounds(bounds);
    if (repair->GetOutput()->GetNumberOfPolys() != 4 || std::abs(bounds[1] - 1.0) > 1e-6)
    {
      std::cerr << "Mixed append types changed the selected tetrahedron (strips=" << strips << ").\n";
      return EXIT_FAILURE;
    }
  }

  // The point selection is a single coordinate (zero-extent AABB), but all three incident
  // sides are processed and hole-filled into a tetrahedron of size 2. Reset's scaled_extent
  // fallback is 0.1, NOT 0.2 from that larger, hole-filled mesh.
  repair->RemoveAllInputConnections(0);
  repair->RemoveAllInputConnections(1);
  auto cone = Tetrahedron(2.0, false, true);
  repair->SetInputDataObject(0, cone);
  repair->SetInputDataObject(1, Selection(vtkSelectionNode::POINT, { 0 }));
  repair->SetSkipAlphaWrapping(false);
  repair->SetAlpha(0.0);
  repair->SetOffset(0.0);
  repair->Update();
  if (!CheckLengths(repair->GetOutput(), 0.1, 0.1))
  {
    std::cerr << "Zero wrap lengths must follow the original point-selection AABB and Reset fallback.\n";
    return EXIT_FAILURE;
  }
  repair->SetInputDataObject(1, Selection(vtkSelectionNode::CELL, { 0, 1, 2 }));
  repair->Update();
  if (!CheckLengths(repair->GetOutput(), 0.2, 0.2))
  {
    std::cerr << "Cell-selection defaults should use 10 percent of its original bounds.\n";
    return EXIT_FAILURE;
  }
  repair->SetAlpha(0.35);
  repair->SetOffset(0.04);
  repair->Update();
  if (!CheckLengths(repair->GetOutput(), 0.35, 0.04))
    return EXIT_FAILURE;

  vtkNew<vtkIntArray> mask;
  mask->SetName("repair_mask");
  for (int i = 0; i < 3; ++i)
    mask->InsertNextValue(1);
  cone->GetCellData()->AddArray(mask);
  repair->RemoveAllSelectionInputs();
  repair->SetSelectionCellArrayName("repair_mask");
  repair->SetAlpha(0.0);
  repair->SetOffset(0.0);
  repair->Update();
  if (!CheckLengths(repair->GetOutput(), 0.2, 0.2))
  {
    std::cerr << "A mask fallback should use the original masked-cell bounds.\n";
    return EXIT_FAILURE;
  }

  // A selected orphan point produces valid Reset bounds but no incident face; the mask
  // supplies geometry. Keep the original extraction bounds, exactly as the SM domain does.
  cone->GetPoints()->InsertNextPoint(100.0, 100.0, 100.0);
  repair->SetInputDataObject(1, Selection(vtkSelectionNode::POINT, { 4 }));
  repair->Update();
  if (!CheckLengths(repair->GetOutput(), 0.1, 0.1))
    return EXIT_FAILURE;
  return EXIT_SUCCESS;
}
