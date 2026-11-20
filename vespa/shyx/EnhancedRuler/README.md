# vtkSHYXEnhancedRuler

交互测距尺（客户端 Qt widget `pqSHYXEnhancedRulerWidget`）。纯 VTK 测距逻辑，输出沿三角网格边或折线段的最短路径。输入接受任意 `vtkDataSet`，包括 ImageData/RectilinearGrid；非 PolyData 会先抽表面，并按保留的原始 point id 映射端点。端点 ID 始终属于原始 Input。内部点或未被单元引用的点若不在提取表面上，则没有表面路径。两端点相同或不可达时 `GeodesicDistance=-1`。

参数见同目录 `SHYXEnhancedRuler.xml`。
