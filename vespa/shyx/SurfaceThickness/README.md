# vtkSHYXSurfaceThickness

菜单 **SHYX Surface Thickness**。给表面每个顶点写局部壁厚，几何与拓扑不变。

**默认 Self-proximity**：在 `Max Distance` 内找欧氏最近的合格顶点，但丢掉 `Geodesic Rings` 次共单元跳以内的顶点（三角形上等同边跳，多边形上同一 cell 的所有角点算一跳）；`Inward Only` 默认要求候选方向与内法向夹角不超过 75°。不打射线，测的是顶点间距离；交叉面若没有足够近的采样顶点，不能保证得到 0 或真实面间距离。零法向会回退为外向 +Z，方向筛选不会自动关闭；合格的重合顶点则直接记 0。

**Ray along normal / Shape diameter**：沿内法向（或锥内多条射线取中位数）打到对面。交叉面或法向反了会不准，可用 **Flip Normals**。

| 点数组 | 含义 |
| :--- | :--- |
| `Thickness` | 壁到对侧距离；没打到为 **-1** |
| `ThicknessValid` | 1 = 有效（含厚度 0 的 kissing/交叉）；0 = 未找到对侧 |
| `ThicknessOverEdgeLength` | `Thickness / LocalEdgeLength`，坏段判据用这个（\(\rho \lesssim 2\) 往往已扁） |
| `LocalEdgeLength` | 该点入射边平均长 |

`Max Distance` 的 VTK 初始值 0 会解析为包围盒最长边的 5%（ParaView 也可从 Domain 初始化或 Reset，Scale 倍乘当前值）。它是近邻搜索半径，或从偏移后的起点算起的射线长度；射线模式的结果包含 `Ray Offset`，因此可能比 `Max Distance` 大一个偏移量。Field data `SHYXSurfaceThicknessSearchDistance` 是本次实际用的搜索距离。

纯 VTK（`vtkStaticPointLocator` / `vtkStaticCellLocator` + `vtkSMPTools`），不依赖 `VESPA_USE_SMP`。
