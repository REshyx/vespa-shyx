# TetGen (vtkSHYXTetGen)

## 示意图

![TetGen](../../../illustrate/TetGen.png)

## 1. 目的与功能算法详解 (Purpose & Algorithm)

`vtkSHYXTetGen` 是一个主要用于执行三维网格生成的过滤器 (Filter)。其核心目标是将**封闭的三维表面网格**转换为实心的**四面体体积网格**。

**核心目的**：
该模块接收封闭水密的表面三角面片数据（`vtkPolyData`），输出实体四面体网格（`vtkUnstructuredGrid`）。质量取决于输入和约束；破洞、自交或互不兼容的约束可能使 TetGen 失败。封装层捕获 TetGen 的整数异常并通过 VTK 报错返回，不向调用方保证抛出异常，也不保证所有输入都达到目标质量。

**底层算法**：封装 **TetGen**。默认路径是带质量约束的四面体网格，**`UseCDT` 默认 OFF**；默认 **Preserve Surface / Nobisect ON**（`-Y`）。`-D` CDT 是高级选项，与 Nobisect 互斥。`-a` 仅当 **Use max volume**（`LimitMaxVolume`，默认 OFF）且 `MaxVolume > 0` 时传入。

**内部顶点（`InteriorPointMode`）**：质量细化 vs 指定管线节点上的点。

| 取值 | 含义 |
| :--- | :--- |
| **Quality (Steiner points)**（默认 0） | 现有质量细化路径，内部可插 Steiner 点。 |
| **Prescribed pipeline points**（1） | 表面顶点 + **Interior points** 下拉所选管线节点的点；不选节点则只用表面顶点。强制保表面、禁止 Steiner 点（`-YS0O0`）。本滤镜**不**计算骨架；把 **SHYX Skeleton Extraction** 等已有节点选进下拉即可。 |

其基本工作流程为：
1. **数据解析**：将传入的 VTK 表面三角面片数据解包并转换为 TetGen 内部计算所支持的域定义结构。
2. **四面体化填充**：调用 TetGen 的 PLC 四面体化与可选质量细化。保表面、禁止 Steiner 点等约束可能限制可达到的质量，结果仍需检查。
3. **约束兼容性**：算法在生成内部四面体的同时，需要评估是否保留原始表面网格节点。这通常取决于表面特征约束规则（是否允许插入新的 Steiner 顶点以优化表面形貌）。
4. **输出装配**：将 TetGen 输出的网格坐标与单元结构重组为 VTK 兼容的非结构化网格。

---

## 2. 参数列表及其效果与含义 (Parameters)

以下参数直接对应 TetGen 算法库中的各个控制标记（Switch），用于调节最终的网格输出质量与特性：

| 参数名 | 默认值 | 对应TetGen开关 | 含义与效果 |
| :--- | :---: | :---: | :--- |
| **LimitMaxVolume** | `OFF` | `-a` | 是否把 `MaxVolume` 传给 TetGen。默认关。 |
| **MaxVolume** | `0.0` | `-a` | **最大四面体体积**。仅当 LimitMaxVolume ON 且本值 > 0 时传入。 |
| **MaxRadiusEdgeRatio** | `1.8` | `-q` | 外接球半径/最短边长上限；正值建议 ≥1.2，介于 0 与 1.2 时实现回退为 1.8。设为 0 可取消显式比值限制；但若两项质量限制都为 0、表面密度 sizing 仍开，则自动用 1.8 启用质量细化。 |
| **MinDihedralAngle** | `0.0` | `-q` | 最小二面角（度）；XML/Setter 范围为 [0,89]，0 不加此限制。 |
| **Nobisect** | `ON` | `-Y` | **禁止插入表面顶点**。开启此项后，算法严格保留输入模型的表面三角面片，不会在表面或边界上插入额外的顶点 (Steiner Points)，保证原始拓扑被完整保留。 |
| **UseCDT** | `OFF` | `-D` | **采用边界质量约束细分**。该选项与 `Nobisect` 参数功能互斥。激活后，算法可以在兼顾表面约束的条件下进一步细分表面网格并优化质量。 |
| **CDTRefine** | `7` | `-D#` | 细化方案位掩码：bit 1 为约束段、bit 2 为面、bit 4 为体内细化，7 为三者全开。不是越大越精细的等级；仅质量模式开启 UseCDT 且关闭 Preserve Surface 时生效。 |
| **DoCheck** | `OFF` | `-C` | **几何一致性校验**。启用后，TetGen 将在运算结束前检查网格的拓扑有效性，排查是否存在重叠面、自交叉等劣质几何结构。 |
| **Epsilon** | `1e-8` | `-T` | **共面测试容差系数**。浮点计算过程中的微小容差值，主要用于几何判定中确定多个点或面是否处于相同的空间平面。 |
| **InteriorPointMode** | `0` | （模式） | **内部顶点**。0 质量 Steiner；1 表面顶点 + Interior points 管线下拉（空则仅表面）。模式 1 强制 `-YS0O0`。 |
| **InteriorPoints** | （可选） | 管线节点 | 面板下拉选 pipeline 节点（`input_selector`，与 Snappy Feature edges 相同），其顶点作为允许的内部点。 |
| **ConstrainInteriorEdges** | `ON` | 输入 `edgelist` | 模式 1：若所选节点含折线，则作为内部约束段。 |
| **InteriorSurfaceClearance** | `0`（自动） | — | 模式 1：丢掉距任一表面顶点近于该距离的源点。`<=0` 为包围盒最长边的 0.001 倍。 |
| **UseSurfaceDensitySizing / SurfaceSizingScale** | `ON / 1.0` | `-m` | 质量模式下，以表面顶点相邻三角边长均值乘 Scale 作为尺寸场；必要时自动开启 `-q`。指定内部点模式不使用。 |
| **ProbeInputPointData** | `ON` | 后处理 | 用输入表面点数组 probe 到体网格点；体内点未命中表面时由 `vtkProbeFilter` 给出无效采样，可查看 `vtkValidPointMask`。 |
| **MaskArrayEnabled / MaskArrayName** | `ON / EndpointIndex`（cell） | 后处理 | 在输入的副本上按首分量 >0 二值化所选数组，各分量均写同一 0/1，再将 cell 数组转为点数组用于 probe。普通表面若没有此数组，应关 Mask array 或选择实际存在的数组，否则后处理会报错。 |

## TetGen Mesh Optimize

同模块的 `vtkSHYXTetGenMeshOptimize` 接受已有四面体网格。默认 `OptIterations=0` 只做翻转优化；把它调大将启用可插入内部 Steiner 点的改善循环。因此“无新顶点”只适用于默认的 flip-only 路径。`OptMaxAspectRatio` 默认 20，`OptMaxFlipLevel=3`，`OptScheme=7`，`NoJettison=ON`；完整属性见 `SHYXTetGenMeshOptimize.xml`。
