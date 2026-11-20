# vtkSHYXAdaptiveIsotropicRemesher (自适应各向同性重网格化)

## 示意图

![AdaptiveIsotropicRemesher](../../../illustrate/AdaptiveIsotropicRemesher.png)

## 1. 目的与功能算法详细解释

**目的与功能：**
这段代码实现了一个基于曲率感知的**自适应各向同性重网格化 (Adaptive Isotropic Remeshing)** 算法。主要用于对三维模型进行高质量的网格重构。在平坦区域，算法会使用较大的均匀三角形来覆盖以优化性能；而在曲率较高或细节较多的区域，算法会自动采用更细小密集的三角形以精准还原几何特征。同时，打开 **Detect feature edges** 后能够保护模型原有的尖锐特征边，避免在平滑过程中丢失（该开关默认关闭）。

**算法流程：**
本算法底层依赖 CGAL (6.0+) 几何算法库：
1. **特征检测 (Feature Detection)：** 首先扫描整个网格，根据设定的角度阈值（`ProtectAngle`），找出所有特征边，并在后续操作中施加保护约束，防止它们在网格重构时被过度平滑。
2. **构建自适应尺寸场：** 使用仓库自定义 **`FeatureAwareAdaptiveSizingField`**（ICC），**不是** CGAL 自带 `Adaptive_sizing_field`。结合 `AdaptiveTolerance` 与 Min/Max 边长，在曲率较大的区域分配较小三角形尺寸。
3. **各向同性重网格化 (Isotropic Remeshing)：** 根据上一步的自适应尺寸场，对网格进行多次各向同性重网格化迭代操作（包含顶点插入、边折叠、边翻转以及网格平滑松弛），最终输出高质量且过渡自然的网格模型。

---

## 2. 参数列表及其效果和含义

以下为算法的核心控制参数：

| 参数名称 | 类型 | 默认值 | 效果和含义 |
| :--- | :--- | :--- | :--- |
| **`MinEdgeLength`** | `double` | `0`（未设） | **ICC 尺寸场下限**（最终实际边长并非硬下限）。VTK C++ 初始为 0，`RequestData` 要求 `0 < Min < Max`。普通 ParaView 代理创建时，未显式设置的属性会从 BoundsDomain 采用 AABB 最长边的 **0.1%**；之后也可点 Reset 重新采用建议值，Scale 对当前值作倍乘。直接使用 VTK 类时必须显式设正值。 |
| **`MaxEdgeLength`** | `double` | `0`（未设） | **ICC 尺寸场上限**（最终实际边长并非硬上限）。Domain 初始值/Reset 建议约最长边的 **10%**（`scale_factor=0.1`）。 |
| **`AdaptiveTolerance`** | `double` | `0.01` | **ICC sizing 容差**。必须 > 0。**值越小**对曲率越敏感，在 Min/Max 范围内更密。 |
| **`IccNeighborhoodMode`** | `int` | `0` | **ICC 邻域模式**。`0` Mesh rings；`1` Euclidean ball。二者互斥，不会同时生效。 |
| **`IccNeighborhoodRings`** | `int` | `1` | **网格 hop 层数**（仅 Mesh rings）。`1` = 一环邻面（旧默认）。每多 1 层加上与上一层共边的面。 |
| **`IccBallRadius`** | `double` | `-1` | **ICC `ball_radius`（模型长度）**，仅 Euclidean ball 模式。`< 0`：一环邻面；`0`：平均边长 × 1e-6；`> 0`：欧氏球。不是 Expansion ratio。 |
| **`ProtectAngle`** | `double` | `70.0` | **特征边保护角度（度）**。相邻面法线夹角大于此阈值时保护该边。 |
| **`EnableRemesh`** | `bool` | `true` | 面板标签 **Enable remesh**。关掉后 `RequestData` 只算一次 ICC sizing（诊断块里的 sizing preview + 直方图）并通过 VTK↔CGAL 转换输出未做重网格的表面；不会执行 `isotropic_remeshing`，ICC 计算仍使用 CGAL。 |
| **`NumberOfIterations`** | `int` | `3` | CGAL 各向同性重网格循环次数。启用 remesh 时必须 `>= 1`。面板标签 **Remesh iterations**。 |
| **`NumberOfRelaxationSteps`** | `int` | `3` | 每轮切向松弛步数（CGAL 文档默认常为 1；本滤镜默认 3）。面板标签 **Relaxation steps**。 |
| **`DetectFeatureEdges`** | `bool` | `false` | **检测特征边**。默认关：不做 `detect_sharp_edges` / Feature mask 约束。打开后才按 `ProtectAngle` 保护尖锐边。 |

**输出端口**：0 remeshed `vtkPolyData`。1 是 `vtkMultiBlockDataSet`（Diagnostics），三个具名 block：0 Sharp features（旧端口 1）、1 Mask patch（旧端口 2）、2 Sizing ICC preview（旧端口 3，最后一轮 remesh 之前的网格）。Detect feature edges 关时特征线 block 为空；Feature mask 关时 mask block 为空。可选 Selection（输入 port 1）或标量范围只重网格一部分；空选区 = 整张表面。

局部重网格只在当前选区的顶点求 ICC。Mesh rings 或 ICC ball radius 决定参与计算的邻面，允许跨过选区边界取样。多轮重网格会跟踪拆分和折叠后的选区。诊断块保留整张表面的几何，未计算的尺寸和主曲率填 NaN。直方图使用输入网格上首次尺寸计算的样本。

选区边界自动成为约束边。`Protect constraints`（默认开）控制约束边的拆分和折叠，`Relax constraints`（默认关）控制合格的约束顶点是否可以沿约束线滑动。选区不会覆盖这两个设置。

面板其余项（ICC neighborhood / Mesh rings / ICC ball radius、Expansion ratio、Scale to range、**Sizing field scale**、ICC size histogram、Detect feature edges、Feature mask、Remesh constraints 等）见同目录 `SHYXAdaptiveIsotropicRemesher.xml`。ICC size histogram 的 **Live refresh** 默认开启；取消后直方图保持上次结果，点 **Refresh** 再按当前参数重算（`SHYXRemeshWithEndpoint` 同一控件）。**`SizingFieldScale`**（默认 1）对 clamp / expansion / Scale to range 之后的 ICC 场做整体缩放，不再夹回 Min/Max；`SHYXRemeshWithEndpoint` 同样有这项（只作用于 wall ICC，cap 仍跟墙边长）。注意 **`SHYXRemeshWithEndpoint` 的 sizing 默认与上式不同**：**Adaptive tolerance = 0.02**、**Mesh rings = 2**（`SHYXAdaptiveIsotropicRemesher` 仍为 0.01 / 1），见 `SHYXRemeshWithEndpoint.xml` / `vtkSHYXRemeshWithEndpoint.h`。

**Remesh With Endpoint 的开口尺度**：勾选 **Anchor boundary size** 且 **Protect constraints** 关闭时，**Opening boundary scales** 每个正的 cell **EndpointIndex** 一行（第一列就是这个开口编号，不是行号）。**Scale** 乘这一整圈的平均边界边长（大于 1 变粗，小于 1 变细）。输入上没有 EndpointIndex > 0 时才退回壁面边界环，第一列显示为横线。列表为空、或每一行 Scale 相同，仍走原来的统一倍数（**Boundary size scale**）。Anchor 关闭时只显示 **Boundary size scale**，乘的是开口顶点的曲率目标。Anchor 和 Protect 都开时开口冻在输入边长上，两个控件都隐藏。

**Remesh With Endpoint 的 wall / cap 开关独立**：

| Enable wall remesh | Enable cap remesh | 行为 |
| :---: | :---: | :--- |
| 开 | 开 | 重网格壁面，再重建并 remesh 所有开口的 cap。 |
| 开 | 关 | 只重网格壁面，不补 cap。 |
| 关 | 开 | 保留提取后的壁面顶点坐标及三角形连接，只重建并 remesh 所有开口的 cap。接缝边和顶点强制固定，不受 Cap protect constraints 的存储值影响；该选项在此模式灰显，Project to surface 仍可控制 cap 投影。 |
| 关 | 关 | 输出提取后的壁面及 ICC 尺寸场、边长差诊断，不执行 remesh 或补洞。 |

对已有端帽的输入，保持 **Enable endpoint cull** 开启并选择正确的 EndpointIndex 数组：先剔除旧 cap，再按壁面开口重建。未标记的开放壁面也可直接补洞。这里的“壁面保持不变”针对 cull、三角化及连通区域筛选之后的壁面；要保留多个不连通的壁面并重建其所有 cap，关闭 **Largest connected region only**。cap 尺寸由实际壁面边长及 Cap expansion ratio 决定，ICC 尺寸场仍按原流程计算，Min/Max 等参数要求不变。

---

## 3. 多轮 remesh + `collect_garbage`（踩坑记录）

适用：`vtkSHYXRemeshWithEndpoint` / `vtkSHYXAdaptiveIsotropicRemesher` 在 **`NumberOfIterations > 1`** 时，把 CGAL `isotropic_remeshing` 拆成多次 `number_of_iterations(1)`，并在轮次间可选 `recompute_curvature`。

### 现象

- **iters=1**：正常（约数秒量级，视网格而定）。
- **iters=2 且关闭** `RemeshRecomputeCurvatureEachIteration`：两轮都快。
- **iters=2 且打开** recompute：第 1 轮正常结束后，第 2 轮 `isotropic_remeshing` **长时间无返回**（像死锁；profile 心跳可持续数分钟）。
- **两个 filter 串联、各 iters=1**（第二遍输入是第一遍的 VTK 输出）：两遍都快。容易误以为「等价于单 filter iters=2 + recompute」，实际不等价。

### 排查结论（非 Expansion ratio / 非 sizing 过狠）

Profiling（当时写入 `%TEMP%/vespa_shyx_sizing_profile.log`，现已移除）表明：

1. Expansion / Dijkstra、ICC、recompute 本身都在百毫秒级，不是瓶颈。
2. 卡住点是 **第 2 次** `PMP::isotropic_remeshing` 内部。
3. remesh 前网格 `is_valid_polygon_mesh`、无退化面、非流形启发式均为正常；recompute 后的 `tooLong`/`tooShort` 比例与「快的第二 filter」几乎相同。
4. 第 1 轮 remesh 后 `Surface_mesh` 留下大量 **garbage**（实测约 removed v/e/f ≈ 9.6e4 / 2.9e5 / 1.9e5）。不压缩清理就再 remesh，CGAL 极易极慢/空转。
5. 在 remesh / recompute 前调用 **`mesh.collect_garbage()`** 后，第 2 轮恢复正常（约数秒，顶点数变化与串联第二 filter 同量级，几何非 bit-exact）。

网上相近报告多指向非法/非流形网格或 `protect_constraints` 过长约束边死循环；本案 **valid=1、protect=0**，更贴近「带 garbage 的 mesh 上连续第二次 remesh」这一类实现细节，而非文档里的经典坑。

### 与「两个 filter」的差异

| | 单 filter iters=2 + recompute | 两个 filter 各 iters=1 |
|--|--|--|
| 网格 | 同一块 CGAL `Surface_mesh` 连续 remesh | toVTK → 再 toCGAL（隐式干净网格） |
| 法向/ICC | 当前 Adaptive Remesher 会重新准备法向并更新当前选区尺寸；Remesh With Endpoint 用 `recompute_curvature`（plain `compute_vertex_normals`） | 每滤镜重新准备输入法向与尺寸场 |
| sizing 对象 | 同一 `FeatureAwareAdaptiveSizingField` 刷新 map | 每滤镜新建 |
| 无 `collect_garbage` 时 | 第 2 轮可挂死 | 不受影响（重建无 garbage） |

### 代码约定

- `vtkSHYXRemeshWithEndpoint`：wall 与 **cap** 多轮 remesh 前/后、recompute 前，若 `has_garbage()` 则 `collect_garbage()`。
- `vtkSHYXAdaptiveIsotropicRemesher`：同样在多轮 remesh 路径上清理 garbage（同一类 bug）。

### 相关 CGAL 参考（背景，非本案根因）

- [CGAL#3565](https://github.com/CGAL/cgal/issues/3565) remesh 极慢 → 非法网格  
- [CGAL#4133](https://github.com/CGAL/cgal/issues/4133) remesh never return → 非流形修复副作用  
- 官方文档：`protect_constraints` + 过长约束边 → cascade split；需先 `split_long_edges`  


## 4. 性能与并行

两个 filter 保留原有迭代次数、ICC 公式、尺寸传播规则和逐轮投影参考面。CGAL 的 split / collapse / flip 仍在单个 mesh 上顺序执行。

- **ICC / 法向**：先计算逐面的量，再计算逐顶点的法向和曲率；通过宿主 VTK 的 SMP 后端调度。`VESPA_USE_SMP=OFF` 或 VTK Sequential 后端使用顺序路径。局部选区的按需面缓存、邻域队列、访问标记和临时坐标均为工作线程私有；输出到通用 property map 时串行提交。k-ring / ball 邻域遍历复用队列和访问标记，不再逐顶点构造哈希集合。
- **输入与曲率缓存**：每个 filter 实例保留一份输入 CGAL 转换和原始主曲率。Tolerance、Min/Max、Expansion ratio、Scale to range、Sizing field scale、开口尺度变化时重做尺寸映射和传播，复用 ICC。输入对象或 MTime（含点、拓扑和数据数组）改变时重新转换；邻域、实际选区或 Feature mask 改变时重新求 ICC。重网格内部的逐轮曲率刷新仍使用当前几何，不读输入缓存。
- **直方图**：两个 filter 均有内部 `HistogramOnly` 路径，只返回尺寸样本和统计，跳过表面输出、属性插值、封口及诊断数组。面板复用预览实例，输入/选择在主线程制作独立快照，计算在后台线程完成。快速修改参数时合并待处理请求，过时结果不显示；Apply 后输入和参数相同时复用已显示结果。Live refresh 默认仍开，关闭后可手动 Refresh。
- **remesh 初始化**：连通 patch ID 首次计算后随 CGAL 拆分/折叠传播，跨轮复用。关闭 Project to surface 时跳过 CGAL 默认仍会构造的投影树。开启时保留每轮当前参考面的树，避免改变投影语义。导出网格复用面顶点缓冲，不再逐面分配 `vtkIdList`。
- **固定 cap**：`CapRemeshProtectConstraints=ON` 时，提取每个 cap 及其壁面一环，壁面一环提供原有边长种子。不同 cap 在独立 mesh 上并行 remesh，固定 seam 顶点以原始 ID 串行拼回，再统一按面积编号。cap 面通过 CGAL 在拓扑操作中传播的 face patch ID 追踪，不用“三个顶点都属于 cap”判定，避免把三个角都在开口边界上的壁面三角形重复拼回。seam 按顶点是否邻接壁面识别；没有非 seam 邻点时使用相邻壁面边长作种子，仍固定并复用原顶点。该路径减少每轮对整张壁面的扫描。关闭 cap 保护时保留整张 mesh 的原路径；封口生成本身仍顺序执行。
- **whole-mesh 松弛 / 投影（CGAL 6.1.1）**：保留 CGAL split/collapse/flip、邻域求和顺序、松弛步数，以及逐顶点移动、防翻面检查与提交顺序。逐面/逐顶点法向改为稠密临时 property map，并行计算法向和目标位置；实际移动仍串行。投影复用每轮原始参考三角形及 patch ID，用相同插入顺序构建 AABB 树，先显式构建 CGAL 默认距离加速结构，再并行查询、按原顺序提交。局部 patch 仍走 CGAL 原松弛/投影；封口路径不变。该优化不依赖日志开关，`VESPA_USE_SMP=OFF` / Sequential 后端仍顺序执行。诊断环境变量 `VESPA_REMESH_REFERENCE=1` 可恢复原几何步骤，供同输入对照。并行路径使用随网格规模增长的临时法向、目标位置和投影缓存。
- **松弛中的串行移动检查**：每次进入 whole-mesh 松弛时，并行建立按顶点排列的三角形/约束缓存，在本次松弛的各步间复用，减少逐次防翻面检查中的半边遍历和状态查询。保留顶点周围面的遍历顺序及每个面的原始起始顶点；即使循环旋转同一三角形也可能改变浮点结果，因此不重排三角形。检查始终读取当前坐标，使用原来的叉积、零向量加法、归一化、点积和退让/取消公式；不缓存会随串行移动变化的几何判定。额外缓存包括每个有效入半边的三个顶点描述符、一个约束字节及每个顶点的偏移。`VESPA_REMESH_REFERENCE_MOVES=1` 仅恢复原始移动检查，保留其它优化，供同条件对照。独立测试启用 `VESPA_REMESH_VALIDATE_MOVE_CHECKS`，逐次核对新旧检查；另检查折叠面、退化面、孤立点以及重试/取消移动的回调顺序和坐标。`move stencil preparation` 的构建耗时计入 relaxation 父阶段。
- **whole-mesh collapse / flip（CGAL 6.1.1）**：`vtkSHYXRemeshTopology.h` 是该版本 `Incremental_remesher` 的独立适配类。collapse 的初始候选筛选并行计算，仍按原边序插入同一种 Boost bimap，等优先级顺序不变；节点改用单次调用私有的 PMR pool，队列析构后释放，实际折叠和退化面修复保持串行。flip 并行预计算角度判定，使用四个有序顶点 ID 验证缓存；同时缓存只读面法向、面形状和固定的边界目标度数；每次翻边及回退都使两个受影响面的缓存失效，并复用法向检查工作区。collapse 中每次半边状态或拓扑变化都整体更新缓存代号，使所有边界/角点缓存失效，再按需重算；flip 期间边界分类保持不变。边遍历、试翻、回退和所有几何判断顺序保留。局部 patch / `VESPA_REMESH_REFERENCE=1` 关闭这些快路径。初始候选与 flip 缓存有额外临时内存，计时包含在各自父阶段。

适配类由 `scripts/generate_shyx_topology_adapter.py --source <CGAL-6.1.1/include/CGAL/Polygon_mesh_processing/internal/Isotropic_remeshing/remesh_impl.h> --output vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshTopology.h` 生成，校验原文件 SHA256；不修改外部 CGAL。升级 CGAL 时应重新审查生成规则及严格结果对照，不能直接放宽版本限制。诊断环境变量 `VESPA_REMESH_REFERENCE_TOPOLOGY=1` 单独关闭 collapse/flip 快路径，保留松弛和投影优化，供同一二进制对照。独立回归测试启用 `VESPA_REMESH_VALIDATE_TOPOLOGY_CACHE`，逐次核对边界/角点缓存与原始判定。

- **garbage**：保留轮次间 `collect_garbage()`，避免 §3 记录的极慢第二轮。

诊断文件使用 [Core 共用日志接口](../../Core/README.md)：默认开启，无需设置环境变量（`VESPA_LOG_ENABLED=0` 可关闭）；转换、ICC/缓存尺寸场、逐轮 remesh、hole fill、cap 和属性传递的阶段耗时追加到会话目录的 `remesh.log`。Windows 默认根目录为 `%LOCALAPPDATA%/VESPA/logs`，可用 `VESPA_LOG_DIR` 覆盖；三个诊断模块共享 `<UTC时间>_<PID>` 会话子目录。每行包含 UTC 时间、级别、进程/线程号和 `run` 编号，耗时统一为 `duration_ms`，逐条刷新。多次 Apply 与后台 histogram preview 分配独立 run；嵌套阶段复用其所属 run。线程安全，文件不可写时只提示一次，不影响计算。

操作级计时：CGAL **6.1.1** 且文件日志开启时，两个 filter 的壁面/主体 remesh 另记录 `parameters`、`construction`、`initialization`（含参考面投影树）、`split`、`collapse`、`flip`、`relaxation`、`projection`、`cleanup` 和 `garbage collection`。仓库内 `vtkSHYXTimedIsotropicRemeshing.h` 保留该版本的拓扑驱动，并接入上述 whole-mesh 几何优化，不改 CGAL 安装目录；其它 CGAL 版本仍调用公共原接口。默认 KD 距离加速树从首次投影查询改为显式初始化，因而对比投影耗时时也应计入 initialization。松弛额外记录每步 normals、targets 和 serial apply 子阶段。轮间曲率刷新记录为独立阶段。属性传递记录 point probe setup/probe/output copy、BuildCells、cell locator build、数组分配、质心与最近单元查询、串行数组复制、临时数据清理，沿用父 Apply 的 run 编号。**操作子阶段包含于父阶段，汇总时不能重复相加**；多个 cap 仍只记录现有整体计时。

可用 `scripts/profile_shyx_remesh.py` 在独立 pvpython 进程中运行一次首次 Apply：传入 `--plugin`、`--input`、含 `properties` 的历史 JSON `--settings`、全新 `--log-dir` 和输出 `--report`。脚本保留实际输入/输出规模、SMP 后端、插件哈希、完整参数及带日志行号的阶段记录，不覆盖模型文件。

所有三个诊断模块默认开启，旧 `VESPA_REMESH_TIMING` 启用开关不再需要。未设置新总开关及目录时，旧 `VESPA_REMESH_TIMING_LOG` 完整文件路径仍有效；设置 `VESPA_LOG_ENABLED` 后以新总开关为准（`0` 强制关闭），设置新目录后使用统一目录。旧的默认 `%TEMP%/vespa-remesh-timing-<PID>.log` 路径和阶段 stderr 镜像不再使用。

回归与基准位于 `Testing/`，可作为独立 CMake 工程构建，传入与插件一致的 `VTK_DIR`、`CGAL_DIR`、`Eigen3_DIR` 和 `TBB_DIR`。`TestRemeshPerformance --benchmark` 测量球面和双开口管道，`--dense` 保留更密的输出网格，`--serial` 使用 Sequential 后端。测试覆盖缓存与全新计算的数值一致性、几何/数据/邻域失效、局部区域和 mask、球邻域、双 cap 接缝及编号；`Testing/Preview/` 加载实际插件，验证后台预览、最新参数生效、手动刷新及面板销毁。

`TestRemeshPerformance --caps-only` 单独运行锯齿开口回归（也包含在默认回归内）：4 种开口分辨率 × 3 组迭代/投影/尺寸刷新设置，检查两个 cap 的标签、闭合流形边，以及每个受保护 seam 顶点只保留一份。旧的独立 cap 拼回实现在首个用例会报 `could not stitch protected cap to wall`；串行和 SMP 均需通过该组测试。

性能对照需区分缓存条件：默认基准在同一 filter 中先预览再 Apply，属于缓存已热的情形；GUI 后台预览持有独立的 filter，不能用这组数字代表首次 Apply。`TestRemeshPerformance --benchmark --cold-apply` 在新 filter 中使用相同输入和参数执行 Apply，包含首次转换与 ICC；`benchmark.py --cold-apply` 可交替对照两个版本。真实模型验证还应单独检查输出边界和非流形边，不能只检查输出非空。
