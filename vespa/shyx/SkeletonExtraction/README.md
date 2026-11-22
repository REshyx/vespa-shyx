# 🦴 SkeletonExtraction (3D骨架提取)

## 示意图

![SkeletonExtraction](../../../illustrate/SkeletonExtraction.png)

## 1. 目的与功能算法详细解释

**目的**： 
本模块（**vtk.module** `vtkSHYXSkeletonExtraction`，实现类 **`vtkCGALSkeletonExtraction`**）从闭合 3D 三角表面提取一维曲线骨架。

**算法与流程**： 
底层计算依赖于 **CGAL (Computational Geometry Algorithms Library) 的平均曲率流骨架化 (Mean Curvature Flow Skeletonization)** 算法。整体处理工作流包括以下步骤：
1. **数据结构转换**：将输入的 VTK `vtkPolyData` 数据结构转换为 CGAL 所支持的表面网格 (Surface Mesh) 结构。
2. **连通性与闭合性验证**：严格验证输入网格的闭合状态。非闭合或非流形的模型不满足该骨架化算法的输入要求。
3. **曲率流收缩 (Contraction)**：利用平均曲率流迭代作用于表面网格。在此过程中，表面沿法向向内部收缩，直至网格坍缩收敛为一维的骨干结构。
4. **图结构转换与输出**：将 CGAL 提取出的一维骨架图结构（包含顶点与边连接关系）重构为 VTK 的多段线单元 (`vtkPoints` 及 `vtkLine`)，并输出至管线。
5. **可选端帽后处理 (`AppendCapEndpoints`)**：若输入已带端帽标记（如 Vessel End Clipper 写出的 cell `EndpointIndex`：体部 -1、端帽 1..n），将首分量 **> 0** 的连通片各收成一个面积加权中心，再连到骨架折线上最近的点。若最近点落在边内部，会插入顶点并拆开该边，保证新枝与骨架连通。接到的骨架顶点在加 stub **之前**度数 **> 1**（边内插点后为 2，或接到分叉/干线内点）时，视为开了新分支而不是续上叶端：该 stub 在 cell 数组 **`NewCapBranch`** 上标为 1（其余为 0），并 warning。用于把 MCF 骨架延伸到开口，类似 VMTK 的 Append End Points；默认关闭。

---

## 2. 参数列表及其效果和含义

以下为控制骨架提取过程的核心参数：

| 参数名 | 类型 | 默认值 | 含义与效果 |
| :--- | :---: | :---: | :--- |
| **MaxTriangleAngle** | `double` | 110.0 | **最大三角形角度 (度)**。在曲率流收缩过程的局部重网格化 (Remeshing) 中，内角超过此值的退化三角形将被拆分，以维持数值计算的网格质量。 |
| **MinEdgeLength** | `double` | **0.001×包围盒最长边** | **最小边长限制**。局部重网格化过程中，长度短于该值的边缘会被执行折叠操作。自动规则为输入**轴对齐包围盒最长边**的 **0.001** 倍，与 ParaView 内置 `vtkSMBoundsDomain` 的 `scaled_extent`（`scale_factor=0.001`）一致；属性默认 `0` 与手动填 `0` 均表示自动。ParaView 属性面板会在该数值旁显示与 Stream Tracer 等滤镜相同的**缩放**与**按数据重置**控件。仅 **大于 0** 时按该绝对长度使用。 |
| **MaxIterations** | `int` | 500 | **最大迭代次数**。限制平均曲率流收缩步骤的最高循环次数。此参数用于防止在某些复杂几何体上出现无法收敛的过度计算耗时。 |
| **AreaThreshold** | `double` | 1e-4 | **面积变化阈值比率**。对应 CGAL `area_variation_factor`：单次收缩迭代前后的面积差绝对值除以输入原始表面积，小于该阈值时停止；也受 `MaxIterations` 限制。它不是收缩后剩余总面积与初始面积的比值。 |
| **QualitySpeedTradeoff** | `double` | 0.1 | **质量与速度的权衡系数 (w_H)**。较小的值能够提升系统收敛速度，但提取出的骨架平滑度可能下降；较大的值有助于提高骨架的最终拓扑和几何质量。 |
| **MediallyCentered** | `bool` | true | **是否向中轴靠拢**。启用后，在收缩过程中加入向输入网格近似中轴的吸引项；结果是中轴近似，不保证严格的几何中轴。 |
| **MediallyCenteredSpeedTradeoff**| `double` | 0.2 | **居中平滑度权衡 (w_M)**。仅在开启 `MediallyCentered` 时有效。较高的值能够使生成的骨架更加逼近精确的内侧轴 (Medial Axis)，但也可能适度增加迭代收敛的耗时。 |
| **AppendCapEndpoints** | `bool` | false | **接到端帽中心**。开启后，把 cap 数组（默认 cell `EndpointIndex`）首分量 > 0 的每个连通片中心连到骨架上最近的点（必要时拆边）。接到的点度数 > 1 时当作新分支：cell **`NewCapBranch`** = 1 并 warning；接到叶端（度 1）则视为续支，该 stub 为 0。适合已封口网格；数组缺失或没有正值单元时跳过并告警。 |
| **CapEndpointArrayName** | cell array | `EndpointIndex` | **端帽数组**。仅在 `AppendCapEndpoints` 开启时使用；墙体约定为 ≤ 0。 |

## 3. 收缩内循环优化

CGAL **6.1.1** 使用模块内的 `vtkSHYXMeanCurvatureFlowSkeletonization.h` 适配实现：

- 同一轮 `contract_geometry()` 内，LHS 和 RHS 共用一次中轴吸引点的内外判定；每轮只建立一个按需构建的 AABB 查询结构。网格移动、拆边、折边后，下一轮重新判定，结果不跨轮复用。
- 原始顶点 ID 到连续求解行号的映射改为直接索引的 `std::vector<int>`。每轮仍按原来的活动顶点遍历顺序赋值，保留拆边后递增的原始 ID，折边留下的空位不读取。

收缩参数及默认值、矩阵系数、Eigen 求解器、遍历顺序、重网格化与收敛规则均保持原样。系统安装的 CGAL 不作修改；其它 CGAL 版本自动使用原始实现，升级后需重新审计再启用适配。

精确回归、基线/优化版本的独立进程计时及测量结果见 [Testing/README.md](Testing/README.md)。
