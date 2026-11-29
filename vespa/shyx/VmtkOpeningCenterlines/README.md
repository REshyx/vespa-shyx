# vtkSHYXVmtkOpeningCenterlines

从开口种子点算 VMTK 中心线。需 `VESPA_USE_VMTK`。端口 0 可选中心线/网络，端口 1 Opening seed points（首次显示默认 **Point Label**，不是 Point Gaussian）。面板 `shyx_openings_table`。

创建节点并显示属性面板时自动识别开口，无需先 Apply。**Refresh** 使用当前 Input 和 Threshold array（包括尚未 Apply 的设置）强制重新识别，始终在独立临时代理上关闭 Calculate centerline，不改变实际输出，也不重算 VMTK / Voronoi。选好 Inlet、Remove 和 Extra 角色，打开 Calculate centerline 后 Apply 一次即可计算中心线。

同一阈值数组刷新时按开口名称保留仍存在的 Inlet、Remove 和 Extra 设置；新增开口默认未勾选，消失开口被移除。更换阈值数组会清除旧角色；刷新后重新选择的角色可在一次 Apply 中生效。重新打开已执行节点的面板和加载状态保留保存的设置。

开口列表的 **Area** 列显示开口面片的表面积（逐三角形面积求和，多边形先三角化，单位为输入坐标单位的平方），包括已 Remove 的开口。默认按 **Seed point** 的 SurfacePointId 升序；点击 **Seed point** 或 **Area** 表头按对应数值排序，再次点击切换升降序。Refresh、Apply、增删 Extra 列保留当前排序方式，角色与定位按钮始终对应同一开口。`OpeningAreas` 只读信息属性提供按开口名称对应的面积。

开口列表每行末尾提供与 EndClipper 相同图标的 **Zoom to Data** 按钮。点击后，相机沿该开口面片的法向正对端口，焦点和旋转中心移到面片质心，开口直径约占视图短边的六成（透视、平行投影均支持）。法向取面片有向面积之和，依赖输入面的绕序；退化面片保留当前观察方向。已勾选 **Remove** 的开口仍可定位，增删 Extra 列后按钮保持在行末。定位读取当前识别预览或最近一次 Apply 生成的开口信息，不重新计算中心线。

**Centerline method**（需打开 Calculate centerline）：

- **Voronoi tree (source–target)**：VESPA adapter 编排 VTK Delaunay、Voronoi 几何及 VMTK 数值更新和回溯，封闭面 + inlet/outlet 种子。环只保留代价更低的一臂。一条 cell = 一条 source→target 路径（父血管段上多条路径重叠）。多 inlet 时每个 target 只接到代价最低的那个 source，其它 source 可能没有路径。
- **Extra_n 列**：开口表 **Add Extra** 追加 Extra_1、Extra_2…（最多 16 列），**Remove Extra** 删掉最后一列。每列默认 **——**，可改成 **in** / **out**。树算完后，同一 Extra_n 里每个 in 连到该列每一个 out（多对多，各列互不影响）。Voronoi 几何、PoleIds、邻接和代价缓存在这个滤镜上。只修改 Extra 时复用原主树结果，仅为 Extra 各入口求解 Fast Marching 和回溯。
- **Network (punch openings, keep loops)**：把 Threshold 数组（默认 `EndpointIndex`）幅度 > 0 的单元从副本上删掉，每个端帽变成边界环，再跑 `vtkvmtkPolyDataNetworkExtraction`。不使用 inlet/outlet 勾选。一条 cell = 图上的一条分支。

### 内部种子引导路径

Voronoi 模式提供 **Add extra inner seed point**（默认关闭）。先计算一次中心线，再勾选此项，
在列表里 **Add path** / **Remove selected**。每个 item 固定一条 **A → P → B** 引导路径。
单击只选一条；Ctrl+点击切换条目，Shift+点击按范围多选。每个选中的 item 同时高亮并显示自己的三个可拖动手柄。
坐标表编辑当前条目（最后点击、仍在选中集合里的那条）。**Remove selected** 删除所有选中条目。

**Add path** 按当前相机视野初始化：在投影落入视口的可吸附中心线点中，沿屏幕跨度较大的方向
取靠近可见范围 1/3 和 2/3 的两个位置作为 A、B，P 放在二者中间。平移、放大后仍在当前视野内
放置；若视野内没有两个分开的中心线位置，则把 A/B 放在视图焦平面上，后续拖动再吸附。
初始化不会移动相机或计算中心线。

- **A、B**：拖动释放时，按当前相机投影到屏幕后的像素距离，吸附到原主树及开口 Extra 路径的
  最近中心线采样点，也支持列表中前面已生成的内部路径。投影重合时优先靠近相机的点，
  不拾取血管壁。透视和平行投影均支持。正在拖动的那条及其后面的项不作为接点目标，避免自连接或循环依赖。多选时每条路径仍按自己在列表中的位置吸附。
  坐标表中的世界坐标编辑仍使用三维最近点；没有可用屏幕投影时也回退到三维最近点。
  它们可以位于 Voronoi 边内部，不必是 Voronoi 顶点。端帽追加段使用对应 pole 的映射。
- **P**：拖动和坐标编辑时不吸附；**Apply** 时，映射到完整缓存 Voronoi 中欧氏距离最近的
  可寻路节点（有限坐标、正半径/代价且有邻接，排除孤立节点）。手柄显示计算后的 P，
  状态行显示该节点的位置；坐标表和状态文件保留原始编辑位置，便于继续调整。
  调整 A/B 时，未修改的 P 继续显示吸附后的坐标；手柄和三点预览线使用相同显示位置。
  拖动 P 释放后，仅将旋转中心移到 P；相机位置、焦点、观察方向和缩放保持不变，画面不跳动。
- **Apply** 从 P 传播，再分别回溯 A、B，拼成一条经过 P 的路径。只进行传播和回溯；
  多条内部路径按列表顺序生成，每条成功后加入后续路径的接点集合；删除或修改前面的项后，
  后续项在本次结果上重新定位，不使用已经删除的旧线。
  **连续未变化的前缀会缓存**：新增第 3 条时复用前两条；修改第 2 条时复用第 1 条，重算第 2 条及后续项；
  删除末尾项或仅切换后处理时，保留项不重跑 Fast Marching。缓存保存原始补线和状态，不保存每条路径的全图传播数组。
  Voronoi、基础中心线坐标/拓扑/半径/边映射变化会使缓存失效。关闭再开启且输入未变化时仍可复用，状态文件不保存内存缓存。
  原主树和 Voronoi 满足缓存条件时复用（新增路径仅做种子定位、传播和回溯）。路径两端与原中心线的对应采样点精确合并成共享顶点，
  不按近点容差焊接相邻血管。端口 0 的 cell 数组 **InnerSeedPathId** 用零基列表索引标识补线，
  原路径为 -1；删除 item 后索引随列表更新。
- 未选中的引导路径以较淡的线显示；每个选中项都显示三个手柄，P 可自由移动。编辑、选中、增删均不
  执行中心线计算；点击 Apply 后更新结果。关闭勾选保留列表，下一次 Apply 不输出这些补线。
  **Reset** 恢复最近一次 Apply 的勾选和坐标；重新打开面板/保存状态保留列表。

把 P 放进漏掉的环臂，可以补回源→汇树没有覆盖的路径。单个途经点不保证自动选出整个缺失环臂；
仍需检查结果并调整 A/P/B。无法从 P 到达 A/B 或回溯停滞时，该 item 单独跳过并显示状态，
其它 item 和原中心线仍保留。该编辑器使用与现有支架手柄相同的本地客户端数据访问方式。

**Centerline post-process**（需打开 Calculate centerline；默认全关，顺序固定：attributes → branches → geometry）：

- **Compute attributes**：`Abscissas`、`ParallelTransportNormals`
- **Extract branches**：`CenterlineIds`、`TractIds`、`GroupIds`、`Blanking`（面向 Voronoi 重叠路径；Network 会丢掉 `Topology`）
- **Compute geometry**：`Length` / `Curvature` / `Torsion` / `Tortuosity` 与 Frenet 三轴

要把多条重叠的源→汇路径合成共享顶点的树，或对重叠线做 polyball（不 Merge 时胯部更圆），不要在这里勾 Extract branches，把端口 0 接到 [Centerline Merge](../VmtkCenterlineMerge/README.md)。

参数见同目录 `SHYXVmtkOpeningCenterlines.xml`。

## 性能与并行

优化实现位于本模块的 `vtkSHYXVmtkCenterlineAdapter`、`vtkSHYXVmtkVoronoiData` 和
`vtkSHYXVmtkCenterlineSolver`，通过 VMTK 的受保护数值更新与回溯接口复用计算规则。

- 首次构造并行计算四面体外接球、内部判定、面邻接、Voronoi 多边形和 PoleIds。筛选和 Voronoi 共用一次外接球计算，并按原遍历顺序输出单元和选择极点。
- 缓存保存只读 Voronoi 数据和邻接，释放完整四面体网格。命中缓存时复用引用，省去法线计算和几何深拷贝。点、拓扑或 Flip Normals / 定位器设置变化会使缓存失效。
- 原主树另缓存一份后处理前的独立数据快照。几何、实际入口/出口点序列、Append End Points 和 Stop FM at Target 都未变化时复用主树，跳过主树的 Fast Marching 和回溯；只修改 Extra 或后处理开关不会使原始主树缓存失效。点/拓扑、Flip Normals、实际 Delaunay 后端等使 Voronoi 缓存失效时，同时清除主树缓存。深拷贝隔离缓存、后处理和下游输出。
- Fast Marching 复用预建邻接，保持原最小堆、数值更新及访问顺序。每次实际求解独立保存传播时间，回溯直接读取该结果。
- 不同出口的回溯通过 `vtkSMPTools` 并行，采样仍为每候选边 250 次。每个工作线程拥有独立数组包装及输出，最后按出口顺序合并。
- Extra 各入口独立求解，共享只读几何。每次启动前查询当前可用内存，以其一半作为传播工作数组/堆的预算，按每个 Voronoi 点约 40 字节估算每次求解需求；并发数同时受任务数、VTK SMP 线程数和最多 4 次求解限制。无法查询可用内存时回退到 512 MiB 预算，低内存时至少串行执行一个任务。结果按原列顺序、入口顺序一次性合并。
- 高级选项 **Delaunay backend**：默认 **CGAL parallel**，使用 CGAL 精确谓词、TBB 并行插入及空间锁构造三维 Delaunay，再接入相同的内部四面体筛选、Voronoi 和 VMTK 求解。需要 `VESPA_USE_CGAL=ON` 且构建中存在 `CGAL::TBB_support`；缺少支持的构建自动默认 **VTK** 并禁用后端选择器，VTK/Network 仍可使用，脚本强行选择 CGAL 会明确报错。可手动切回 VTK；已有状态文件中显式保存的后端选择仍被保留。
- **Octree Delaunay locator** 是 VTK 后端的增量八叉树定位器，默认关闭。选择 CGAL 后此项禁用，CGAL 使用自己的空间搜索；两者是替代路径，不能叠加加速。切换后端使 Voronoi 缓存失效，CGAL 模式下修改未使用的 Octree 开关不会重建缓存。
- CGAL 保留表面点编号，不插入额外顶点；精确重合点确定性地使用第一个点为代表，重复点种子映射到同一 Voronoi pole。CGAL 只合并精确重合坐标，不使用 VTK locator 的近点容差。对近重合、共球或其他退化点集，后端可能产生不同四面体和中心线；不保证与 VTK 逐点一致。CGAL 并行插入的单元枚举次序也不固定。
- CGAL 插入使用非阻塞空间锁，在独立 TBB task arena 中最多使用 8 个线程，不修改 ParaView 全局线程设置。按空间排序后每批最多插入 65,536 点；每点最多尝试 64 次，每次失败和异常退出都释放本线程全部空间锁。仍冲突的点在该批所有工作线程退出后串行补插，不丢点、不无限重试。此限制针对高并发、CPU 竞争时的持锁等待与重试饥饿；不能仅把 CGAL 默认优先级阻塞锁换成非阻塞锁而保留无限重试循环。
- 日志在构造开始时写明实际后端，并分别记录 CGAL 点准备、并行插入（含排序及串行补插）和 VTK 导出耗时。插入开始记录锁策略、重试上限及局部并发限制，批次间报告已插入点数、累计抢锁失败 `lock_failures` 和串行补插点数 `serial_deferred`。`tbb_max_concurrency` 是 TBB 默认并发上限，`arena_concurrency` 是本阶段局部上限，均不代表实测参与计算的线程数。
- CGAL 细分日志记录点准备、空间排序、种子插入、每批并行插入、串行补插、VTK 导出和 CGAL 四面体数据释放的开始/结束与分段耗时，并打印空间锁网格尺寸和包围盒。批次日志包括排序后点区间、真实完成插入数/总点数和百分比、并行处理数、抢锁失败次数、待补插/已补插数，以及串行阶段正在处理的原始点 ID。`inserted` 包含种子、并行成功和已完成补插，`parallel_processed` 包含并行阶段已尝试完的点（含留待补插者），两者不能混作同一进度。
- 开启文件日志后，后台每 5 秒向 `centerlines.log` 写一次 `event=heartbeat`：当前阶段、阶段/总耗时和上述原子计数，以及观察到的已完成点数不变时长。`early_lock_failures` 为定位提示/待插入点抢锁失败，`zone_lock_failures` 为插入区域抢锁失败，导出阶段另有已导出/总四面体数。即使尚未完成整个批次，也能区分空间排序、抢锁重试与串行补插。心跳只读取原子计数，不访问正在修改的 CGAL 拓扑、不向 GUI 输出；阶段边界仍显示在 Output Messages。计数采样是近似快照。中心线文件日志默认开启（`VESPA_LOG_ENABLED=0` 可关闭），失败退出会记录 `event=aborted` 及最后阶段。

日志另记录 `main_tree_cache=hit/miss` 及原始主树快照读写耗时。Extra 批次记录任务数、计划并发数、可用内存、估算工作集和预算，以及每个任务的起止和实际并发峰值 `peak_active_solves`。

Output Messages 逐阶段输出法线、Delaunay、内部筛选、Voronoi、邻接及代价、Fast Marching、
回溯和缓存复用耗时。`Cache copy` 命中路径计时的是引用复用操作。日志包含四面体数、Voronoi 点数和多边形数。

内部路径另记录 `inner_prefix_cache=hit|partial|miss`、`requested`、`reused`、`recomputed` 和
`fast_marching_solves`，以及准备/定位器、Fast Marching、回溯、合并的分段耗时。
全部命中时 `fast_marching_solves=0`，并跳过全图种子定位器准备；新增一条通常为 `recomputed=1`、
`fast_marching_solves=1`。未变化的失败状态也会复用，调整点或输入后才重试。

Voronoi 计算使用 [Core 共用日志接口](../../Core/README.md)。中心线诊断文件默认开启，
无需环境变量；阶段耗时和规模信息自动追加到会话目录中的 `centerlines.log`。
全部三个诊断模块统一默认开启，相当于未设置时使用 `VESPA_LOG_ENABLED=1`；启动前设为 `0` 可关闭。
Windows 默认根目录为 `%LOCALAPPDATA%/VESPA/logs`，可用 `VESPA_LOG_DIR` 覆盖；
三个诊断模块共享 `<UTC时间>_<PID>` 会话子目录。Linux/macOS 的根目录为
`$XDG_STATE_HOME/VESPA/logs` 或 `~/.local/state/VESPA/logs`，环境缺失时回退系统临时目录。
每次计算使用独立 `run` 编号，树和并行 Extra 任务共享该编号；Extra 记录带列号、入口上下文。
日志逐条刷新，阶段耗时统一为毫秒；多次计算追加到同一个文件，不再每次新建日志。
Output Messages 在启用文件日志时提示实际完整路径；关闭文件日志仍显示原有诊断信息。
文件保存在执行过滤器的进程所在机器，写入失败提示一次且不影响计算。

### 后端验证

`Testing/CMakeLists.txt` 是独立测试工程：配置时指定 `VTK_DIR`、`CGAL_DIR`、`Boost_DIR`、`TBB_DIR`，
构建 Release 后运行 `ctest --test-dir <build> -C Release --output-on-failure`。
测试覆盖原始点编号、精确重复点、四面体朝向、空外接球条件、平面/非有限坐标拒绝和无 CGAL 构建的报错。
`TestInnerSeedPaths` 使用 VMTK（另可指定 `VMTK_DIR`），验证最近有效节点、边内接点、共享端点形成闭环、
不覆盖原始 P、不可达/非法 item 隔离及清空列表。
`TestCGALLockRecovery` 使用 32 线程和单个空间锁制造高冲突，并强制触发串行补插；验证批次进度、无残留锁、完整顶点及原始 ID、CGAL 有效性，且逐四面体与串行结果比较。

`ParaViewPlugin/Testing/InnerSeedPaths` 是独立 Qt 集成测试工程，配置 `ParaView_DIR`、`Qt6_DIR`、
`TBB_DIR`（如需）及 `VESPA_PLUGIN`。它加载真实插件并计算带端帽的弯管，检查列表增删改、选中、
P 自由移动、A 释放吸附的实际鼠标事件、Apply、后处理后的高亮、Reset、重开面板及关闭保留列表；
运行后生成 `inner-seed-editor.png` 供复查。

`Testing/test_delaunay_backends.py` 用 `pvpython` 加载真实插件，对同一份带 `EndpointIndex` 端帽的
中等规模 `.vtp` 比较 VTK + Octree 与 CGAL parallel，并打开 attributes / branches / geometry。
参数为 `--plugin <dll> --input <vtp> --output <新目录>`；默认选 3 个出口以限制测试耗时，
`--max-outlets 0` 使用全部开口（最大端帽为入口）。输出两份中心线、CGAL 可复查的 `.pvsm`、
`report.json` 和逐阶段日志，同时检查后处理数组、有限坐标/正半径、缓存复用和后端切换失效。

## 端口 0 数组含义

几何：点是中心线上的采样点；cell 是一条 polyline。着色/筛选时看清数组是 **Point Data** 还是 **Cell Data**。

### 算完中心线就有

| 数组 | 位置 | 何时出现 | 含义 |
|------|------|----------|------|
| `MaximumInscribedSphereRadius` | Point | 两种方法都有 | 该点处管腔半径。**Voronoi** 是真正的最大内切球半径（MISR）。**Network** 是推进虚拟球的局部半径估计，不是 MISR，只是同名。 |
| `Topology` | Cell，2 分量 | 仅 Network | 这条分支两端接到图上的哪两个节点：`(node0, node1)`。**-1** 自由端（推进球停住）；**0** 多半是开口；**>0** 分叉节点编号。编号在退化分叉清理后会压缩，可能和「开口 = 0」撞号，端点也不保证都带 `-1`。更稳的连通关系应看分支端点几何，不要当精确邻接表。 |

Voronoi 的 Eikonal / 代价等写在内部 Voronoi 图上，不出现在端口 0。
原始 Voronoi 路径同时保留 `EdgeArray` / `EdgePCoordArray`，供内部引导路径恢复采样点的
Voronoi 边位置；Append End Points 的端帽点继承其相邻 pole 的映射。

### Compute attributes

先于 Extract branches 勾选，弧长才会从入口连续穿过分叉；若先切分支，每段 tract 的弧长从 0 重计。

| 数组 | 位置 | 含义 |
|------|------|------|
| `Abscissas` | Point | 沿**当前这条 cell**从起点累计的弧长（曲线坐标 s）。用来在同一分支上取等间隔截面、对齐不同中心线。 |
| `ParallelTransportNormals` | Point，3 分量 | 沿切向平行运输的法向。和切向组成随体标架，避免 Frenet 法向在接近直线处翻转。后续把截面/图像绕中心线展开（mapping）时用这个，而不是原始 Frenet 法向。 |

### Extract branches

把互相套着的 source→target 路径切成 tract，再按「是否落在对方的半径管里」捆成分支。典型分叉上：分叉前的公共段一组、分叉区内一组（Blanking=1）、每个子支一组。

| 数组 | 位置 | 含义 |
|------|------|------|
| `CenterlineIds` | Cell | 这条 tract 来自哪条原始中心线（哪条 source→target 路径的 cell id）。 |
| `TractIds` | Cell | 同一条原始中心线上，从上游到下游的段序号（0, 1, 2…）。 |
| `GroupIds` | Cell | 捆在一起的**解剖分支**编号。同一根血管段上重叠的几条路径会得到同一个 GroupId。`vmtkbranchclipper`、截面、harmonic mapping 都认这个。 |
| `Blanking` | Cell | **1** = 分叉区 tract（两条中心线仍在彼此半径管内，几何不是单一管腔）；**0** = 真正的分支。裁表面、算分支几何时通常丢掉 Blanking=1 的段。 |

四者一起唯一标识一条 tract，以及它和邻段的拓扑关系。Network 本身已是一条 cell 一条边，再跑 extractor 会重建 cell 并丢掉 `Topology`。

### Compute geometry

沿**当时的 cell**计算：Length / Tortuosity 每条路径或 tract 一个值，Curvature / Torsion 和 Frenet 标架逐点输出。Frenet 在接近直线或折线很糙时不稳定。

| 数组 | 位置 | 含义 |
|------|------|------|
| `Length` | Cell | 该 cell 折线总长。 |
| `Curvature` | Point | 沿中心线逐点计算的曲率。 |
| `Torsion` | Point | 沿中心线逐点计算的挠率。 |
| `Tortuosity` | Cell | 迂曲度：折线长 / 两端直线距离 − 1。0 表示几乎拉直。 |
| `FrenetTangent` | Point，3 分量 | 单位切向（沿中心线前进方向）。 |
| `FrenetNormal` | Point，3 分量 | 主法向（指向弯曲内侧）。曲率接近 0 时方向会跳。 |
| `FrenetBinormal` | Point，3 分量 | 副法向 = Tangent × Normal，构成右手标架。 |

## 端口 1（开口种子）

每个未删除开口一个顶点：`OpeningArrayValue`（阈值数组幅度均值）、`OpeningIndex`、`SurfacePointId`（代表顶点，默认着色）、`IsInlet`（1 = 勾成 inlet）。

### 主树缓存与 Extra 并发验证

`Testing/test_extra_cache.py --plugin <dll> --input <111.vtp> --output <新目录> --mode optimized`
在同一中等规模带端帽网格上先计算主树，再添加两个独立 Extra，并验证主树命中、两个任务重叠、
逐路径坐标及所有点数据与单任务串行参考完全一致。还检查入口/出口、求解参数和几何变化的失效，
以及后处理不会污染原始主树缓存。`--mode baseline` 可用修改前 DLL 重复相同的性能流程。
