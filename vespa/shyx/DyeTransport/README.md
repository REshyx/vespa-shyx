# DyeTransport：体网格上的染料（被动标量）输运

`SHYX Dye Transport` 在一个**单块 `vtkUnstructuredGrid` 体网格**上用有限体积迎风格式输运被动标量（染料 / 造影剂），输出同一套网格 + 单元标量 `DyeConcentration`。几何、拓扑和其它数组原样透传。

它是**时间序列节点**：输入只有一帧时自己造时间步，输入本身时变时原样透传时间步。

## 为什么不用 image 网格

均匀网格分辨血管的成本随包围盒涨，网格成本随流体体积涨：

| 分辨率需求 | bbox 20 cm 立方的均匀网格 | 结果 |
| --- | --- | --- |
| 半径 0.5 mm 血管、3 格跨直径 → dx ≤ 0.33 mm | 600³ = 216 M voxel = 864 MB/帧 | 30 帧 26 GB，不可行 |

而且薄血管在重采样后会低于 2 voxel，**流路被掐断**，染料凭空消失或跨壁跳过去——这是重采样的结构性问题，调参数救不回来。体网格上血管就是网格本身，不存在丢失。

## 算法

对每个单元 $i$，连续形式为

$$V_i \frac{dc_i}{dt} = -\sum_{f \in i} \varphi_f \, c_f^{\text{upwind}} + S_i V_i ,\qquad \varphi_f = \mathbf{u}_f \cdot \mathbf{S}_f$$

- **面拓扑**：每次输入几何变化时重建。每个面存一个**从属主单元指向外**的面积向量 $\mathbf{S}_f$；两个单元共享的面只在这两个单元之间输运。
- **速度**：单元中心优先（与 OpenFOAM 的 `U`、Exodus 的 cell data 一致），点数据取该单元角点平均。
- **迎风**：$\varphi_f > 0$ 取属主值，$\varphi_f < 0$ 取邻居值；边界面上 $\varphi_f < 0$ 取 0（干净流体流入）。
- **时间**：显式一步欧拉，内部子步按 $\Delta t \le \text{MaxCourant} \cdot \min_i V_i / \sum_{\text{out}} \varphi_f$ 切分。

## 并行

每个子步的面循环和单元循环走 `vtkSMPTools`，后端由 VTK 编译时决定（这台机器的 ParaView 是 TBB，32 线程）。**没有加 `VESPA_USE_SMP` 开关**：VTK 若是 Sequential 后端会自动退化成串行，同一份代码两种行为，不会出现两条路径分叉。

关键是**不用锁也不用原子**：每个单元只遍历自己那份面列表（`CellFaceOffset` / `CellFaces` 的 CSR 邻接），所以 `Rhs`、`OutFlux`、`SumFlux`、`SumAbsFlux` 全程没有共享写；两个归约量（`MaxDivergenceError`、`DyeTotal`）用 `vtkSMPThreadLocal` 收集后单线程合并。这意味着**浓度场与线程数无关、逐位可复现**。

32 万单元、20 帧的实测（`TestDyeTransportSource -bench`）：

| 后端 | 线程 | 每帧 |
| --- | --- | --- |
| Sequential | 1 | 61.8 ms |
| TBB | 32 | 9.0 ms |

约 **6.9×**。拓扑重建（一次性、`GetFace` 密集）仍是串行的，不在这条路径上。

## 保证与不保证

由离散结构直接给出的（不是调参得来）：

1. **不漏**：只有流体单元存在，壁面面元不参与通量，法向通量为零是构造性的。
2. **守恒**：通量形式，单元变化量之和等于边界通量。
3. **有界**：Courant ≤ 1 时迎风格式单调，$c \ge 0$ 无过冲；负值只可能来自舍入，直接夹到 0（不改变总量）。

**不**由我们保证、需要输入质量的三件事：

| 风险 | 现象 | 对策 |
| --- | --- | --- |
| 网格有洞 / 重复单元 / 非流形面 | 真漏、直接报错 | 先用 `MeshChecker` / `AutoMeshRepair`；共享面超过 2 个单元会明确失败 |
| 速度场散度误差 | 标量缓慢漂移 | 输出字段 `MaxDivergenceError`，见下 |
| 出口面回流 | 团块边缘被侵蚀 | 物理现象，不是漏 |

`MaxDivergenceError` = $\max_i |\sum_f \varphi_f| / \sum_f |\varphi_f|$。OpenFOAM 的 `U` 对它自己的面通量是离散无散的，但单元中心值重新插到**这套重建的面**上不再严格无散，所以必须把它暴露出来：接近 0 说明输运闭合，明显非 0 说明速度与网格不匹配或被强插值过。

## 时间语义

**时变时绝不改变时间步集合。** ParaView 的 `vtkSMTimeKeeper` 会聚合场景里**所有**已注册 source 的时间步；一个 filter 把 N 步改成 M 步会污染聚合列表，打断整个场景的 Snap to TimeSteps（官方 Bug 7362 记录的就是这个失败模式）。

| 输入 | 时间权威 | 输出时间步 | 补帧怎么做 |
| --- | --- | --- | --- |
| 静止（0 或 1 帧） | **本节点** | `FrameCount` 个，间距 `TimeStep` 秒 | 改 `FrameCount` |
| 时变（≥2 帧） | **上游** | 原样透传，一个不多一个不少 | Animation View 切 **Sequence** 模式，帧数自由设 |

时变时速度在相邻快照之间**线性插值**（每个 RK/子步取当前物理时刻的值），而不是"先算 N 帧染料再对染料插值"——后者会出现双重轮廓。

> **时间轴不跟 `FrameCount` 时先看这里。** ParaView 的时间轴归 `vtkSMTimeKeeper` 管，而它的 `AddTimeSource()` 会**直接忽略没有 `TimestepValues` / `TimeRange` / `TimeLabelAnnotation` 属性的 proxy**（记进 `IrrelevantSources` 后不再观察）。所以本节点的 XML 必须带那两个 information-only 属性（`TimeStepsInformationHelper` / `TimeRangeInformationHelper`），否则动画永远看不到我们声明的时间步，帧数和时间范围都不会变。
>
> 属性集来自 XML、在 proxy 创建时就固定：**改完 XML 要重启 ParaView 并重新添加这个节点**，已存在的节点不会自己长出这个属性。

**状态缓存**：向前推进从上次算到的时刻积分；往回拖或任何参数变化（`GetMTime()` 变化）都从第一个输出时刻重算。所以首次加载、倒放和改参数会有一次完整重算。

## 参数

| SM 键 | 默认值 | 含义 |
| --- | --- | --- |
| `TimeMode` | 0（Auto） | Auto / Stationary / Time Varying |
| `FrameCount` | 60 | 静止输入的合成步数（≥2） |
| `TimeStep` | 1/30 | 合成步的物理间距（秒） |
| `VelocityArrayName` | 空 | 先单元后点；空用活动矢量。必须 3 分量 |
| `SourceMode` | 0（Continuous） | Continuous / Bolus / Initial Blob |
| `SourceCenter` | (0,0,0) | 注入球心（网格坐标） |
| `SourceRadius` | 2.0 | 注入球半径（网格长度单位） |
| `InjectionRate` | 1e-6 | 每秒注入的物理体积；浓度增量 = `InjectionRate·dt` / 源区物理体积 |
| `BolusDuration` | 1.0 | Bolus 的注入窗口（秒，从第一个输出时刻起） |
| `MaxCourant` | 0.9 | 显式子步上限，取值 (0, 1] |
| `MaxSubSteps` | 200000 | 安全阀：超出明确失败，不静默截断 |
| `MeshLengthUnit` | 1.0 | 1 个网格长度单位等于多少米（mm 网格填 0.001） |
| `DyeArrayName` | `DyeConcentration` | 输出单元标量名 |

`MeshLengthUnit` 只用来把速度换算成"网格单位/秒"并缩放报告体积，**不改几何**。忘了它会让子步数差 10³ 量级，直接撞 `MaxSubSteps`。

## 输出

- `DyeConcentration`（`vtkDoubleArray`，单元数据，并设为活动标量）。
- 字段数据：`DyeTime`、`DyeTotal`（物理体积单位）、`MaxDivergenceError`。
- 输入的点/单元/字段数据保留，输入本身不被改写。

不受支持而**明确失败**（不外推、不猜测）：

- 非 3D 单元（表面积/线网格）。
- 共享面超过 2 个单元（非流形、重复单元）。
- 单元体积非正（翻转或退化单元）。
- 面超过 16 个点。
- 时变输入只有连续 `TIME_RANGE` 而没有离散 `TIME_STEPS`。
- 时变积分区间超出输入时间范围。
- 源球内没有单元中心。
- 子步数超过 `MaxSubSteps`。

## 日志（大网格卡住时怎么查）

日志通道和 Remesh / Centerlines / Clebsch 共用 `vespa::Log`，**默认就开着**，每条记录之后立即 flush——进程被强杀时，最后一行就是它卡住的位置。

文件位置：

- Windows 默认 `%LOCALAPPDATA%\VESPA\logs\<UTC时间>_<PID>\dye.log`
- `VESPA_LOG_DIR` 改根目录，`VESPA_LOG_ENABLED=0` 关掉

每次 Apply 是一个 `run`。关键记录：

| 记录 | 用途 |
| --- | --- |
| `topology build start cells=… points=…` | 开始重建面拓扑 |
| `... needs roughly X GB of scratch`（WARNING） | 单元数超过 5e6 时主动报警并给出估算 |
| `topology build cells=k/N elapsed_ms=…` | **心跳，每 500 ms 一条**；卡在这里说明 `GetFace` 慢或网格异常 |
| `face extraction done occurrences=… ids=… scratch_gb=…` | 面提取完成；`scratch_gb` 是接下来的最坏临时内存 |
| `face sort start occurrences=…`、`stage="face sort"` | 全局排序：**单线程、原地**，超大网格最久的一步 |
| `stage="face grouping"`、`faces grouped unique=…` | 去重配对 |
| `stage="topology build" duration_ms=…` | 建拓扑总耗时 |
| `topology done cells=… faces=… boundary=…` | 面数是否合理（四面体约 2×cells 个内部面） |
| `topology reuse cells=… faces=…` | 复用缓存，没有重建 |
| `request time=… advance=… reset=…` | 这次调用是否在推进、是否重置了状态 |
| `state reset at=…` | 为什么又从头算了 |
| `source cells=… volume_m3=… mode=…` | 注射球命中了几个单元（`mode`：0 连续 / 1 团注 / 2 初始团块） |
| `advance start from=… to=… frames=…` | 开始推进 |
| `advance substeps=k t=… dt=…` | **心跳，每 500 ms 一条**；`dt` 突然掉到 1e-7 就是尺度问题 |
| `stage="advance" duration_ms=…`、`advance done substeps=… dt_first=… dt_last=… divergence=…` | 每帧真实子步数与散度诊断 |

建拓扑的每个阶段都有记录，**不存在没有日志的黑洞**。

**按现象对号：**

- `substeps` 一直涨、`t` 几乎不动、`dt` 很小 → CFL 卡死。最常见是 `MeshLengthUnit` 没设（mm 网格当 m 用），或网格里有远小于平均尺寸的单元。
- 停在 `topology build cells=…` 不动 → 对着最后一条 cells 值和总 cells 数，看是不是卡在某个单元上；超大面（>16 点）和退化单元会走失败路径并写 `vtkErrorMacro`。
- `advance aborted substeps=… dt=…`（ERROR 级）→ 撞 `MaxSubSteps`，原因同上。
- 没有 `dye.log` → 被 `VESPA_LOG_ENABLED=0` 关了，或管道根本没执行到本节点。
- `divergence=` 明显非 0 → 速度场与网格不匹配，先修速度再看画面。
- `request time=` 全是同一个值 → 动画没有在推进（时间轴没接上本节点，见"时间语义"里的那段说明），不是求解卡住。

日志本身不影响计算：关掉时 `LogRun` 的 `RunId` 为 0，所有写入都是空操作。

## 显示

默认表示法给的是 `Volume`，因为染料是体标量。需要注意：

- **非结构网格的体渲染走 OSPRay**。把渲染后端切到 OSPRay（`View` 属性里的 `Backend` / 渲染器选 `OSPRay` 的 path tracer 或 scivis）可以直接体渲染这套网格；OpenGL 后端对非结构体数据通常不支持体渲染，会报错或退回表面。
- 不想折腾后端时：`Threshold`（`DyeConcentration > 0.05`）看团块实体，或 `Contour` 取一个等值面，都比表面渲染能说明问题。
- 要 X 光那种透视感：`Resample To Image` 之后用 `Volume` + **Maximum Intensity Projection** 混合模式，再把血管壁做成低不透明度的 `Surface` 叠在后面。

## 验证

[Testing/TestDyeTransport.cxx](Testing/TestDyeTransport.cxx) 用一个 20 单元直管做源级校验（侧壁法向垂直于流动，是真正的无通量壁面；只有首末两个 z 面开口）：

1. **保守**：前 20 帧出口尚未被污染，`Σc` 每帧相对变化 ≤ 1e-12（等体积单元上这就是通量形式守恒的判据）。
2. **有界**：每一步 `min ≥ 0`，`max` 不超过初始 1。
3. **随流**：浓度质心位移与 `速度 × 时间` 相差在 2% 以内（实测 0.699997 vs 0.700000）。
4. **散度诊断**：均匀速度场下 `MaxDivergenceError` < 1e-12，说明边界面的通量方向处理正确。
5. **时间源语义**：静止输入下输出声明 `FrameCount` 个时间步。
6. **下游只有扩散尾**：第 60 帧末单元的浓度 > 0（迎风扩散确实把染料带过去了）且 < 最大值的 1e-3（不是泄漏）。
7. **回退**：拖回 0.3 s 的结果与前向扫描逐位一致。
8. **时变透传**：三帧输入下输出仍声明同样 3 个时间步且数值逐位不变（没有污染时间表），同时染料在整个 [0, 0.2] 区间上推进到质心 0.3。

[Testing/CMakeLists.txt](Testing/CMakeLists.txt) 既可被模块测试框架使用，也可作为独立工程直接编译当前模块源码（与 FTLE 的测试搭法相同）。

```powershell
cmake -S vespa/shyx/DyeTransport/Testing -B build/dye-transport-test `
  -G "Visual Studio 18 2026" -A x64 `
  -DVTK_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0/vtk `
  -DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb `
  -DTBB_INCLUDE_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/include `
  -DTBB_LIBRARY=C:/SoftWare/oneapi-tbb-2021.12.0/lib/intel64/vc14/tbb.lib
cmake --build build/dye-transport-test --config Release
build/dye-transport-test/Release/TestDyeTransportSource.exe
```

`TestDyeTransportSource.exe -bench` 额外跑一次 32 万单元的后端对比（Sequential vs TBB），不计入 ctest 的通过/失败判定。

**踩过的两个坑**（改测试前先看）：
- **单元体积按输入坐标算**。`vtkPoints` 默认是 `VTK_FLOAT`，0.1 存成 0.100000001490…，体积于是不等于解析的 0.001。测试若要按体积加权判守恒，要么把点设成 double，要么比较等体积单元的 `Σc`。这也意味着实际数据里 `DyeTotal` 的绝对值只取决于网格给出的几何，不要拿解析体积去对。
- **迎风格式一定有数值扩散尾**。一阶迎风的下游浓度按每单元约 ν/(1-ν) 的比例指数衰减，ν 是 Courant 数。所以 `DyeConcentration` 在远离团块的地方会出现极小但**非零**的值——这不是泄漏。渲染时用 opacity ramp 或 `Threshold` 切掉；判定泄漏要看的是"是否有 O(1) 的浓度出现在下游"。
