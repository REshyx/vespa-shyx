# vtkSHYXVascularStentPlacement

沿中心线一段对血管表面做**变形**（不是单独生成支架网格）。输入：vessel + Centerline。交互圆柱 widget：`vespa_shyx_vascular_stent_cylinder`；SM `SHYXImplicitCylinderWidgetRepresentation` / `vtkSHYXImplicitCylinderRepresentation`。不在 Vascular 工具条。

参数见同目录 `SHYXVascularStentPlacement.xml`。

`StentPlacementAffectMask` 的 0 / -1 表示变形前是否位于 strict 区域，不是最终是否发生位移；-1 的点仍可能在测地过渡带内移动。实际总位移看 `StentPlacementDisplacement`。半径、长度和测地影响范围直接使用输入坐标的长度单位。
