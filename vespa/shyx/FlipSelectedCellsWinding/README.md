# vtkSHYXFlipSelectedCellsWindingFilter

菜单 **SHYX Flip Selected Cells Winding**。翻转选中单元的顶点绕向。端口 0 `vtkPolyData`，端口 1 可选 `vtkSelection`，或 `SelectionCellArrayName`。**若选区与 mask 都为空，则翻转所有单元。** 原有 point/cell 法线数组按原值保留，滤镜不重算法线；需要数组法线与新绕向一致时，应在下游重新计算。

参数见同目录 `SHYXFlipSelectedCellsWinding.xml`。
