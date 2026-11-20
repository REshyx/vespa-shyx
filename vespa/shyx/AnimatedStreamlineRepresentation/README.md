# Animated Streamline Representation

Display 下拉 **`Animated Streamline`**。不要构造 representation proxy。Python：`disp.Representation = 'Animated Streamline'`。下表使用 SM exposed 键 **`AS_*`**，通过 `disp.SetPropertyWithName('AS_Animate', 1)` / `disp.GetPropertyValue('AS_Animate')` 访问；这些 exposed 键也可直接作为点属性，例如 `disp.AS_Animate = 1`。键包括 `AS_Animate`、`AS_TimeSource`、`AS_FrameRate`、`AS_LockToFrameRate`、`AS_FrameCount`、`AS_TimeScale`、`AS_IntegrationScale`、`AS_OpacityScale`、`AS_Trunc`、`AS_Pow`、`AS_Randomize`、`AS_RandomizeScale`、`AS_AnimationCoordinateArray`、`AS_AnimationCoordinateYArray`；`AS_FramesPerCycle` 是只读信息属性，见下文，Python 里可直接算。

## 示意图

![AnimatedStreamlineRepresentation](../../../illustrate/AnimatedStreamlineRepresentation.png)

## 1. 目的与功能算法详细解释

### 🎯 核心目的
在科学可视化中，展示流体（如风场、水流）的运动轨迹通常需要重构流线的几何顶点来生成动画，这会带来较高的 CPU 与内存开销。本模块的目的在于**通过纯 GPU 着色器 (Shader) 技术，在静态几何体上实现高效且逼真的流体动画效果**，从而显著提升渲染性能。

### 🧠 算法原理解析
其核心机制依赖于 `vtkAnimatedStreamlineCompositePolyDataMapper` 和自定义的 GLSL 着色器替换 (Shader Replacements)：
1. **数据准备 (CPU 端)**：读取选中的点数组（X 默认 `IntegrationTime`）并写入纹理坐标 `tcoord.x`；Y 未指定时为 1。若找不到 X 数组，Shader 改用顶点到模型坐标原点的距离 `length(vertexMC.xyz)`，并令 Y=1；这不是沿流线累计的弧长。
2. **顶点着色器 (Vertex Shader)**：提取纹理坐标，并传递给片段着色器。
3. **片段着色器 (Fragment Shader)**：利用公式计算出一个周期性的脉冲值 (Pulse)：
   ```glsl
   float mixValue = animCoordx * integrationScale + time * timeScale / animCoordy;
   float phase = fract(mixValue); // 取小数部分，实现循环动画
   float pulse = 1.0 - pow(clamp(truncValue * phase, 0.0, 1.0), powValue);
   ```
   随后，将计算得到的 `pulse` 与颜色的 Alpha（透明度）通道相乘。此操作能够使流线的局部区域变亮并呈现带拖尾的衰减效果，在时间变量 `time` 的驱动下形成流动的动画视觉体验。

---

## 2. 参数列表及其效果和含义

以下是控制流线动画表现的主要参数：

* **`TimeSource` (int, 枚举)**
  * **含义**：着色器时间项 `time` 的来源（默认 `0` = Real time）。
  * **`0` Real time (wall clock)**：`time = 墙钟秒数 - 创建时刻`。每渲染一帧，相位推进量等于**上一帧实际耗时**，所以渲染耗时抖动会直接变成脉冲速度抖动；同一帧渲染两次相位也不同。交互观看没问题，**导出序列图片时上下帧不连续**。
  * **`1` Render frames (image sequence)**：`time = FrameCount / FrameRate`，计数器在每次 `REQUEST_RENDER` 中**先 +1 再给 Shader 使用**（`Animate` 关时不加）。固定渲染调用序列下，每次推进 `1/FrameRate` 秒，不依赖单帧耗时。切到该模式时计数器归 0，下一次渲染使用 1；重复导出前需重新设 `FrameCount`，并保持相同的渲染调用顺序。计数不绑定动画时间步，额外交互渲染同样会推进它。
  * **注意**：该模式跟着"渲染次数"走，所以交互时播放速度取决于实际帧率（机器越快脉冲越快）——除非打开下面的 **`LockToFrameRate`**（默认开），它把交互刷新锁定到 `FrameRate`，于是预览速度 = 最终播放速度；导出时渲染次数 = 输出帧数，不受影响。
  * **Python**：带 `EnumerationDomain`，`disp.SetPropertyWithName('AS_TimeSource', 1)` 可以直接写（0/1 或枚举文本都行）；读回来是枚举文本（如 `'Render frames (image sequence)'`），不是整数。
* **`FrameRate` (double)**
  * **含义**：Render frames 模式下把帧号换算成秒的帧率（默认 `30`，范围 1～240）；该模式下 `LockToFrameRate` 打开时它同时是**交互预览的刷新上限**。
  * **效果**：设成序列将来**播放**用的帧率，脉冲速度就与 Real time 模式下相同；想整体放慢/加快直接用 `TimeScale`。
* **`LockToFrameRate` (bool, 默认开，仅 Render frames 模式)**
  * **含义**：把**交互预览**锁定到 `FrameRate` 帧每秒，而不是"机器能渲多快就渲多快"。
  * **效果**：`TimeSource = Render frames` 时，脉冲每帧推进 `1/FrameRate` 秒，锁帧后预览的推进速度 = `FrameRate` 帧/秒，也就是**最终导出序列播放时的速度**——换台更快的机器不会让动画变快，方便按最终速度调 `TimeScale`、`IntegrationScale`。
  * **附加收益**：刷新循环被节流到 `FrameRate`（默认 30 fps），不再满速空转，GPU/CPU 占用明显下降。
  * **关掉**：恢复旧行为（`endRender` 后立刻再渲一帧，跑满机器帧率）。
  * **Real time 模式不受影响**：墙钟驱动的速度本来就跟帧率无关，所以该模式不节流（刷新率越高越顺滑）。
  * **不影响导出**：`Save Animation` / 逐帧 `Save Screenshot` 是每帧同步渲染，不经过这个定时器，导出帧数与相位不受影响。
  * **实现**：客户端 `pqAnimatedStreamlineAnimationManager` 用单次 `QTimer` 调度下一帧，按"上一帧开始渲染到现在的耗时"补足剩余时间（`wait = 1000/FrameRate - elapsed`），所以实际节奏贴近 `FrameRate`，不会因为渲染耗时逐帧累积变慢；渲染比周期还慢时自动退化为能渲多快渲多快（此时预览比最终速度慢）。
  * **Python**：`disp.SetPropertyWithName('AS_LockToFrameRate', 0)` 或 `1`。
* **`FrameCount` (int)**
  * **含义**：Render frames 模式用的渲染帧计数器（默认 `0`）。
  * **效果**：要从确定的相位开始导出时重新设置它；例如 `disp.SetPropertyWithName('AS_FrameCount', 120)` 后，下一次启用动画的渲染使用计数 121。属性面板里显示的值只在属性更新时刷新，可能落后于实时计数器。
* **`FramesPerCycle`（只读信息行）**
  * **含义**：**一个脉冲周期有多少帧**，面板上直接显示成一行灰底信息（如 `Pulse cycle: 75 frames = 2.5 s at 30 fps (0.0133 per frame)`）。
  * **换算**：相位每帧推进 `TimeScale / (FrameRate × animCoordy)`，`fract()` 走满 1.0 是一个周期，所以
    `FramesPerCycle = FrameRate / abs(TimeScale)`（`animCoordy = 1` 时），一个周期时长 `1 / abs(TimeScale)` 秒；负 TimeScale 改变方向。
  * **会不会过时**：不会。这行字是**客户端**直接拿 `Frame rate` /`Time scale` 现算的，拖动滑块立刻跟着变，不依赖服务端属性回传。
  * **锁帧提示**：Render frames 模式下还会多一行说明预览是否锁帧（`LockToFrameRate` 开 → "Preview locked to N fps"；关 → 提示会跑满机器帧率）。
  * **例外**：`TimeScale = 0` 显示为无周期；选了 `Animation coordinate Y` 数组时，这行改成「per point」，不再给统一周期。单周期帧数不是整数时会提示选择覆盖整数个周期的导出帧数；面板没有读取实际导出帧数，也不校验序列是否闭环。
  * **无缝循环**：导出 `N` 帧要首尾相接，令 `TimeScale = FrameRate × k / N`（`k` 为整数）。例如 300 帧 / 30fps 用 `0.4`（4 个周期）。
  * **Python 注意**：该属性是 `information_only`。它已通过 exposed 键公开，可用 `disp.GetPropertyValue('AS_FramesPerCycle')` 读取，也可直接算 `disp.GetPropertyValue('AS_FrameRate') / abs(disp.GetPropertyValue('AS_TimeScale'))`（先排除 TimeScale=0），或用 `disp.SMProxy.GetProperty("AS_FramesPerCycle").GetElement(0)` 读服务端值（只在取信息时刷新，可能滞后）。
  * **XML 注意（两个坑都踩过）**：
    1. `Int/DoubleVectorProperty` 只要 `number_of_elements > 0` 就**必须写 `default_values`**（不想给默认值写 `default_values="none"`）。漏了会在服务端报 `No default value is specified for property` → `Could not parse property` → 子代理 VTK 对象为 NULL → 之后 `AddRepresentation()` 收到 null 直接崩 ParaView（表现为「随便 load 一个文件就闪退」）。
    2. `information_only="1"` 属性在没写 `panel_visibility` 时会被自动设成 `never`，**面板里完全不出现**。要显示只读信息行必须显式写 `panel_visibility="default"`。
* **`Animate` (bool)**
  * **含义**：动画总开关。
  * **效果**：设为 `true` 时启用动画渲染，设为 `false` 则保持静态展示。
* **`OpacityScale` (double)** 
  * **含义**：整体不透明度缩放（默认 `0.8`）。
  * **效果**：控制动画高亮部分的透明度。可适当调低以避免视觉过于强烈。
* **`TimeScale` (double)** 
  * **含义**：时间缩放系数（默认 `0.4`）。
  * **效果**：调节流动**速度**。值越大，动画演进速度越快。
* **`IntegrationScale` (double)** 
  * **含义**：空间积分缩放系数。建议默认约为 `100 / (L_max × V_max)`（约 100 个脉冲）。
  * **效果**：调节脉冲在空间上的**密集程度**（频率）。值越大，同一条流线上同时出现的脉冲高亮区域越多。
  * **默认 / Reset**：ParaView 自定义 Domain 用输入包围盒**最长边** `L_max` 与点数据最大速度幅值 `V_max` 近似 `animCoordx` 的 Δx，建议值 `num_pulses / (L_max × V_max)`（`num_pulses=100`）。属性旁 **Scale/Reset** 可刷新回该建议值；无速度数组时按 `V_max=1` 回退。
* **`Trunc` (double)** 
  * **含义**：截断阈值（默认 `2.0`）。
  * **效果**：控制脉冲的**有效长度**。它是对相位进行的乘积截断，值越大，发光部分占整体周期的比例越小，脉冲视觉上更短、更锐利。
* **`Pow` (double)** 
  * **含义**：衰减指数（默认 `1.0`）。
  * **效果**：控制 `1 - pow(clampedPhase, Pow)` 的形状。对 0 到 1 之间的相位，Pow 大于 1 会让脉冲更久保持明亮、接近尾端时下降更陡；0 到 1 之间的 Pow 会使亮度更早下降。
* **`Randomize` (bool)** 
  * **含义**：逐流线随机相位开关（默认 `false`）。
  * **效果**：种子点排成一条线或一个平面时，各条流线在 `animCoordx` 上的取值几乎同步，脉冲会像**层叠的片状**一起推进。打开后，**每条连通流线（polyline，或包在它外面的 tube 表面）**在写入 `tcoord.x` 时额外加一个随机的相位偏移，同一组件内所有点共用同一个随机数，因此单条流线上的脉冲仍连续，不同流线之间错开。
  * **注意**：偏移是烘进 `tcoord.x` 的（不新增顶点属性），所以需要 **`AnimationCoordinateArray` 指向的数组存在**；走原点距离回退（没有该数组）时不起作用。随机数由连通分量的锚点（点号最小的那个点）坐标做确定性哈希得到，拖滑块或重建纹理坐标时图案不会变；用 `Tube`/`StreamTracer` 生成的网格同样按连通分量分组，一个管套一条线时不会逐三角形乱跳；`MultiBlock`/PDC 每个 block 各一条流线时也会拿到不同相位。
* **`RandomizeScale` (double)** 
  * **含义**：随机相位的幅度，单位是**脉冲周期**（默认 `1.0`）。
  * **效果**：偏移量取 `[0, RandomizeScale)` 个周期，再除以 `IntegrationScale` 换算成 `tcoord.x` 的单位。`0` 等于关闭；`1` 时覆盖一个完整周期；大于 `1` 会跨多个周期，最终只使用小数相位，但具体图案仍可变化。一般用 `0`～`1` 做轻微错开。
* **`AnimationCoordinateArray` (string)** 
  * **含义**：主动画坐标绑定的数据列名（默认 `"IntegrationTime"`）。
  * **效果**：指定用于驱动 Shader 动画演化的物理量数组，通常为流线的积分时间。
* **`AnimationCoordinateYArray` (string)** 
  * **含义**：可选的副动画坐标数组名。
  * **效果**：在 Shader 中作为时间项的除数 (`time * timeScale / animCoordy`)。该参数支持基于局部标量场（如局部流速）实现非均匀的动画演进效果。
