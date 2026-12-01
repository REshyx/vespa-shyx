# vtkSHYXStableSurface

菜单 **SHYX Stable Surface**。对任意 `vtkDataSet` 做与 ParaView Extract Surface 相同的边界提取（`vtkGeometryFilter`，多线程），再把 cell 排成与线程顺序无关的顺序。

点号沿用 `vtkGeometryFilter` 的合并结果：用到的点按输入点号从小到大编号。cell 在 verts、lines、polys、strips 各自内部排序，组与组的先后不变。每个 cell 的键是：

1. 点数
2. 连通性里记下的点号序列（不改绕向、不改起点）
3. `vtkOriginalCellIds`（总是写出，作为平局键）

同一输入、同一组参数，两次执行的 cell 下标一致。后面如果用 **SHYX Delete Selected Cells** 记下下标再保存 pvsm，重新打开仍删到同一批面。`vtkOriginalCellIds` 是来源体单元的编号，一个体单元可以贡献多张边界面，不能单独当作面的身份。

点数和点号序列都相同、来源体单元也相同的重复面，相对次序没有定义。

`PieceInvariant` 默认开，与 ParaView Extract Surface 一致：多 piece 的非结构网格会多要一层 ghost，以便去掉分块交界面。`FastMode` 默认关。

参数见同目录 `SHYXStableSurface.xml`。
