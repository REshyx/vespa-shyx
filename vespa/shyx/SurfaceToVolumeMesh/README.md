# vtkCGALSurfaceToVolumeMesh (曲面到体网格生成器)

模块 NAME `vtkSHYXSurfaceToVolumeMesh`；C++ / XML class 仍是 `vtkCGALSurfaceToVolumeMesh`。菜单 **Filters → SHYX**（**不在** Vascular 工具条）。

## 示意图

![SurfaceToVolumeMesh](../../../illustrate/SurfaceToVolumeMesh.png)

## 1. 目的、功能与算法详述

**🎯 目的与功能：**
在有限元分析及相关科学计算领域中，模型数据常常以封闭表面网格的形式提供。`vtkCGALSurfaceToVolumeMesh` 模块的主要功能是将完全由三角形组成的封闭流形表面网格（`vtkPolyData`）转化为实心的、由四面体单元构成的三维体积网格（`vtkUnstructuredGrid`）。

**🧠 核心算法（Delaunay Refinement）：**
该模块的底层计算高度依赖于 **CGAL (Computational Geometry Algorithms Library)** 几何算法库，特别是其三维网格生成包 `Mesh_3`。
- **输入要求：** 提供的三维表面网格必须是严格闭合 (Watertight/Closed) 的流形结构，且不能包含几何自相交现象。
- **算法流程：** 首先，将 VTK 数据转换为 CGAL 带特征的三维网格域 (`Polyhedral_mesh_domain_with_features_3`)，再执行 **受限三维 Delaunay 细化算法 (Delaunay Refinement)**。算法在表面与体内插入新顶点 (Steiner Points)，根据面片角度、surface Delaunay ball 半径、表面逼近误差和四面体外接球半径/最短边比等判据细化网格。输出表面是受这些判据控制的近似，不保证保留原始三角片，也不直接按单元体积或通常所说的长宽比约束。

---

## 2. 参数列表及其效果和含义

本模块提供了多种参数以精确控制生成网格的密度与几何质量：

| 参数名 | 默认值 | 含义与效果描述 |
| :--- | :---: | :--- |
| **`FacetAngle`** | 25.0 | **表面面片最小内角（度）：** 控制边界面片的形状质量下限。数值越大，最小内角约束越严格；它不是直接控制网格密度的参数。 |
| **`FacetSize`** | 0.15 | **表面面片最大尺寸：** 设定 surface Delaunay ball 的半径上限，即穿过面片三个顶点、球心位于输入表面的球的半径；不等同于三角形外接圆半径。较小的数值要求更密的表面采样。 |
| **`FacetDistance`** | 0.008 | **表面逼近误差限制：** 定义表面三角形的外心到其 surface Delaunay ball 球心之间的最大允许距离。该判据控制对输入表面的逼近，数值越小约束越严格；它不是到某个理想平面的距离。 |
| **`CellRadiusEdgeRatio`** | 3.0 | **四面体形状质量限制：** 四面体单元外接球半径与其最短边长的比值上限。越小约束越严格；该比值不能单独排除所有 sliver 四面体。当前属性范围为 `[2.01, 10]`，包含 2.01。 |
| **`CellSize`** | 0.0 | **四面体外接球半径上限**（不是四面体体积）。`0.0` 表示不施加该约束。 |
| **`DetectFeatures`** | ON | **特征边检测开关：** 启用后，算法会在剖分前对输入模型中的尖锐边与硬特征角进行探测并加以保护。针对纯圆滑且无明显几何棱角的模型（如理想球体），可将其关闭以减少前处理耗时。 |
| **`FeatureAngle`** | 60.0 | **特征角阈值（度）：** 用于特征边识别。当相邻两表面的法线夹角大于等于此阈值时，该公共边将作为特征边界予以保护保留。*仅在 `DetectFeatures` 为 ON 时生效。* |
| **`EdgeSize`** | 0.0 | **特征边采样最大长度：** 控制特征边上的分段节点采样密度。数值越小，尖锐边缘上的插值顶点越密集。设为 `0.0` 表示无显式边界长度约束。*仅在 `DetectFeatures` 为 ON 时生效。* |
