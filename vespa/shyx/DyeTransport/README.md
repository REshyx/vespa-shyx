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

节点有两种离散，由 `Spatial Scheme` 选；下面的公式对两者是同一套，只是 $i$ 的含义不同（单元 / 顶点），体积 $V_i$ 是控制体体积（单元体积 / 对偶体积），面 $\mathbf{S}_f$ 是控制体的边界面（网格面 / 中位对偶面）。

### Cell Centred（FVM，默认）

对每个单元 $i$，连续形式为

$$V_i \frac{dc_i}{dt} = -\sum_{f \in i} \varphi_f \, c_f^{\text{upwind}} + S_i V_i ,\qquad \varphi_f = \mathbf{u}_f \cdot \mathbf{S}_f$$

- **面拓扑**：每次输入几何变化时重建。每个面存一个**从属主单元指向外**的面积向量 $\mathbf{S}_f$；两个单元共享的面只在这两个单元之间输运。
- **速度**：单元中心优先（与 OpenFOAM 的 `U`、Exodus 的 cell data 一致），点数据取该单元角点平均。**没指定数组时自己找**，和 Stream Tracer 一样只认 3 分量数组：活动矢量 → 名字像速度的（`U` / `V` / `Velocity` / `vel`…）→ 第一个 3 分量数组；同等条件下单元数据优先于点数据。换一个算例不用回来改面板：名字还留着而新输入没有这个数组时，也只告警一次并落到同一套查找，不再让整个更新失败。
- **迎风**：$\varphi_f > 0$ 取属主值，$\varphi_f < 0$ 取邻居值；边界面上 $\varphi_f < 0$ 取 0（干净流体流入）。
- **时间**：显式一步欧拉，内部子步按 $\Delta t \le \text{MaxCourant} \cdot \min_i V_i / \sum_{\text{out}} \varphi_f$ 切分。
- **输出**：单元数据 `<DyeArrayName>`，可选顶点平均的 `<DyeArrayName>Point`。

### Vertex Centred（P1 FEM）

未知量放在**顶点**上，等效于"P1 形函数 + 质量集中 + 代数迎风"：质量阵取对角（每个顶点的**对偶体积**），平流算子是对偶面上的迎风通量。

- **对偶网格**：中位对偶。单元内，顶点 $v$ 的对偶体 = 以单元重心为顶、以"该单元含 $v$ 的那个面"为底、并在面重心处切开的那块锥体，面上每个顶点占 $1/n$；于是 $\sum_v V_v =$ 网格体积（实测到舍入位，构建时写进日志 `dual_volume` / `mesh_volume`，并检查每个对偶体闭合，`closedness`）。两顶点 $u,v$ 之间的对偶面是过一个棱中点、该单元在该棱两侧的两个面重心、以及单元重心的四边形；同一条棱周围所有单元贡献的碎片**合并成一个对偶面**——这是一条棱只占一个 entry、而不是一个 (单元, 棱) 一个 entry 的关键。
- **速度**：点数据直接用；单元数据按单元体积加权分摊到顶点（与集中质量配套的 L2 投影）。
- **迎风与守恒**：$\varphi_{uv} = \tfrac12(\mathbf{u}_u+\mathbf{u}_v)\cdot\mathbf{S}_{uv}$，$\mathbf{S}_{uv}$ 从 $u$ 指向外；$v$ 一侧用 $-\mathbf{S}_{uv}$，因此一个面的两份通量绝对值相同、符号相反——**守恒是构造性的**，与 FVM 同理。壁面对偶面（边界面的底片）没有通量、流入时取干净流体，也与 FVM 同理。
- **自由度与步长**：四面体网格上 $\text{单元数} \approx 5.6 \times \text{顶点数}$，未知量就是顶点；对偶体积约为单元体积的 3–6 倍，所以 Courtant 步长也大那么多。实测（`-bench-scheme 30`，54 万四面体、0.5 s 输运）：**未知量 540,000 → 97,061（5.6×），耗时 159 ms → 76 ms（2.1×）**，两侧染料总量都严格守恒、质心都到 0.6。
- **代价**：对偶体比单元"胖"，同一网格上单位长度的数值扩散更大；初始团块覆盖的顶点数比覆盖的单元数少，峰值衰减看起来更快（`-bench-scheme` 会打印，但那两组的初始支撑本来就不同，峰值不可直接比）。要更少的扩散就用更细的网格或 FVM。
- **输出**：点数据 `<DyeArrayName>`，**没有** cell 数组，也没有 `PointDyeArray` 那个副本——解本身就在顶点上。

两种离散共用同一套时间语义、帧缓存、精度、源区、诊断和 GPU 子步循环（CSR 的形状一样，顶点版填的是顶点→顶点）。切换 `Spatial Scheme` 会重建拓扑并从头积分。


这个 `min` 是**全网格**的：$\Delta t$ 由最差的那一个单元决定，其余几千万个单元都得跟着它走。于是一个形状退化的薄片单元能把整次推进拖慢几个数量级，而画面和守恒性看上去完全正常——这是大规模网格上最常见的「莫名其妙的慢」。节点把决定者暴露出来：

- 字段数据 `CflLimitedCell` / `CflLimitedStep` / `CflLimitRatio`，脚本和表格都能读；
- 日志一行 `cfl limit cell=… centre=(…) dt=… median_step=… ratio=… thickness=…`；
- `ratio` 超过 10 就升级成 WARNING，并按**厚度** $V/\sum|S_f|$ 区分两种成因：厚度也显著偏小是**薄片**（去修网格），厚度正常而速度偏大是**速度尖峰**（去查速度场）。只看速度是分不出来的——薄片自己的速度就是邻居的速度；
- 紧跟着一行 `cfl spread cells=… below_2x=… below_10x=…`：**决定是「一个单元」还是「一片区域」**。前者合并/删掉就行；后者说明网格与速度在这个分辨率下不匹配，删一个只会把问题挪到下一个。`ratio ≥ 10` 时还会逐行列出最差的几个（`cfl worst rank=… cell=… step=… thickness=… speed=…`）；
- 速度只有一个快照时（静止流速），子步数在第一步之前就已知，超过 `MaxSubSteps` **立刻失败**并指出那个单元，不会先跑几小时再报。

**子步长（`Substep`）与重置按钮**：一个属性，不再分 Auto/Fixed。空或 `0` 表示按 CFL 自动取（`MaxCourant × 全网格最小值`）；填正数就是固定步长。属性的 Domain 派生自 `vtkSMBoundsDomain`，所以面板用的是 ParaView 标准控件：右侧自带 **Reset 图标**（回路箭头）和 **Scale By** 按钮（0.5X / 2X… 调倍数）。Reset 走 `ResetToDomainDefaults()`，Domain 的默认值来自滤波器发布的 `CflLimitStep`——**全网格精确**的最小单元步长 $V_i/\sum\varphi^{\text{out}}_f$（不是采样），所以点一次就得到当前网格的稳定步长。填得比它大不会被拦，但会过冲，日志里有 `substep … is N times the CFL limit` 的 WARNING。数值刷新时机与 ParaView 拉取 information-only 属性一致（Apply / 面板重建后）。

`MaxSubSteps` 仍然会在预检阶段直接失败，不会静默截断或偷偷放大步长。

用 `MeshChecker` / `AutoMeshRepair` 修掉那个单元，或者把退化区域裁掉，`dt` 就回来了；算法本身不需要改，它一直是守恒有界的，只是要为此多走子步。

## 并行

每个子步的面循环和单元循环走 `vtkSMPTools`，后端由 VTK 编译时决定（这台机器的 ParaView 是 TBB，32 线程）。**没有加 `VESPA_USE_SMP` 开关**：VTK 若是 Sequential 后端会自动退化成串行，同一份代码两种行为，不会出现两条路径分叉。

关键是**不用锁也不用原子**：每个单元只遍历自己那份面列表（`CellFaceOffset` / `CellFaces` 的 CSR 邻接），所以 `Rhs`、`OutFlux` 全程没有共享写；两个归约量（`MaxDivergenceError`、`CourantStep`）用 `vtkSMPThreadLocal` 收集后单线程合并。这意味着**浓度场与线程数无关、逐位可复现**。

### GPU（勾选项，默认开）

`GPU Acceleration` 默认勾选，子步循环跑在显卡上；小网格上传输占主导时取消勾选反而更快。

- **设备常驻**：面拓扑（CSR 邻接、体积）、面通量、两套浓度缓冲一次上传，之后每个子步只有**一次 kernel launch**，没有传输。主机只在一次推进的两端、以及推进途中要落帧的时刻各同步一次（每帧约 `4 × 单元数` 字节）。
- **通量重建也在设备上**（见「性能」里的那一节）：面几何、两帧速度也常驻，重建不需要主机参与，也不再上传整条通量。设备侧装不下这些（`Precision=Double` 时再加倍）就回退主机重建，子步仍在设备上。
- **为什么是 OpenCL 而不是 CUDA**：构建时不需要任何 SDK。kernel 以源码提交，由驱动自带的编译器在运行时编译；`OpenCL.dll` 由系统提供，**运行时才加载**，所以没有显卡或没有 ICD 的机器上插件照常加载，只是勾了会回退。
- **实测**：4M 单元 0.218 ms/子步，等效 807 GB/s，按比例 **49.35M 单元约 2.7 ms/子步**；同一网格 CPU 上是 59 ms/子步（你那次日志），约 **20 倍**。
- **正确性**：kernel 与 CPU 逐句对应——双精度累加、除以单元体积、钳到 0，并关掉 FP 收缩。验证网格上两条路径的输出**逐位相同**（`max |diff| = 0`），测试里断言的是 ≤1e-5 相对误差这一档。CPU 始终是参考实现。设备重建用 float 面积向量，与主机重建差 ~1e-7（守恒不受影响，因为两边的两份通量来自同一个面积向量）。
- **失败即回退**：设备内存不够、驱动编译不过、kernel 启动失败，都会写一条 WARNING + 日志，然后**继续用 CPU**；启动失败的子步会在 CPU 上重做，不会出现半推进的状态。读回失败则整次更新报错，不会拿可疑数据继续算。
- **不改变物理**：它只换执行位置，`dt`、子步数、守恒性都不变。CFL 被一个薄片单元拖住时，GPU 帮不了——那要先修网格。
- 小网格不值得（传输占主导）；`Precision=Double` 在消费级卡上带宽翻倍，但仍然远快于 CPU。

执行后端写进字段数据 `ComputeBackend`（`CPU` 或 `OpenCL: <设备名>`），**通量重建**由哪个后端做则写在 `FluxBackend`（两者可能不同：驱动拒绝 `flux` 核时子步仍在设备上、重建留在主机）。日志里每次推进的 `advance done … backend=` 也带着子步后端。

## 性能

32 万单元、20 帧的实测（`TestDyeTransportSource -bench`，float，三次取稳定值）：

| 指标 | 之前 | 现在 |
| --- | --- | --- |
| 推进（1 线程） | 61.8 ms/帧 | **5.4 ms/帧** |
| 推进（TBB 32 线程） | 9.0 ms/帧 | **2.8 ms/帧** |
| 建拓扑（320k 单元） | ~400 ms | **153 ms** |

推进路径的四轮改动：

1. **静止流场只算一次通量**。`ComputeFlux` 依赖的只有速度和拓扑；静止输入下每个子步重算通量纯属浪费。现在把面通量、`V/Σφ_out`、每个 cell-face entry 的外法向通量都缓存住，速度不变就一直复用——每帧只剩一次推进。速度每个推进帧仍会重新提取并逐元素比较，变了才失效（不依赖 MTime，避免漏判）。
2. **面数据摊平成"单元→面"布局**。热循环原来要对每个 entry 随机读一条 56 字节的 `FaceRecord`（32 万单元 = 107 MB，几乎全是 cache miss）。现在建拓扑时额外记录每个 CSR entry 的**邻居单元号**，算通量时把**外法向通量**摊平到同一布局，推进循环只读两个连续数组。这是 30 ms → 9 ms 的来源。
3. **合并 pass**：推进从"先攒 RHS 再更新"两遍合成一遍 Jacobi（读旧场、写 `Rhs`、交换），Courant 下界归约并进通量循环，删掉两个只写不读的诊断数组。
4. **拓扑重建**（一次性，改参数不触发）也优化了三处：
   - 面分组从**全局排序**换成**按最小顶点 id 分桶**（`1.92M` 个 occurrence 排序 → 每个桶内几个元素的排序），相同时长从 ~150 ms 降到 10 ms；
   - 判"两个 occurrence 是否同一个面"（`sameFace`）不再每次堆分配两个 vector，改用定长栈数组；
   - **面提取并行**（>1000 万单元自动退回串行，因为按线程分块再合并会把临时内存翻倍），并用"较小单元号当 owner"做规范化，保证结果与线程数和调度顺序无关。

### 第五轮：按真实网格上的实测热点再压一次

一次 6.17M 单元 / 13.0M 面的时变算例的日志把时间花在哪里说得很清楚：**一次通量重建 ≈ 120–166 ms，而一个子步 ≈ 0.2 ms**——一帧 8 次重建就等于 400 个以上子步的开销。所以这一轮改的是重建和建拓扑，不是推进循环（它已经在带宽上限附近）：

| 改动 | 做法 | 效果（同机实测 / 按日志归一化） |
| --- | --- | --- |
| 通量重建少一遍、随机读变小 | CSR 项里**打包了"本单元是不是 owner"的方向位**，重建的第 2 遍直接用它把外法向通量摊平，不再为每个 entry 随机读 56 字节 `FaceRecord`，也不再单独跑一遍摊平 | 6.7 ns/entry（你日志里 166 ms / 24.7M entry 的那次，旧代码）→ 本机 5.12M 网格实测 **1.3 ns/entry（40.5 ms/次）**；一遍代替两遍，约 5× |
| 面分组 | `sameFace` 从"两次 copy + 两次 sort"改成**栈上多重集比较**（≤16 顶点、无分配、无排序） | 每 occurrence 117 ns（6.17M 网格日志 2.90 s）→ **31 ns**（320k 网格 58.9 ms），约 3.8× |
| 点数据拷贝 | 建拓扑时在面分组循环里顺带记下**顶点→单元 CSR**，拷贝从"逐单元 scatter"（无法并行）变成"逐顶点 gather" | 并行走满线程；命中缓存时的剩余重活基本消失 |

三处都不改变任何数值：方向位只替代了 `Face.Cell[0] == cellId` 这个判断，`CellFaceFlux` 的写入值逐位不变；顶点→单元表只影响点拷贝的求和顺序（同一顶点内的单元号有序，所以仍与线程数无关）。

### 通量重建也跑在显卡上

上面那条只让**主机上**的重建快了一个数量级，可时变算例一帧要重建 8 次，而且主机算完还得把整条 per-entry 通量（6.17M 网格约 99 MB）传上显卡——8 次就是一帧 800 MB。所以把重建本身也搬到了设备上（`UseGPU` 打开时自动生效）：

- **设备常驻三样**：`CellFaces`（每 entry 的面号 + 方向位）、面面积向量（每面 3 个 **float**）、区间两端的两帧速度（3 × 单元数）。额外显存：6.17M 网格约 **+400 MB**（面向量用 double 是 +560 MB，换来与 CPU 逐位一致；现在用 float，通量有 ~1e-7 的相对差，见下），49M 网格约 **+3.2 GB**；装不下就按现有机制回退 CPU 并告警。
- **新核 `flux`**：一个工作项一个单元，走自己的 CSR 片；`α` 在两帧速度间插值，算 `u_f = ½(u_c+u_n)`、点乘面积向量、按方向位取符号，把**外法向通量直接写进设备上的 `CellFaceFlux`**（不传送），同时累计每单元的 `outflow` / `Σφ` / `Σ|φ|`。
- **只有那三个 per-cell 量回主机**（6.17M 网格 148 MB），主机照旧算 CFL 最小值、中位、`describe`、tight 计数和日志——诊断只有一份代码，两条路径不会漂。
- **实测**（`-bench-flux <samples> <across>`，同一网格、同样逐子步重建；"边际成本"是同一个基准在 `samples=1`（几乎不重建）与 `samples=1e6`（逐子步重建）之间做差再除以 88 次重建）：

| 单元数 | entry 数 | CPU 重建 | 设备重建 | 倍数 |
| --- | --- | --- | --- | --- |
| 320k | 1.9M | 2.73 ms | 0.41 ms | 6.6× |
| 2.0M | 12M | 16.4 ms | 3.45 ms | 4.8× |
| 5.12M | 31M | 39.5 ms | 14.0 ms | 2.8× |

设备侧重建的构成（5.12M 单元实测）：内核（混合速度 + 面通量）**2.2 ms**、回传 **~6 ms**、主机侧归约 **~4.4 ms**。所以倍数随规模从 6.6× 降到 2.8×——网格越大，回传和主机归约这两项"按单元数走"的部分占比越高，而主机重建的随机访存越吃亏。要再往下压只有一条路：把归约也搬到设备上（回传只剩几 KB），那是下一轮的事。CPU 侧受随机访存拖累，规模越大越吃亏。

- **回传**：三个 per-cell 量（`outflow`、`Σφ`、`Σ|φ|`）放在**一个 float 缓冲**的三个平面上，一次阻塞读；`outflow` 用 float 不是精度让步——主机侧的 `OutFlux` 本来就是 `Real`，而回传的带宽才是这一项的成本（合并前三次 double 回传要 10 ms，现在一次 float 约 6 ms）。速度的两帧混合也在设备上做（一个顺序 pass），面通量循环因此只读一份速度。\n- **正确性**：几何全程 double、速度按 `Real`、`½(u_c+u_n)` 与点乘在双精度里累加、核里已关 FP 收缩，所以设备重建与 CPU 重建之间只差 float 面积向量那 ~1e-7。而且**一个面的两份通量由同一个面积向量、同一次算术平均算出**，符号相反、绝对值相同：守恒是构造性的，既不受 float 影响，也与工作项顺序无关。字段数据 `FluxBackend`（`CPU` / `OpenCL: <设备名>`）说明这次是谁算的；测试里断言"有设备时必须是设备重建"，避免出现"以为在比 GPU、其实两边都是 CPU"的假通过。
- **失败即回退**：驱动拒绝 `flux` 核时只是这次走主机重建（子步照旧在设备上）；显存不够或上传失败才整条 GPU 路径回退，和以前一样。

剩下的主要就三件事：

1. **面提取**（你日志里约 1.9 s / 6.17M）：VTK 的 `GetFace` 会为每个面复制 4 个点的坐标，而这里只需要点号。按单元类型查"面-顶点"表可以完全绕开它，32 线程只有 1.6× 收益也来自这里。
2. **重建次数**：一次重建现在约 15 ms（5.12M 单元、设备）／40 ms（主机），8 次/帧 ≈ 120 ms——仍是时变算例里排第二的项。要让它归零就是"端点混合"：通量对速度是线性的，$\varphi(\alpha)=(1-\alpha)\varphi_0+\alpha\varphi_1$ 是恒等式（不是近似），CFL 取端点 $\max$ 又恰好等于区间最小值。它要改 `FluxSamplesPerFrame` 的语义，所以没有并入这一轮。
3. **每帧固定开销**：算例第一次推进要把浓度传到显卡（6.17M 单元 float = 25 MB），之后每个 `advance` 两端各同步一次。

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
| `Time Mode = Stationary`（输入静止） | **本节点** | `FrameCount` 个，间距 `TimeStep` 秒 | 改 `FrameCount` |
| `Time Mode = Time Varying`（输入 ≥2 帧） | **上游** | 原样透传，一个不多一个不少 | Animation View 切 **Sequence** 模式，帧数自由设 |

模式由用户显式选择，没有 auto-detect：`Frame Count` / `Time Step` 只在 Stationary 下出现在面板里，Time Varying 下收起；`Time Varying` 遇到静止输入会退回 Stationary（不是报错）。

**Stationary 挑帧**：`Freeze At Time Step`（`StationaryTimeIndex`，0 基）用输入的第 N 个时间步做冻结速度场，-1 保持管道当前给的那一帧。这样"用搏动峰值那一帧跑稳态"不需要在上游加 `Extract Time Steps`；实际冻结到的时间写在日志的 `frozen_input=` 里（越界会明确报错并列出可用范围）。

时变时速度在相邻快照之间**线性插值**（每个 RK/子步取当前物理时刻的值），而不是"先算 N 帧染料再对染料插值"——后者会出现双重轮廓。

> **时间轴不跟 `FrameCount` 时先看这里。** ParaView 的时间轴归 `vtkSMTimeKeeper` 管，而它的 `AddTimeSource()` 会**直接忽略没有 `TimestepValues` / `TimeRange` / `TimeLabelAnnotation` 属性的 proxy**（记进 `IrrelevantSources` 后不再观察）。所以本节点的 XML 必须带那两个 information-only 属性（`TimeStepsInformationHelper` / `TimeRangeInformationHelper`），否则动画永远看不到我们声明的时间步，帧数和时间范围都不会变。
>
> 属性集来自 XML、在 proxy 创建时就固定：**改完 XML 要重启 ParaView 并重新添加这个节点**，已存在的节点不会自己长出这个属性。

**计算是惰性的**：只有管道请求某一时刻才计算，而且只算到那一刻为止（内部按 CFL 分子步），不会预先把整段时间序列算完。相机旋转、改颜色这类不改时间的操作不会触发任何积分。

**状态与帧缓存**：向前推进从上次算到的时刻积分；算过的帧按 `CacheBudgetMB` 预算存下来，回头看是**直接命中、零积分**。推进时**沿途经过的每一个输出时间步都会存一帧**，不只是停下的那一帧——所以一条道走到第 10 帧之后再往回拖第 1..9 帧，也是命中而不是重算。平流不可逆，所以"往前"只能靠积分：往回拖到没缓存的时刻时，从**不晚于它的最近缓存帧**接着往前积，而不是从 0 重来；一个缓存帧都不在范围内（或预算小于一帧）时才从第一个输出时刻重算。第一个输出时刻本身也会存一帧，所以回到开头永远是命中。

沿途落帧的代价是每帧一次场拷贝（float 下 `4 × 单元数` 字节）。如果 `CacheBudgetMB` 装不下两帧，存了马上就会被淘汰，此时自动只存终点帧（日志里 `crossed=0`）。子步会在输出时刻处切断（`dt` 被夹到下一个输出时间），因此存下来的帧**正好**是对应输出时刻的状态，不是差一个子步的近似。

**点数据那份拷贝也缓存在帧里**（`PointDyeArray` 打开时，`<DyeArrayName>Point`）：它是由单元场派生的，重算一次就是全网格"单元→顶点"平均，正是命中时唯一还剩下的重活。缓存帧里带上它之后，命中就是纯拷贝。这份平均走建拓扑时顺带收集的**顶点→单元 CSR**，一个顶点一个线程、没有共享写（旧做法是逐单元 scatter，多个单元写同一个顶点，只能单线程），所以现在是一条并行 pass。代价是每帧多 `4 × 点数` 字节（正四面体网格点数约单元数的 1/5，即 +20% 左右），沿途落帧时每帧也会多一次平均（约 9% 的帧积分时间）。那张表本身每个单元-顶点 incidence 一个 int，四面体网格约为 `4 × 单元数 × 4 B`（6.17M 单元约 100 MB），只在建拓扑时分配一次。

切换 `PointDyeArray` 不会清缓存（它不改变结果），但**在它关着的时候存下的帧没有点拷贝**：命中这种帧会现算一次平均；该帧本身不会被改写（存帧是按时间去的重，不覆盖已有帧），所以它每次被命中都要现算，直到被预算淘汰或改参数清空缓存。

清空缓存的判据是**参数签名**（`ParameterSignature()`：时间模式、精度、源模式、帧数、时间步长、源球、注入率、最大 Courant、两个数组名），不是 `GetMTime()`：ParaView 每个时间步都会把 MTime 往上推，用 MTime 会让缓存活不过一帧。改 `CacheBudgetMB`、`PointDyeArray`、`SourceWidgetVisible` 也不会清缓存（它们不改变结果）——**但把 `CacheBudgetMB` 设成 0（或小于一帧）会在下一次更新时丢掉已经存下的帧**：预算没有了，帧就不该留着，否则刻度条会一边显示绿块、一边写着 `cache off`。日志里记作 `cache clear reason=budget`。

代价是内存：每帧 `单元数 × 字节宽度`（float 4、double 8）。按默认的 float：

- 100 万单元 = 4 MB/帧，4 GB 预算约存 1024 帧（60 帧的序列怎么都装得下）
- 1000 万单元 = 40 MB/帧，4 GB 约存 100 帧
- 4900 万单元 = 197 MB/帧，4 GB 约存 20 帧

超预算时按先进先出淘汰最早的帧——那是重启最便宜的一端。

**缓存时间线**：属性面板「Frame Cache」组里有一条刻度条（CachedFrameTimes 属性上的 shyx_dye_cache_timeline 控件）——刻度是节点声明的时间步，**缓存的帧是绿块**，红线是当前动画时刻；刻度条**上方一行**左侧显示 `已缓存 / 总帧数`，右侧显示 `已用 / 预算 MB`（例如 `412 / 4096 MB`；`Frame Cache (MB)` 为 0 时写 `cache off`）。文字放在刻度条外，是因为缓存满时整条都是绿块，压在块上的字会看不清。前者回答"哪些帧在"，后者回答"这些帧占了多少内存、离预算还有多远"——两者都是同一次拉取的结果，不会一新一旧。拖到绿块上是零积分，灰色区域需要前向积分。控件由 `ParaViewPlugin/widgets/pqSHYXDyeCacheTimelineWidget` 实现，数据由 `vespa/shyx/DyeCacheTimeline/` 的两个 SI 属性类分别调用 `vtkSHYXDyeTransport::GetCachedFrameTimes()` 和 `GetCachedFrameBytes()` 取出（`CachedFrameTimes` / `CachedFrameMB`）。

> **为什么走取值函数、而不是 vtkInformation 键**：`vtkInformation` 的条目表是**按 key 指针**索引的（`vtkInformationInternals` 用 `unordered_map<vtkInformationKey*, …>`，哈希就是指针）。`MakeKey()` 每次都 `new` 一个实例，所以写在一处、读在另一处的两个 `MakeKey("DyeCachedTimes", …)` 是两个不同的 key，`Has()` 永远为 false。滤波器和 SI 属性类是两个独立编译的模块，无法保证拿到同一个实例，因此改用公开取值函数。（同一个 TU 里共享静态实例的写法只在单模块内成立。）
>
> **为什么控件必须自己去拉**：`CachedFrameTimes` 是 information-only 属性，ParaView 只在**面板重建**时（切换选中、Apply、Reset）才调用 `vtkSMProxy::UpdatePropertyInformation()` 去刷新它。用时间轴驱动计算——正常用法——不会重建面板，所以客户端那份值会一直是空的，刻度条就永远写 `0 cached`。因此控件在每次 `pqPipelineSource::dataUpdated`（每个时间步执行完的信号）和动画时间变化时，主动拉一次该属性再重画。只改 `CacheBudgetMB` 时管道不会重新执行，刻度条要到下一次时间变化或重新选中节点时才更新。

### 输出帧数与通量采样（仅 Time Varying）

两个旋钮解决"拖一格卡一分钟"和"一帧只挪半毫米"这两件事，它们是正交的：

| 属性 | 默认 | 作用 |
| --- | --- | --- |
| `Output Frame Count` | 0 | 0 = 原样透传输入的帧（上例是 80 帧 / 0.8 s）；≥2 = 在输入的同一时间范围上均匀重采样成 N 帧。只改**帧的密度**，不改积分：物理区间、子步数、结果都一样，变的是落帧时刻和缓存占用（每帧一份场拷贝）。它会改变本节点声明的时间步集合，而 ParaView 要把场景里所有 source 的时间步聚合起来，所以做成显式选项、默认关闭。 |
| `Flux Updates per Input Frame` | 8 | 在两个输入快照之间把区间切成**至多 N 段**，每段起点采样一次速度并重建一次通量，段内速度和通量都保持。N 大于该区间的子步数时退化成逐子步（与旧行为逐位一致）；N=1 表示每个输入帧只取一个速度快照。实际重建次数写在日志 `advance done … rebuilds=`，也能用 `GetFluxRebuilds()` 读。 |

**为什么按输入帧切、而不是按输出帧切**：速度的拐点只出现在输入快照上，输出帧只是显示密度。绑输出帧的话，把帧数从 80 改成 160 会让重建次数平白翻倍；绑输入帧则帧数随便改、成本不变。

成本参考（6.17M 单元、整圈 0.8 s 约 30,700 子步）。重建一次的代价见「性能」：旧代码 166 ms，现在主机约 50 ms、设备约 19 ms，所以下表的绝对耗时按比例缩短（8 次/帧那一行原本 ~2 min，现在约 20–30 s），**但相对关系不变**——重建次数仍然是这张表要权衡的东西：

| 每输入帧采样 | 重建次数（整圈） | 整圈耗时（旧/设备） | 速度误差 |
| --- | --- | --- | --- |
| 无穷大（逐子步，旧行为） | 30,731 | ~85 min / ~10 min | 0 |
| **8（默认）** | 640 | **~2 min / ~30 s** | <1% |
| 1 | 80 | ~35 s / ~25 s | ~5% |

**代价**：段内速度是阶梯的（零阶保持），不是每子步线性插值的那个精确解；`Precision=Double` 的定量工作（transit time 之类）请把它调大。另外 `Substep = 0`（自动 CFL）时，段内沿用上一次重建算出的 `dt`，而速度在一帧内通常只变几个百分点——想更保守就把 `Max Courant` 降到 0.8。

两个属性都在参数签名里：改任一个都会清空帧缓存、从头积分（它们确实改变结果，不能让新旧采样混在一个场里）。

## 精度

`Precision`（默认 **Float**）同时决定**存储和算术**精度：染料场、通量、单元流出量、速度快照、帧缓存都跟着切换，输出数组也相应是 `vtkFloatArray` / `vtkDoubleArray`。几何量（单元中心、单元体积、面面积向量）、时间、CFL 估计始终是 double——它们只算一次，且直接影响稳定性判断。

选 float 的代价是守恒性从"舍入位级"退化到约 **1e-5 相对漂移**（长跑、十万级子步的估计），这个量级远小于一阶迎风本身的数值扩散，看图完全无感；要做定量（比如算 transit time 分布）就用 Double。

实测两种精度都跑同一套断言：float 守恒 ≤1e-4、double ≤1e-12，其余（有界、随流、散度、缓存命中/续算）完全一致。

## 参数

| SM 键 | 默认值 | 含义 |
| --- | --- | --- |
| `SpatialScheme` | 0（Cell Centred FVM） | 未知量在单元（FVM）还是顶点（P1 FEM）；切换会重建拓扑并从头积分 |
| `StationaryTimeIndex` | -1 | Stationary 下冻结到第几个输入时间步（0 基）；-1 = 用管道当前给的那一帧 |
| `FrameCount` | 60 | 静止输入的合成步数（≥2） |
| `TimeStep` | 1/30 | 合成步的物理间距（秒） |
| `OutputFrameCount` | 0 | Time Varying 下的输出帧数；0 跟随输入，≥2 在输入时间范围上均匀重采样 |
| `FluxSamplesPerFrame` | 8 | 每个输入帧区间最多重建几次通量；段内速度与通量保持 |
| `VelocityArrayName` | 空（自动找） | 只能是 3 分量数组，先单元后点；空、或名字在新输入上不存在时，按「活动矢量 → 速度名 → 第一个 3 分量」自动找 |
| `SourceMode` | 0（Continuous） | Continuous / Bolus / Initial Blob |
| `SourceCenter` | (0,0,0) | 注入球心（网格坐标） |
| `SourceRadius` | 2.0 | 注入球半径（网格长度单位） |
| `InjectionRate` | 1e-6 | 每秒注入的网格体积；浓度增量 = `InjectionRate·dt` / 源区网格体积 |
| `BolusDuration` | 1.0 | Bolus 的注入窗口（秒，从第一个输出时刻起） |
| `MaxCourant` | 0.9 | 显式子步上限，取值 (0, 1] |
| `Substep` | 0 | 子步长（输入的时间单位）；0 = 按 CFL 自动取，正数 = 固定；右侧 Refresh 按 Domain 重置到当前 CFL 最小值 |
| `UseGPU` | 1（开） | 子步循环和通量重建走 GPU（OpenCL）；重建装不下或核被拒时只有重建回退主机，子步仍在设备上；整条不可用时回退 CPU 并告警 |
| `MaxSubSteps` | 200000 | 安全阀：超出明确失败，不静默截断 |
| `DyeArrayName` | `DyeConcentration` | 输出标量名：FVM 是**单元数据**，P1 是**点数据** |
| `PointDyeArray` | 1（开） | 仅 FVM：额外写出点数据拷贝 `<DyeArrayName>Point`（顶点平均，随帧缓存）；关掉可省约 20% 缓存内存。P1 模式下这个选项不出现（解本身就在顶点上） |
| `CacheBudgetMB` | 4096 | 帧缓存预算（MB）；0 关闭，小于一帧时自动关闭。改成 0 或小于一帧会在下一次更新时清空已缓存的帧，面板上的绿块随之消失 |
| `Precision` | 0（Float） | 存储与算术精度；1 = Double，用于定量 |

速度、几何、`InjectionRate` 全部按网格自身单位（无量纲化）：速度是"网格单位/秒"，注入率是"网格单位³/秒"，报告体积也是网格单位³。节点不做任何物理单位换算。

## 输出

- `DyeConcentration`（默认 `vtkFloatArray`，`Precision=Double` 时是 `vtkDoubleArray`）：**FVM 是单元数据，P1 是点数据**（点名即解本身），并设为该位置的活动标量。
- `DyeConcentrationPoint`（**仅 FVM** 且 `PointDyeArray` 打开时，默认开；名字随 `DyeArrayName`）：单元场平均到顶点的拷贝，供 Contour / Volume 插值；随帧缓存，命中不重算。P1 模式没有这个数组。
- 字段数据：`DyeTime`、`DyeTotal`（网格体积单位）、`MaxDivergenceError`。
- 字段数据：`CflLimitedCell`（决定全局时间步的单元号）、`CflLimitedStep`（它的 $V/\sum\varphi_{\text{out}}$，秒）、`CflLimitRatio`（全网格 `V/Σφ_out` 中位数与它的比值）。比值接近 1 说明网格健康；到几十以上就是有单元在拖累整次推进。
- 字段数据：`ComputeBackend`（字符串，`CPU` 或 `OpenCL: <设备名>`），说明这一次的子步是谁算的；`FluxBackend` 说明通量重建是谁算的（两者可能不同）。
- 字段数据：`VelocityArray`（这次真正用的速度数组名）、`VelocityArrayGuessed`（1 = 节点自己挑的，0 = 名字命中）。换算例后染料走错方向，先看这两个。
- 字段数据：`CflTightCells`（落在 `dt` 极限 10 倍以内的单元数）。1 表示单个坏单元，成千上万表示一片问题区域。
- 字段数据：`CachedFrameTimes`（缓存帧的时间，升序，刻度条就是它）、`CacheStatus`（这次输出是积分得来 0、缓存命中 1、还是从缓存续算 2）、`CachedFrameMB`（缓存此刻占用的 MB，与面板右上角 `已用 / 预算` 和日志 `cache store … mb=` 是同一个数）。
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
| `velocity array="…" field=… source=…` | 这次用的速度数组、在单元还是点数据上，以及是面板指定的（`name`）还是自己找的（`auto` / `auto-stale`）。解析结果变化时才写 |
| `state reset at=…` | 为什么又从头算了 |
| `source cells=… volume=… mode=…` | 注射球命中了几个单元、源区网格体积（`mode`：0 连续 / 1 团注 / 2 初始团块） |
| `advance start from=… to=… frames=… store_times=…` | 开始推进；`store_times` 是这一段里要落帧的输出时间个数 |
| `advance estimate substeps=… dt=…` | 速度只有一个快照时，开始推进前给出的子步数估计 |
| `cfl limit cell=… centre=(…) dt=… median_step=… ratio=…` | **哪一格决定了全局 `dt`**；`ratio` 是相对中位单元格的倍数，大就是它在拖慢整次推进 |
| `cfl spread cells=… below_2x=… below_10x=… below_100x=…` | 有多少格挨着这个极限：`below_10x=1` 是一个坏单元，成百上千是一片区域 |
| `cfl worst rank=… cell=… step=… thickness=… speed=…` | `ratio ≥ 10` 时列出最差的几格，带坐标和形状/速度，直接定位 |
| `substep … is N times the CFL limit …`（WARNING） | pin 的 `Substep` 超过 CFL 上限时提示会过冲 |
| `advance substeps=k t=… dt=…` | **心跳，每 500 ms 一条**；`dt` 突然掉到 1e-7 就是尺度问题 |
| `advance sampling input_frames=… samples_per_frame=…` | Time Varying 下这一次推进的采样策略：几个速度快照、每个输入帧最多切几段 |
| `stage="advance" duration_ms=…`、`advance done substeps=… dt_first=… dt_last=… rebuilds=… samples_per_frame=… divergence=… backend=…` | 每帧真实子步数、**通量实际重建了几次**、散度诊断与实际执行后端 |
| `gpu state uploaded backend=OpenCL device="…"` | 第一次把状态搬上显卡；之后同一帧内不再上传 |
| `gpu disabled: …`（WARNING） | 请求了 GPU 但用不了（原因写在后面），本次运行余下部分走 CPU |
| `cache hit at=…` | 命中缓存，**没有积分**（回头拖） |
| `cache restore at=… target=…` | 从最近缓存帧接着往前积 |
| `cache store at=… frames=… mb=… crossed=…` | 本次存帧后的缓存规模；`crossed` 是沿途额外存下的输出帧数 |

建拓扑的每个阶段都有记录，**不存在没有日志的黑洞**。

**按现象对号：**

- `substeps` 一直涨、`t` 几乎不动、`dt` 很小 → CFL 卡死。**先看 `cfl limit cell=` 那行的 `ratio`**：几十以上就是有单元在拖累全网格，日志里的 WARNING 会说是薄片还是速度尖峰；`ratio` 接近 1 才轮到怀疑尺度。
- 停在 `topology build cells=…` 不动 → 对着最后一条 cells 值和总 cells 数，看是不是卡在某个单元上；超大面（>16 点）和退化单元会走失败路径并写 `vtkErrorMacro`。
- `advance aborted substeps=…`（ERROR 级）→ 撞 `MaxSubSteps`。速度只有一个快照时这条会在**第一步之前**就报出来，并指出是哪个单元，不用等几小时。
- 没有 `dye.log` → 被 `VESPA_LOG_ENABLED=0` 关了，或管道根本没执行到本节点。
- `divergence=` 明显非 0 → 速度场与网格不匹配，先修速度再看画面。
- 勾了 `GPU Acceleration` 但 `advance done … backend=CPU` → 看 `gpu disabled: …` 那行的原因（没有 ICD、显存不够、驱动编译失败），没有那行说明这次没有推进（例如命中缓存）。
- `request time=` 全是同一个值 → 动画没有在推进（时间轴没接上本节点，见"时间语义"里的那段说明），不是求解卡住。

日志本身不影响计算：关掉时 `LogRun` 的 `RunId` 为 0，所有写入都是空操作。

## 显示

**注入球**（`SourceWidgetVisible`）只是编辑源区的控件，不参与计算，也不清缓存。画面上只有球本身（没有手柄小球、没有半径线、也没有 `R / θ / φ` 那串数字标签），左键拖动是移动、右键拖动是缩放。

**拖动只暂存，Apply 才重算**：松手时球的新位置和半径写进 `SourceCenter` / `SourceRadius` 的**待应用值**（面板里 Source Center / Source Radius 两行也会同步显示），并让 **Apply 亮起**；输运在点 Apply 之后才跑一次（开着 Auto Apply 时由它代替）。这样摆注入点、反复调位置都只是移动那个球，不会每松一次手就把帧缓存清掉、从头积一遍。拖完点 Reset 会丢掉暂存值，球回到上一次 Apply 的位置。

同一时刻还会把这个视图的**旋转中心**移到球心——之后转视角是绕注入点转，而不是绕原来那个中心（相机本身不动，所以视口不会跳）。

它的显隐和 ParaView 官方 3D widget 一个规则（`pqInteractivePropertyWidgetAbstract`：`isSelected() && isWidgetVisible() && view()`）：**只要这个节点在 Pipeline Browser 里被选中**（属性面板是它）且勾着这个开关，球就显示，**跟节点的眼睛无关**——把染料输出关掉再摆注入点，正是它最有用的场景。改选别的节点时球会跟着隐藏，选回来再出现。属性值全程不变，所以关掉再打开不会重启输运。

本节点**不预设表示法**：输出首次显示时用视图的默认（`Surface`），由使用者自己选。原因是非结构网格的体渲染有条件（见下），在大网格上自动切过去只会看起来像卡死。

想看染料本身：

- **体渲染走 OSPRay**。把渲染后端切到 OSPRay（`View` 属性里的 `Backend` / 渲染器选 `OSPRay` 的 path tracer 或 scivis）可以直接体渲染这套网格；OpenGL 后端对非结构体数据通常不支持体渲染。
- 不想折腾后端时：`Threshold`（`DyeConcentration > 0.05`）看团块实体，或 `Contour` 取一个等值面，都比不透明的表面渲染能说明问题。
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

`TestDyeTransportSource.exe -bench-scheme [across]` 在同一套**四面体**直管上跑两种离散并打印未知量数、耗时、守恒量和质心（`across` 默认 30，即 54 万四面体）：这就是看 P1 收益的地方（54 万四面体：未知量 540,000 → 97,061，耗时约 2×）。`TestDyeTransportSource.exe -bench` 额外跑一次 32 万单元的后端对比（Sequential vs TBB），不计入 ctest 的通过/失败判定。`TestDyeTransportSource.exe -bench-flux [samples] [across]` 单独量一次**通量重建**：时变输入 + 逐子步采样（`samples` 默认 1000000，即比子步数还大，每个子步重建一次），`across` 给基准网格的横截面（默认 40，即 320k 单元；100 → 2.0M，160 → 5.12M）。它把"几乎不重建"（`samples=1`）和"逐子步重建"跑两遍，两者之差除以重建次数就是一次重建的边际成本；两次都会打印 `FluxBackend`，可以用它确认设备侧的路径真的在跑。

**注入球控件**：`ParaViewPlugin/Testing/DyeSource` 是独立 Qt/ParaView 程序（加载实际 `VESPAPlugin`，见该目录 README），用**真实鼠标事件**拖动里面的小球，断言松手只暂存（勾选值、节点 MTime 都不动）、Apply 才推给节点、Reset 丢掉暂存。改这个控件的“拖动 / Apply”语义后跑它。

**缓存刻度条**：`ParaViewPlugin/Testing/DyeCacheTimeline` 是同类独立程序，按属性面板的路径创建 `shyx_dye_cache_timeline` 控件，跑几帧后拉一次 `CachedFrameTimes` / `CachedFrameMB`，断言帧数 > 0、已用 MB > 0 且小于预算，并把刻度条渲染成 PNG 供人工看排版。改标签、字号或刻度条布局后跑它——`<已用> / <预算> MB` 就是画面上的那个数。

**踩过的两个坑**（改测试前先看）：
- **单元体积按输入坐标算**。`vtkPoints` 默认是 `VTK_FLOAT`，0.1 存成 0.100000001490…，体积于是不等于解析的 0.001。测试若要按体积加权判守恒，要么把点设成 double，要么比较等体积单元的 `Σc`。这也意味着实际数据里 `DyeTotal` 的绝对值只取决于网格给出的几何，不要拿解析体积去对。
- **迎风格式一定有数值扩散尾**。一阶迎风的下游浓度按每单元约 ν/(1-ν) 的比例指数衰减，ν 是 Courant 数。所以 `DyeConcentration` 在远离团块的地方会出现极小但**非零**的值——这不是泄漏。渲染时用 opacity ramp 或 `Threshold` 切掉；判定泄漏要看的是"是否有 O(1) 的浓度出现在下游"。
