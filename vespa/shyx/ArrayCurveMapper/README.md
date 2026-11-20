# vtkArrayCurveMapper

参数名按 C++ / Server Manager（SM）键列出。Python 点属性名由 XML label 生成，可能与这些键不同；按键访问可用 `proxy.SetPropertyWithName("SM键", value)` 和 `proxy.GetPropertyValue("SM键")`。

## 示意图

![ArrayCurveMapper](../../../illustrate/ArrayCurveMapper.png)

## 1. 目的与功能算法详细解释

**目的**：
`vtkArrayCurveMapper` 接收指定的**点或单元**数组（标量或多维向量），通过分段线性传递函数映射到新区间。点、单元同名时**优先单元数组**。菜单 **SHYX Array Curve Mapper**，proxy `SHYXArrayCurveMapper()`。

**算法流程**：
1. **输入验证与浅拷贝**：首先检查输入数据 (`vtkDataSet`) 是否有效。确认后，利用浅拷贝 (`ShallowCopy`) 复制输入数据到输出中，以保留原有网格拓扑与非相关属性；不要求输入非空。
2. **提取目标数组**：未指定 `InputArrayName` 或未配置传递函数时直接返回成功，保持数据原样。指定了名称却找不到元组数与对应点数/单元数匹配的数组时，输出错误并返回失败。
3. **数据预处理与范围限制**：遍历选中点数组或单元数组的全部元组：
   - 对于多维向量（如坐标或速度），计算其模长 (Magnitude) 作为标量值。
   - 对于标量数据，直接读取。
   - 将提取的数值严格限制 (Clamp) 在 `[InputRangeMin, InputRangeMax]` 区间内。
4. **曲线映射 (Curve Evaluation)**：使用限制后的数值在 `vtkPiecewiseFunction` 中查询。曲线 **Y 轴为物理输出值**（落在 OutputRange 内），不再使用归一化 `t`。
5. **输出钳制**：将曲线求值结果再钳制到 `[OutputRangeMin, OutputRangeMax]`。
6. **输出装载**：默认用映射结果**覆盖**原数组（同名、1 分量标量；矢量会被标量替换）。勾选 `CreateMappedArray` 后改为写入 `OutputArrayName`（默认 `"MappedArray"`），原数组保留。无论哪种模式，结果都会设为该属性类型（Point/Cell）的 **Active Scalars**。

---

## 2. 参数列表及其效果和含义

以下为该模块的核心配置参数及扩展参数：

### 核心映射参数
* **`InputArrayName`** (string): 输入数组名称。指定需进行映射处理的数据列。
* **`CreateMappedArray`** (bool, 默认关): 关则覆盖原数组；开则写入新数组 `OutputArrayName`（默认 `"MappedArray"`）。
* **`OutputArrayName`** (string): 仅在 `CreateMappedArray` 打开时使用。默认 `"MappedArray"`。
* **`InputRangeMin` / `InputRangeMax`** (double): 输入数据范围限制（默认 `[0.0, 1.0]`）。超出此区间的原始值将被截断并限制在该边界上。
* **`OutputRangeMin` / `OutputRangeMax`** (double): 输出数据的目标范围（默认 `[0.0, 1.0]`）。曲线控制点的 Y 值与此范围一致。
* **`CurveTransferFunction`** (`vtkPiecewiseFunction*`): 分段线性传递函数；X = 输入值，Y = 映射后的输出值。面板提供可编辑曲线与输入/输出直方图预览。**Live hist** 默认关闭；勾选后拖动曲线会实时刷新直方图，关闭后直方图保持上次结果，可用 **Refresh** 手动刷新。**Reset** 把输入/输出范围还原为数组 min–max 并清成线性恒等曲线。

C++ 头文件里仍有 `RepresentationMode` / `Opacity` / `Trunc` / `Pow` / `IntegrationScale` / `Time*` / `AnimationArrayName` 等成员，**未写入 XML，`RequestData` 也不读取**，对 ParaView 面板无效。
