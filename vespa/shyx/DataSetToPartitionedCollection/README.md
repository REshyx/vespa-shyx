# vtkSHYXDataSetToPartitionedCollection

## 示意图

![DataSetToPartitionedCollection](../../../illustrate/DataSetToPartitionedCollection.png)

## 1. 目的与功能算法详细解释

### 🎯 核心目的
`vtkSHYXDataSetToPartitionedCollection` 模块的主要任务是将 `vtkDataSet`（通常为包含四面体单元的非结构化网格）转换并重组为兼容 `vtkIOSSWriter` (Exodus 格式) 要求的 `vtkPartitionedDataSetCollection` 数据结构。对提取出的边界 **`vtkPointData`** 标量（`PartitionPointArrayName`，默认 `EndpointIndex`）：**先**用 **`vtkThreshold`**（**`THRESHOLD_BETWEEN`**，区间端点**包含**；首分量落在 **(-∞, 0]**）配合 **All Scalars 关闭**（**任意角点**满足区间即可保留该单元），连通域结果 **`vtkAppendPolyData` 合并为 1 片**；**再**用 **`vtkThreshold`** 取首分量 **[1, +∞)**（同样任意角点），在该子网格上用 **`vtkPolyDataConnectivityFilter` 按连通性拆成 n 片**。若某单元**所有角点**的首分量都严格落在 **(0, 1)** 内，则**可能**不属于任一侧。最终得到 **至多 n+1 个** face 区域，依次生成 **`node_side{i}` / `side{i}`**（若「≤0」合并区域为空则为 n 对）。分界常量见源码 **`kPartitionLeZeroInclusive`** / **`kPartitionGeOneInclusive`**（0 与 1）。若点数组缺失或与点数不一致、或两步阈后均无单元，则回退为整张表面的 **特征角 + 连通域**；分区数组名为空时始终走特征角路径。若标量只在单元上，需先用 **Cell Data To Point Data** 等转到点。

### 🧠 算法流水线 (The Pipeline)
该转换过程分为以下具体步骤：

1. **提取体单元 (Volume Extraction)**：默认开启 **Require Exodus Compatibility**，支持四面体、六面体、voxel、楔体和金字塔；voxel 转为几何等价的六面体，保留点/单元数组。多面体及五/六角棱柱默认明确报错；仅在下游支持这些拓扑（如 OpenFOAM 导出）时关闭该选项，它们才会保留在体块中。体块重编点和单元 `GlobalIds`（1至N）。纯四面体块默认名为 `tetrahedra`，纯六面体/voxel 为 `hexahedra`，其余为 `volume`，metadata 与 Assembly 叶名一致。输入为 `vtkPolyData` 时直接使用表面，不生成体块；其它非 UG 数据集先取表面。
2. **表面剥离 (Surface Extraction)**：通过 `vtkDataSetSurfaceFilter` 提取上述体块的外边界，并保留体网格 Cell IDs 与 Point IDs 映射。
3. **归属映射 (Element Side Mapping)**：按 IOSS 拓扑的面顶点集合匹配边界，写入 `element_side`（体单元 GlobalId、从 1 起的 Exodus 面编号），包含六面体面序转换和 IOSS writer 对楔体的节点重排。找不到对应面时明确报错，不再回退为面号 1。若关闭兼容性要求并保留了不受支持的体拓扑，整份集合不生成 `element_side`，同时 warning 并在集合 FieldData 写 `SHYXExodusCompatible=0`；该输出仅供相应下游工具使用，不能用于 Exodus。兼容的体网格集合标记为 1。
4. **符号分区 (Sign split)**：在表面点标量上执行两步 **`vtkThreshold`**（**`THRESHOLD_BETWEEN`**，端点包含；均为 **`SetAllScalars(0)`**，即任意角点满足区间即可）+ **`vtkGeometryFilter`**：**(a)** 首分量 **≤0**（实现为到 0 的闭区间阈）→ 连通域后 **`vtkAppendPolyData` 合并为 1 个 patch（若有单元）；**(b)** 首分量 **≥1**（实现为从 1 起的闭区间阈）→ **`vtkPolyDataConnectivityFilter`** 拆成 **n** 个 patch。将 (a)（若存在）置于列表首位，再依次追加 (b) 的 n 个 patch，得到 **至多 n+1** 个区域后，再经 **Sort By Area**（若开启）重排整块列表。若数组无效或阈后为空则退化为 **`vtkPolyDataNormals` + `vtkPolyDataConnectivityFilter`** 对整张表面拆分。
5. **点集清洗 (Stripping Unreferenced Points)**：对各 patch 去除未引用点。
6. **节点与侧面生成 (Node & Side Sets Generation)**：每个 patch 默认生成 `side{i}` 与对应 `node_side{i}`（每点一个 `vtkVertex`），并恢复/写入 **GlobalIds** 等。修改 side 名后，配对 node 名使用 `node_` 前缀。
7. **数据装配 (Assembly Building)**：生成 `vtkDataAssembly`（`element_blocks` / `node_sets` / `side_sets`）。

只有 **port 0**，类型为 PDC；没有单独输出完整边界的 port 1。PDC 的块顺序为体块（若有）、全部 node sets、全部 side sets；属性面板则按体块、side sets、node sets 排列。两次点阈值独立执行：若一个单元同时有 ≤0 和 ≥1 的角点，它可能进入两侧，因此下游要求不重叠 patch 时应检查分界处。

## 2. 参数列表及其效果和含义

| 参数名称 | 类型 | 默认值 | 效果和含义 |
| :--- | :---: | :---: | :--- |
| **PartitionPointArrayName** | `char*` | `EndpointIndex` | **分区点数组名**。表面 `vtkPointData` 上用于「首分量 ≤0 合并 + ≥1 连通拆分」的首分量标量；需在点上。 |
| **FeatureAngle** | `double` | `70.0` | **特征角阈值**（回退路径）。 |
| **SortByArea** | `int` (布尔) | `1` (True) | **按面积排序**（对当前 **全部** patch 列表：≤0 的合并片 + ≥1 的各连通片）。 |
| **RequireExodusCompatibility** | `bool` | `true` | 默认拒绝 IOSS 不支持的体拓扑。关闭后可保留多面体和五/六角棱柱供 OpenFOAM 等下游使用；这类集合省略侧面编号并标记为不兼容，WSL 仿真节点会拒绝其 Exodus 导出。 |
| **ComputeBoundaryRadialValue** | `int` (布尔) | `0` (False) | 是否计算 `BoundaryRadialValue` 并将其乘入 `BoundaryRadialValueNormal`。启用时计算 `BoundaryRadialValue = 1 - x^a`，normal 为 `BoundaryRadialValue * sideNormal`；关闭时不生成 `BoundaryRadialValue`，normal 为 `sideNormal`。 |
| **BoundaryRadialNormalFalloffFactor** | `double` | `1.0` | 指数参数 `a`；仅在 `ComputeBoundaryRadialValue` 启用时使用。 |
| **BoundaryVariables** | `char*` | 空 | 由 `Partitioned block names` 面板的 Side set `Variable1/2/...` 列维护；空/NaN 不写体点。有限值写入体块点数据 `BoundaryVariable1`、`BoundaryVariable2`……（初始化为 NaN）。重复写入同一体点时 warning 并取平均值。 |
| **BoundaryWriteNormals** | `char*` | 空 | 由 `Partitioned block names` 面板的 Side set `Write Normal` 列维护（0/1，按行对齐）。勾选时将该 side 的 `BoundaryRadialValueNormal` 累加到体块点数据；与 Variable 无关。`BoundaryRadialValue` 不再写入体块。重复写入同一体点时 warning 并取平均值。 |
| **（面板）Partitioned block names 眼睛** | UI | 开 | 每行最前方的眼睛控制该 block 在当前视图中的显示，写入表示层的 **BlockSelectors / BlockVisibilities**，与 3D 视图右键 **Hide Block / Show Only Block / Show All Blocks** 共用同一状态。点击 Side set 或 Node set 的眼睛会成对联动。 |

## 回归验证

`Testing/` 可独立配置，不会配置主工程。使用与插件匹配的 VTK/IOSS SDK：

```sh
cmake -S vespa/shyx/DataSetToPartitionedCollection/Testing -B build/exodus-tests -DVTK_DIR=<VTK-config目录>
cmake --build build/exodus-tests --config Release --parallel 1
ctest --test-dir build/exodus-tests -C Release --output-on-failure
```

测试对每种支持的标准单元逐面做真实 Exodus 写出/读回，比较 side set 几何与 point/cell GlobalIds，并覆盖混合单元、共享内部面、voxel 数组保留、不支持拓扑、命名和 WSL 节点导出前校验。Windows 运行测试时需将匹配 SDK 的 DLL 目录放入 PATH。WSL 测试只使用本地目录和关闭脚本模式，不启动 WSL。
