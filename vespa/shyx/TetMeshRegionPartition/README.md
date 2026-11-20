# vtkSHYXTetMeshRegionPartition

划分四面体网格。默认 **METIS k-way**（`PartitionMethod=2`）；可选 min-cut / 连通域。当前模块 CMake **必须**找到 GKlib 和 `METIS::metis`，安装路径写在本目录 `CMakeLists.txt`，没有顶层可选 METIS 开关。

METIS 对每个连通分量独立分区；分区数 ≤8 且分量小于 200000 个四面体时调用递归二分，否则用 k-way。实现不设置 `METIS_OPTION_CONTIG`，而是在 METIS 返回后拆开同标签的不连通部分，所以最终区域数可能超过目标值。运行耗时取决于网格和机器，不保证固定秒数。

端口 0 为原网格加 `RegionId` 与可选 `Overlap`；非四面体保留且 `RegionId=-1`。端口 1 为 dual graph（默认 Wireframe）。不在 Vascular 工具条。

参数见同目录 `SHYXTetMeshRegionPartition.xml`。
