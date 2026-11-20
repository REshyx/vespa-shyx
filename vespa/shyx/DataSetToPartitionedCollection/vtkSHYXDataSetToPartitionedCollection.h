/**
 * @class   vtkSHYXDataSetToPartitionedCollection
 * @brief   Build a vtkPartitionedDataSetCollection from vtkDataSet: volume block + surface
 * partitions.
 *
 * Pipeline: (1) collect all three-dimensional cells from vtkUnstructuredGrid into one block,
 * validate the requested Exodus compatibility, and assign point/cell GlobalIds (1..N);
 * (2) vtkDataSetSurfaceFilter on the extracted volume
 * with PassThroughCellIds/PointIds; (3) boundary cell data element_side (volume global cell id,
 * Exodus side number). Voxels are normalized to equivalent hexahedra. Boundary faces
 * are matched against IOSS topology connectivity, including the writer's wedge node ordering.
 * RequireExodusCompatibility defaults on and rejects unsupported volume topologies.
 * When explicitly off and unsupported volume cells are present, retain them for downstream
 * tools such as OpenFOAM, omit element_side, and set SHYXExodusCompatible to 0. Supported
 * first-order meshes still receive correct element_side arrays and a compatibility flag of 1.
 * vtkPolyData input supplies the surface directly, without a volume block.
 * (4) Split the boundary surface into side-set patches
 * using vtkPointData on the extracted surface: \c vtkThreshold keeps cells whose first component
 * lies in (-\infty, 0] (inclusive of 0) with All Scalars off (any corner suffices);
 * vtkAppendPolyData merges all connected parts into one patch. Then cells in [1, +\infty)
 * (inclusive of 1) on the first component, also any corner; \c vtkPolyDataConnectivityFilter splits
 * that sub-mesh into \e n connected regions. A cell whose corners all lie strictly in (0, 1) may
 * belong to neither pass. Side / node sets follow in order: one block for the merged non-positive
 * region (if non-empty), then \e n blocks for the sub-regions at or above 1 (up to \e n+1 pairs
 * total). If the array is missing or the wrong length, or the name is empty, falls back to
 * vtkPolyDataNormals feature-angle splitting plus vtkPolyDataConnectivityFilter on the full
 * surface. Unreferenced points are stripped per region so side{i} / node_side{i} only contain
 * points used by that patch. Each paired node set matches its side (1:1 by point id) with one
 * vtkVertex per point. Surface point GlobalIds duplicate the volume mesh node ids so vtkIOSSWriter
 * NodeSet ids resolve to correct coordinates in the merged Exodus node block. There is one output
 * port. PDC block order is volume (if present), all node sets, then all side sets. The names panel
 * orders volume, sides, nodes. Default names are side{i} and node_side{i}; the paired node name
 * follows its side name with a node_ prefix.
 *
 * @sa
 * vtkDataSetSurfaceFilter, vtkThreshold, vtkGeometryFilter, vtkAppendPolyData, vtkPolyDataNormals,
 * vtkPolyDataConnectivityFilter
 */

#ifndef vtkSHYXDataSetToPartitionedCollection_h
#define vtkSHYXDataSetToPartitionedCollection_h

#include "vtkDataObjectAlgorithm.h"
#include "vtkSHYXDataSetToPartitionedCollectionModule.h"

VTK_ABI_NAMESPACE_BEGIN

class vtkSHYXDataSetToPartitionedCollection : public vtkDataObjectAlgorithm
{
public:
  static vtkSHYXDataSetToPartitionedCollection* New();
  vtkTypeMacro(vtkSHYXDataSetToPartitionedCollection, vtkDataObjectAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  vtkSetMacro(FeatureAngle, double);
  vtkGetMacro(FeatureAngle, double);

  /**
   * Point-data array on the boundary surface: vtkThreshold first component in (-\infty, 0] (any
   * corner; vtkThreshold THRESHOLD_BETWEEN with inclusive endpoints) merged to one patch; then
   * [1, +\infty) (any corner) split by vtkPolyDataConnectivityFilter into multiple patches. Values
   * strictly in (0, 1) at all corners of a cell keep that cell out of both passes. Default \c
   * EndpointIndex. Empty string uses FeatureAngle / vtkPolyDataConnectivityFilter on the full
   * surface only.
   */
  vtkSetStringMacro(PartitionPointArrayName);
  vtkGetStringMacro(PartitionPointArrayName);

  vtkSetMacro(SortByArea, int);
  vtkGetMacro(SortByArea, int);
  vtkBooleanMacro(SortByArea, int);

  /**
   * Default on: reject volume topologies that vtkIOSSWriter cannot export reliably.
   * Tetrahedra, hexahedra, wedges and pyramids are supported; voxels are converted
   * to equivalent hexahedra without dropping arrays. Turn off only for downstream
   * tools supporting other volume cells (for example the OpenFOAM exporter).
   * Such output retains the cells but has no element_side arrays and is marked
   * SHYXExodusCompatible=0 in collection field data.
   */
  vtkSetMacro(RequireExodusCompatibility, bool);
  vtkGetMacro(RequireExodusCompatibility, bool);
  vtkBooleanMacro(RequireExodusCompatibility, bool);

  /**
   * When non-zero, BoundaryRadialValueNormal uses BoundaryRadialValue * sideNormal. Otherwise it
   * uses sideNormal and BoundaryRadialValue is not computed.
   */
  vtkSetMacro(ComputeBoundaryRadialValue, int);
  vtkGetMacro(ComputeBoundaryRadialValue, int);
  vtkBooleanMacro(ComputeBoundaryRadialValue, int);

  /** Exponent a used to convert raw radial coordinate x to BoundaryRadialValue = 1 - x^a. */
  vtkSetMacro(BoundaryRadialNormalFalloffFactor, double);
  vtkGetMacro(BoundaryRadialNormalFalloffFactor, double);

  /**
   * Newline-separated values aligned with the Partitioned block names panel order (volume,
   * side sets, mirrored node sets). Values in each row are tab-separated Variable1, Variable2, ...
   * entries. Only side-set entries are used by the filter. Volume point arrays are always
   * initialized on the volume block (NaN when no side contributes). Finite side values
   * accumulate onto volume points; NaN / empty cells are not written. Repeated writes to the same
   * volume node are warned and averaged. Values are stored in BoundaryVariable1,
   * BoundaryVariable2, ... arrays. Use BoundaryWriteNormals to control BoundaryRadialValueNormal
   * volume accumulation independently.
   */
  vtkSetStringMacro(BoundaryVariables);
  vtkGetStringMacro(BoundaryVariables);

  /**
   * Newline-separated 0/1 flags aligned with the Partitioned block names panel order. Only side-set
   * rows are used. When non-zero, that side's BoundaryRadialValueNormal is accumulated onto
   * volume points (independent of BoundaryVariables). Volume normals are initialized to
   * NaN; unchecked sides leave those points empty.
   */
  vtkSetStringMacro(BoundaryWriteNormals);
  vtkGetStringMacro(BoundaryWriteNormals);

  /**
   * Newline-separated names aligned with the Partitioned block names panel order:
   * volume (when present), all side sets, then mirrored node sets. Only side-set names are
   * editable in the custom widget; corresponding node sets use the same base name with a \c node_
   * prefix.
   */
  vtkSetStringMacro(BlockNames);
  vtkGetStringMacro(BlockNames);

protected:
  vtkSHYXDataSetToPartitionedCollection();
  ~vtkSHYXDataSetToPartitionedCollection() override;

  int FillInputPortInformation(int port, vtkInformation* info) override;
  int FillOutputPortInformation(int port, vtkInformation* info) override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

  double FeatureAngle = 70.0;
  char* PartitionPointArrayName = nullptr;
  /** When non-zero (default), order side / node set patches by total surface area, largest first.
   */
  int SortByArea = 1;
  bool   RequireExodusCompatibility        = true;
  int ComputeBoundaryRadialValue = 0;
  double BoundaryRadialNormalFalloffFactor = 1.0;
  char* BoundaryVariables = nullptr;
  char* BoundaryWriteNormals = nullptr;
  char* BlockNames = nullptr;

private:
  vtkSHYXDataSetToPartitionedCollection(const vtkSHYXDataSetToPartitionedCollection&) = delete;
  void operator=(const vtkSHYXDataSetToPartitionedCollection&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
