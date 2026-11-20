# FTLEFilter：有限时间李雅普诺夫指数

`SHYX FTLE Filter` 从速度场计算点标量 `FTLE`，保持输入几何、拓扑和属性。支持 RK2 / RK4、正向 / 逆向积分，以及真实时间序列的 Pathline 积分。

参数表使用 C++ / Server Manager（SM）键。普通 Python 属性由 XML label 生成，例如 SM `VelocityArrayName` 对应 Python `VelocityArray`；通用写法是 `proxy.SetPropertyWithName("VelocityArrayName", "Velocity")`。

## 算法与两种模式

- **Streamline（默认）**：使用场景当前时间步的单帧速度，整个积分过程中保持它固定。只执行这一个输入帧；`StartTime` 不参与。
- **Pathline**：从绝对时间 `StartTime` 积分至 `StartTime + IntegrationTime`。通过 VTK `UPDATE_TIME_STEP` / `CONTINUE_EXECUTING` 请求覆盖区间所需的离散 `TIME_STEPS`，包含两端插值所需的邻帧。每片深拷贝后缓存，每个 RK 子阶段分别计算两帧的空间速度，再对实际时间线性插值；步长在时间片边界处截断，避免跨越插值折点。不会用当前场景时间代替 `StartTime`。

每个输入网格点作为初始粒子，完整积分后得到流图。`vtkGradientFilter` 计算其 Jacobian `F`；从 `FᵀF` 的最大特征值求

$$FTLE = \frac{\log(\sqrt{\lambda_{max}})}{|T|}.$$

形成张量前先按 Jacobian 的最大绝对分量归一化，再在对数域还原尺度，减少强拉伸时的平方溢出。

![FTLEFilter](../../../illustrate/FTLEFilter.png)

## 参数

| SM 键 | 默认值 | 含义 |
| --- | --- | --- |
| `IntegrationTime` | 1.0 | 有限、非零的有符号积分时长；负值逆向。不是流线长度 |
| `StepSize` | 0.1 | 有限正数，物理时间单位的最大 RK 步长；最后一步自动缩短。过小而无法可靠累计时失败 |
| `StartTime` | 0.0 | Pathline 的绝对起点。Streamline 忽略 |
| `IntegratorType` | 1（RK4） | 0=RK2，1=RK4；固定最大步长，不能当作 RK45 自适应误差控制 |
| `AdvectionMode` | 0（Streamline） | 0=冻结当前帧；1=按实际时间切片积分 |
| `VelocityArrayName` | 空 | 指定时先找同名点数组，再找单元数组；空时使用活动点矢量，找不到再用活动单元矢量。必须有名称、3 分量，且元组数与关联的点/单元数匹配 |

## 时间与输入约束

- 输入为有点、有单元的 `vtkDataSet`。Point Data 和 Cell Data 的三维速度均可使用。
- 多时间片必须保持数据类型、点坐标、单元拓扑及所选速度数组的名称和 Point/Cell 关联一致；目前不支持运动或重构网格，检测到变化即失败。
- Pathline 的完整正/逆向时间区间必须落在已有时间片范围内，越界明确失败；不会外推、夹到端点或只积分部分时间后仍除以完整 T。
- 没有时间步或只有一帧时按定常输入处理。只声明连续 `TIME_RANGE`、没有离散 `TIME_STEPS` 的时变源当前不支持，会明确失败。
- 中间 `StartTime` 的输出浮点点/单元数组按两邻帧线性插值，保留其名称和类型。整数、字符串、Field Data 及无法匹配的数组保留起点前一时间片的值，避免把标识符当作连续量。起点恰好为已有时间片时直接使用该片属性。
- 只缓存本次区间需要的时间片，运行结束、失败或取消时释放；长时间区间仍需要与所含时间片数量相应的内存。

## 输出与出界

- `FTLE`：活动点标量。
- `FTLEValid`：unsigned char 点数组，1 表示完成完整时长且流图 Jacobian 可用，0 表示无效。
- 粒子离开任一所需空间帧的网格、速度非有限、不能推进时间，或 Jacobian 不可用时，`FTLE=NaN`、`FTLEValid=0`。无效粒子的 NaN 也可能使相邻梯度无效，因此边界附近可能有更宽的无效带；不会用截短轨迹伪造完整时长的 FTLE。
- 输入 Point / Cell / Field Data 保留，输入本身不被改写；若已有同名 `FTLE` / `FTLEValid` 则在输出替换。内部 `FlowMapVectors` / `Jacobian` 不附加到最终输出。Pathline 输出数据时间标记为 `StartTime`。

## 验证

[Testing/TestFTLEFilter.cxx](Testing/TestFTLEFilter.cxx) 包含解析解回归：线性拉伸 FTLE≈1、常量平移≈0，覆盖 RK2/RK4、负 T、剩余半步、时间插值 / StartTime、分段时间场、出界、属性保留、异常参数和失败后的恢复。

[Testing/CMakeLists.txt](Testing/CMakeLists.txt) 既可被模块测试框架使用，也可作为独立工程直接编译当前模块源码，避免误测旧插件 DLL。具体命令与本机数值结果见 [FTLE 修复验证](../../../docs/ftle_fix_validation_2026-11-19.md)。
