# SHYX / VESPA 图标一览

SHYX 菜单和视图工具使用独立的透明 SVG（`viewBox="0 0 24 24"`）。
图形本身无文字，强调色用于区分选区、操作结果和不同边界。 旧 `SHYX_*.png` 资源名仍可读，实际指向当前 SVG，兼容已保存的菜单配置。当前入口及资源别名见 [VESPAIcons.qrc](../ParaViewPlugin/VESPAIcons.qrc)。

## 新增节点的图标约定

### 临时图标

新节点的专属图标尚待设计时，直接引用已经注册的共享资源。

```xml
<ShowInMenu category="SHYX" icon=":/VESPA/SHYX_Default.svg"/>
```

<img src="SHYX_Default.svg" width="48" alt="共享的默认处理节点图标">

默认图标使用中性的处理节点形状。节点身份由菜单名称和 tooltip 表达，小尺寸图形保持无字。临时节点统一使用此资源，颜色和已有专属图形用于表达经过核对的功能。

在下表登记临时使用者，并在 `vespa/INVENTORY.md` 的图标列标记「默认 SVG（待设计）」。

| 节点 | 模块 XML | 待设计功能要点 |
|------|----------|----------------|
| SHYX Camera Landmarks | `vespa/shyx/CameraAdjust/SHYXCameraLandmarks.xml` | 焦点小球标记、相机预设记录与快速恢复 |
| SHYX Stable Surface | `vespa/shyx/StableSurface/SHYXStableSurface.xml` | 抽出边界表面后按点号把 cell 排成固定顺序 |
| SHYX Dye Transport | `vespa/shyx/DyeTransport/SHYXDyeTransport.xml` | 体网格单元标量在速度场中推进、源区注入与时间序列输出 |

### 替换为专属图标

1. 阅读模块源码、参数 XML 和 README，确认输入、输出及核心操作。图形应突出可区分的功能，配色辅助表达操作、几何或区域。
2. 创建 `icon/SHYX_<Feature>.svg`。采用 `viewBox="0 0 24 24"`、透明背景，外轮廓约 0.95、内部细节约 0.6–0.8。主体占满画布并留出防裁边距，图形本身保持无文字。当前文件的 `width="128" height="128"` 支持旧资源别名的 Qt 渲染。
3. 在 `ParaViewPlugin/VESPAIcons.qrc` 注册独立 SVG，更新模块 XML 的 `ShowInMenu`。进入 Vascular 时，同时更新 `ParaViewPlugin/smxml/VESPAVascularCategory.xml` 和 `ParaViewPlugin/VascularCategory/pqSHYXVascularCategoryAutoStart.cxx` 中的图标引用。
4. 用 Qt 渲染 16 px 和 24 px，检查遮挡、边缘裁切、视觉大小和辨识度。更新本页图标目录与 `vespa/INVENTORY.md`，完成后从临时使用表移除该节点。共享默认图标继续供后续节点使用。

## SHYX 专属 SVG（66 枚）

### 几何与网格修复

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_Adaptive_Isotropic_Remesher.svg" width="36" alt=""> | Adaptive Isotropic Remesher | [SHYX_Adaptive_Isotropic_Remesher.svg](SHYX_Adaptive_Isotropic_Remesher.svg) |
| <img src="SHYX_Alpha_Wrapping.svg" width="36" alt=""> | Alpha Wrapping | [SHYX_Alpha_Wrapping.svg](SHYX_Alpha_Wrapping.svg) |
| <img src="SHYX_Auto_Mesh_Repair.svg" width="36" alt=""> | Auto Mesh Repair | [SHYX_Auto_Mesh_Repair.svg](SHYX_Auto_Mesh_Repair.svg) |
| <img src="SHYX_Boolean.svg" width="36" alt=""> | Boolean (CGAL, relaxed) | [SHYX_Boolean.svg](SHYX_Boolean.svg) |
| <img src="SHYX_Convex_Hull.svg" width="36" alt=""> | Convex Hull | [SHYX_Convex_Hull.svg](SHYX_Convex_Hull.svg) |
| <img src="SHYX_Disconnected_Region_Fuse.svg" width="36" alt=""> | Disconnected Region Fuse | [SHYX_Disconnected_Region_Fuse.svg](SHYX_Disconnected_Region_Fuse.svg) |
| <img src="SHYX_Edge_Collapse.svg" width="36" alt=""> | Edge Collapse (CGAL) | [SHYX_Edge_Collapse.svg](SHYX_Edge_Collapse.svg) |
| <img src="SHYX_Extrude.svg" width="36" alt=""> | Extrude | [SHYX_Extrude.svg](SHYX_Extrude.svg) |
| <img src="SHYX_Hole_Fill.svg" width="36" alt=""> | Hole Fill (CGAL) | [SHYX_Hole_Fill.svg](SHYX_Hole_Fill.svg) |
| <img src="SHYX_Mesh_Checker.svg" width="36" alt=""> | Mesh Checker | [SHYX_Mesh_Checker.svg](SHYX_Mesh_Checker.svg) |
| <img src="SHYX_Mesh_Simplification.svg" width="36" alt=""> | Mesh Simplification | [SHYX_Mesh_Simplification.svg](SHYX_Mesh_Simplification.svg) |
| <img src="SHYX_Minimum_OBB.svg" width="36" alt=""> | Minimum OBB | [SHYX_Minimum_OBB.svg](SHYX_Minimum_OBB.svg) |
| <img src="SHYX_Repair_Degeneracies.svg" width="36" alt=""> | Repair Degeneracies (CGAL) | [SHYX_Repair_Degeneracies.svg](SHYX_Repair_Degeneracies.svg) |
| <img src="SHYX_Shape_Smoothing.svg" width="36" alt=""> | Shape Smoothing | [SHYX_Shape_Smoothing.svg](SHYX_Shape_Smoothing.svg) |
| <img src="SHYX_Subset_Coarsen.svg" width="36" alt=""> | Subset Coarsen | [SHYX_Subset_Coarsen.svg](SHYX_Subset_Coarsen.svg) |

### 选择与测量

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_Delete_Selected_Cells.svg" width="36" alt=""> | Delete Selected Cells | [SHYX_Delete_Selected_Cells.svg](SHYX_Delete_Selected_Cells.svg) |
| <img src="SHYX_Enhanced_Ruler.svg" width="36" alt=""> | Enhanced Ruler | [SHYX_Enhanced_Ruler.svg](SHYX_Enhanced_Ruler.svg) |
| <img src="SHYX_Extract_Selected_Cells.svg" width="36" alt=""> | Extract Selection | [SHYX_Extract_Selected_Cells.svg](SHYX_Extract_Selected_Cells.svg) |
| <img src="SHYX_Flip_Selected_Cells_Winding.svg" width="36" alt=""> | Flip Selected Cells Winding | [SHYX_Flip_Selected_Cells_Winding.svg](SHYX_Flip_Selected_Cells_Winding.svg) |
| <img src="SHYX_Geodesic_Distance.svg" width="36" alt=""> | Geodesic Distance | [SHYX_Geodesic_Distance.svg](SHYX_Geodesic_Distance.svg) |
| <img src="SHYX_Grow_Selection_With_Similar.svg" width="36" alt=""> | Grow Selection With Similar Normals | [SHYX_Grow_Selection_With_Similar.svg](SHYX_Grow_Selection_With_Similar.svg) |
| <img src="SHYX_Polygon_Selection.svg" width="36" alt=""> | Polygon Selection | [SHYX_Polygon_Selection.svg](SHYX_Polygon_Selection.svg) |
| <img src="SHYX_Proximity_Gap_Selection.svg" width="36" alt=""> | Proximity Gap Selection | [SHYX_Proximity_Gap_Selection.svg](SHYX_Proximity_Gap_Selection.svg) |
| <img src="SHYX_Selection_Append_Patches.svg" width="36" alt=""> | Selection Append Patches | [SHYX_Selection_Append_Patches.svg](SHYX_Selection_Append_Patches.svg) |
| <img src="SHYX_Selection_Fill_Alpha_Reunion.svg" width="36" alt=""> | Selection: Fill, Alpha Wrap, Union | [SHYX_Selection_Fill_Alpha_Reunion.svg](SHYX_Selection_Fill_Alpha_Reunion.svg) |
| <img src="SHYX_Sphere_Selection.svg" width="36" alt=""> | Sphere Selection | [SHYX_Sphere_Selection.svg](SHYX_Sphere_Selection.svg) |
| <img src="SHYX_Surface_Thickness.svg" width="36" alt=""> | Surface Thickness | [SHYX_Surface_Thickness.svg](SHYX_Surface_Thickness.svg) |
| <img src="SHYX_Surface_Tip_Extractor.svg" width="36" alt=""> | Surface Tip Extractor | [SHYX_Surface_Tip_Extractor.svg](SHYX_Surface_Tip_Extractor.svg) |

### 体网格与导出

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_Extended_Feature_Edge_Mesh.svg" width="36" alt=""> | Extended Feature Edge Mesh | [SHYX_Extended_Feature_Edge_Mesh.svg](SHYX_Extended_Feature_Edge_Mesh.svg) |
| <img src="SHYX_EMesh_Reader.svg" width="36" alt=""> | OpenFOAM eMesh Reader | [SHYX_EMesh_Reader.svg](SHYX_EMesh_Reader.svg) |
| <img src="SHYX_Partitioned_Collection_Boundary_Fields.svg" width="36" alt=""> | Partitioned Collection Boundary Fields | [SHYX_Partitioned_Collection_Boundary_Fields.svg](SHYX_Partitioned_Collection_Boundary_Fields.svg) |
| <img src="SHYX_Partitioned_Collection_To_OpenFOAM.svg" width="36" alt=""> | Partitioned Collection To OpenFOAM | [SHYX_Partitioned_Collection_To_OpenFOAM.svg](SHYX_Partitioned_Collection_To_OpenFOAM.svg) |
| <img src="SHYX_Partitioned_Collection_Wsl_Simulation.svg" width="36" alt=""> | Partitioned Collection WSL Simulation | [SHYX_Partitioned_Collection_Wsl_Simulation.svg](SHYX_Partitioned_Collection_Wsl_Simulation.svg) |
| <img src="SHYX_SnappyHexMesh.svg" width="36" alt=""> | SnappyHexMesh | [SHYX_SnappyHexMesh.svg](SHYX_SnappyHexMesh.svg) |
| <img src="SHYX_Surface_to_Volume_Mesh.svg" width="36" alt=""> | Surface to Volume Mesh | [SHYX_Surface_to_Volume_Mesh.svg](SHYX_Surface_to_Volume_Mesh.svg) |
| <img src="SHYX_Tet_Mesh_Region_Partition.svg" width="36" alt=""> | Tet Mesh Region Partition | [SHYX_Tet_Mesh_Region_Partition.svg](SHYX_Tet_Mesh_Region_Partition.svg) |
| <img src="SHYX_TetGen_Mesh_Optimize.svg" width="36" alt=""> | TetGen Mesh Optimize | [SHYX_TetGen_Mesh_Optimize.svg](SHYX_TetGen_Mesh_Optimize.svg) |

### 血管与中心线

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_DataSet_To_Partitioned_Collection.svg" width="36" alt=""> | DataSet To Partitioned Collection | [SHYX_DataSet_To_Partitioned_Collection.svg](SHYX_DataSet_To_Partitioned_Collection.svg) |
| <img src="SHYX_Endpoint_Stent_Placement.svg" width="36" alt=""> | Endpoint Stent Placement | [SHYX_Endpoint_Stent_Placement.svg](SHYX_Endpoint_Stent_Placement.svg) |
| <img src="SHYX_Partitioned_Collection_Boundary_Assignment.svg" width="36" alt=""> | Partitioned Collection Boundary Assignment | [SHYX_Partitioned_Collection_Boundary_Assignment.svg](SHYX_Partitioned_Collection_Boundary_Assignment.svg) |
| <img src="SHYX_Remesh_With_Endpoint.svg" width="36" alt=""> | Remesh With Endpoint | [SHYX_Remesh_With_Endpoint.svg](SHYX_Remesh_With_Endpoint.svg) |
| <img src="SHYX_Selection_Plane_Clipper.svg" width="36" alt=""> | Selection Plane Clipper | [SHYX_Selection_Plane_Clipper.svg](SHYX_Selection_Plane_Clipper.svg) |
| <img src="SHYX_Skeleton_Extraction.svg" width="36" alt=""> | Skeleton Extraction | [SHYX_Skeleton_Extraction.svg](SHYX_Skeleton_Extraction.svg) |
| <img src="SHYX_TetGen.svg" width="36" alt=""> | TetGen | [SHYX_TetGen.svg](SHYX_TetGen.svg) |
| <img src="SHYX_Vascular_Stent_Placement.svg" width="36" alt=""> | Vascular Stent Placement | [SHYX_Vascular_Stent_Placement.svg](SHYX_Vascular_Stent_Placement.svg) |
| <img src="SHYX_Vessel_End_Clipper.svg" width="36" alt=""> | Vessel End Clipper | [SHYX_Vessel_End_Clipper.svg](SHYX_Vessel_End_Clipper.svg) |
| <img src="SHYX_Vessel_Smoothing.svg" width="36" alt=""> | Vessel Smoothing | [SHYX_Vessel_Smoothing.svg](SHYX_Vessel_Smoothing.svg) |
| <img src="SHYX_Vmtk_Centerline_Merge.svg" width="36" alt=""> | VMTK Centerline Merge | [SHYX_Vmtk_Centerline_Merge.svg](SHYX_Vmtk_Centerline_Merge.svg) |
| <img src="SHYX_Vmtk_Centerlines.svg" width="36" alt=""> | VMTK Centerlines | [SHYX_Vmtk_Centerlines.svg](SHYX_Vmtk_Centerlines.svg) |
| <img src="SHYX_Vmtk_Opening_Centerlines.svg" width="36" alt=""> | VMTK Opening Centerlines | [SHYX_Vmtk_Opening_Centerlines.svg](SHYX_Vmtk_Opening_Centerlines.svg) |

### 流场

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_Auto_Streamline.svg" width="36" alt=""> | Auto Streamline | [SHYX_Auto_Streamline.svg](SHYX_Auto_Streamline.svg) |
| <img src="SHYX_Bidirectional_Streamline_Merge.svg" width="36" alt=""> | Bidirectional Streamline Merge | [SHYX_Bidirectional_Streamline_Merge.svg](SHYX_Bidirectional_Streamline_Merge.svg) |
| <img src="SHYX_Clebsch_Map_Filter.svg" width="36" alt=""> | Clebsch Map Filter | [SHYX_Clebsch_Map_Filter.svg](SHYX_Clebsch_Map_Filter.svg) |
| <img src="SHYX_FTLE_Filter.svg" width="36" alt=""> | FTLE Filter | [SHYX_FTLE_Filter.svg](SHYX_FTLE_Filter.svg) |
| <img src="SHYX_Interactive_Stream_Tracer.svg" width="36" alt=""> | Interactive Stream Tracer | [SHYX_Interactive_Stream_Tracer.svg](SHYX_Interactive_Stream_Tracer.svg) |
| <img src="SHYX_Vector_Field_Topology.svg" width="36" alt=""> | Vector Field Topology | [SHYX_Vector_Field_Topology.svg](SHYX_Vector_Field_Topology.svg) |
| <img src="SHYX_Vortex_Criteria.svg" width="36" alt=""> | Vortex Criteria | [SHYX_Vortex_Criteria.svg](SHYX_Vortex_Criteria.svg) |

### 点云、数组与图像

| 预览 | 功能 | SVG 源文件 |
| :---: | --- | --- |
| <img src="SHYX_Array_Curve_Mapper.svg" width="36" alt=""> | Array Curve Mapper | [SHYX_Array_Curve_Mapper.svg](SHYX_Array_Curve_Mapper.svg) |
| <img src="SHYX_Array_Probability_Point_Cull.svg" width="36" alt=""> | Array Probability Point Cull | [SHYX_Array_Probability_Point_Cull.svg](SHYX_Array_Probability_Point_Cull.svg) |
| <img src="SHYX_Density_Based_Volume_Sampler.svg" width="36" alt=""> | Density-Based Volume Sampler | [SHYX_Density_Based_Volume_Sampler.svg](SHYX_Density_Based_Volume_Sampler.svg) |
| <img src="SHYX_Image_AntiAlias.svg" width="36" alt=""> | Image AntiAlias | [SHYX_Image_AntiAlias.svg](SHYX_Image_AntiAlias.svg) |
| <img src="SHYX_Image_Morphology.svg" width="36" alt=""> | Image Morphology | [SHYX_Image_Morphology.svg](SHYX_Image_Morphology.svg) |
| <img src="SHYX_Image_Teasar_Centerline.svg" width="36" alt=""> | Image TEASAR Centerlines | [SHYX_Image_Teasar_Centerline.svg](SHYX_Image_Teasar_Centerline.svg) |
| <img src="SHYX_Point_Cloud_Surface_SDF.svg" width="36" alt=""> | Point Cloud Surface SDF | [SHYX_Point_Cloud_Surface_SDF.svg](SHYX_Point_Cloud_Surface_SDF.svg) |
| <img src="SHYX_Radius_Neighbor_Count.svg" width="36" alt=""> | Radius Neighbor Count | [SHYX_Radius_Neighbor_Count.svg](SHYX_Radius_Neighbor_Count.svg) |
| <img src="SHYX_Resample_Lines.svg" width="36" alt=""> | Resample Lines | [SHYX_Resample_Lines.svg](SHYX_Resample_Lines.svg) |

## VESPA 菜单图标（128×128）

| 预览 | 文件名 | 尺寸 | 备注 |
| :---: | --- | --- | --- |
| <img src="VESPA_Advancing_Front_Surface_Reconstruction.png" width="72" alt="VESPA_Advancing_Front_Surface_Reconstruction.png"> | `VESPA_Advancing_Front_Surface_Reconstruction.png` | 128×128 PNG |  |
| <img src="VESPA_Alpha_Wrapping.png" width="72" alt="VESPA_Alpha_Wrapping.png"> | `VESPA_Alpha_Wrapping.png` | 128×128 PNG |  |
| <img src="VESPA_Boolean_Operation.png" width="72" alt="VESPA_Boolean_Operation.png"> | `VESPA_Boolean_Operation.png` | 128×128 PNG |  |
| <img src="VESPA_Delaunay_2D.png" width="72" alt="VESPA_Delaunay_2D.png"> | `VESPA_Delaunay_2D.png` | 128×128 PNG |  |
| <img src="VESPA_Hole_Filling.png" width="72" alt="VESPA_Hole_Filling.png"> | `VESPA_Hole_Filling.png` | 128×128 PNG |  |
| <img src="VESPA_Isotropic_Remesher.png" width="72" alt="VESPA_Isotropic_Remesher.png"> | `VESPA_Isotropic_Remesher.png` | 128×128 PNG |  |
| <img src="VESPA_Mesh_Checker.png" width="72" alt="VESPA_Mesh_Checker.png"> | `VESPA_Mesh_Checker.png` | 128×128 PNG |  |
| <img src="VESPA_Mesh_Deformation.png" width="72" alt="VESPA_Mesh_Deformation.png"> | `VESPA_Mesh_Deformation.png` | 128×128 PNG |  |
| <img src="VESPA_Mesh_Smoothing.png" width="72" alt="VESPA_Mesh_Smoothing.png"> | `VESPA_Mesh_Smoothing.png` | 128×128 PNG |  |
| <img src="VESPA_Mesh_Subdivision.png" width="72" alt="VESPA_Mesh_Subdivision.png"> | `VESPA_Mesh_Subdivision.png` | 128×128 PNG |  |
| <img src="VESPA_PCA_Estimate_Normals.png" width="72" alt="VESPA_PCA_Estimate_Normals.png"> | `VESPA_PCA_Estimate_Normals.png` | 128×128 PNG |  |
| <img src="VESPA_Poisson_Surface_Reconstruction.png" width="72" alt="VESPA_Poisson_Surface_Reconstruction.png"> | `VESPA_Poisson_Surface_Reconstruction.png` | 128×128 PNG |  |
| <img src="VESPA_Region_Fairing.png" width="72" alt="VESPA_Region_Fairing.png"> | `VESPA_Region_Fairing.png` | 128×128 PNG |  |
| <img src="VESPA_Shape_Smoothing.png" width="72" alt="VESPA_Shape_Smoothing.png"> | `VESPA_Shape_Smoothing.png` | 128×128 PNG |  |
