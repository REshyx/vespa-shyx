# PointCloudSurfaceSDF (点云到曲面有符号距离场计算)

## 示意图

![PointCloudSurfaceSDF](../../../illustrate/PointCloudSurfaceSDF.png)

## 1. 目的与功能算法详细解释

### 🎯 目的与功能
本模块的核心功能是计算离散点云 (Point Cloud) 到参考三维曲面 (Reference Surface) 的**有符号距离场 (Signed Distance Field, SDF)**。
给定输入点云集和参考曲面网格，算法计算每个离散点至参考曲面的最短空间距离。**默认开启 `TakeAbsoluteValue`，输出无符号距离**；关闭后保留 VTK 伪法线判定的符号。对闭合且法向朝外的曲面，通常为内负外正；开放、法向反转或非流形曲面上的符号不能直接解释为可靠的内外分类。计算结果将以 `SDF` 为名输出为一个单通道数组，并附加在点云数据的 `PointData` 中，供后续碰撞检测、网格重建或渲染分析使用。

### 🧠 算法解析
算法在底层通过 VTK 的几何距离评估类实现计算：
1. **空间定位引擎**：核心依赖 `vtkImplicitPolyDataDistance` 过滤器。该类通过构建单元定位器 (Cell Locator) 来加速空间搜索，以快速定位距离每个测试点最近的曲面网格单元。
2. **伪法线加权 (Angle-weighted Pseudonormals)**：利用角度加权伪法线判定距离符号。该方法在边和顶点附近综合邻面法线，但不保证开放或非流形表面的内外分类。若输入曲面未提供面法线 (Cell Normals)，底层管线将自动计算法线。
3. **多线程并发**：在计算规模巨大的点云距离场时，算法使用 `vtkSMPTools::For` 将点云数据分块，利用多线程并发执行距离评估函数 (`EvaluateFunction`)，大幅缩短整体计算耗时。

## 2. 参数列表及其效果和含义

相关接口定义如下：

| 端口/方法名称 | 数据类型 / 作用 | 效果与含义 |
| :--- | :--- | :--- |
| **Input Port 0 (`PointCloud`)** | `vtkDataSet` | 待求值点云。采样全部点。 |
| **Input Port 1 (`ReferenceSurface`)** | `vtkDataSet` | 参考曲面。非 PolyData 会先抽表面。单元数为 0 时本滤镜报 `Surface has no cells.`；参考输入仍须包含可供 VTK 距离计算的表面面片，只有点或线并不是有效参考曲面。Python：`SHYXPointCloudSurfaceSDF(PointCloud=…, ReferenceSurface=…)`。C++ 仍可用 `SetSourceConnection`。 |
| **TakeAbsoluteValue** <br>*(默认 ON)* | `bool` | 勾选后对 SDF 取绝对值（无符号距离）。关闭则保留有符号距离（闭合且法向朝外时内负外正）。 |
| **输出数组 (SDF)** | `vtkFloatArray` | 计算的最终产出。结果输出的点属性 (`PointData`) 中将新增或更新一个名为 `SDF` 的单通道浮点数组。 |