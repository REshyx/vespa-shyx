# vtkSHYXEndpointStentPlacement

在中心线上用双手柄路径放置端点袖套，变形模型与 Vascular Stent 相同。输入：vessel + Centerline。widget：`vespa_shyx_endpoint_stent`；`SHYXEndpointStentWidgetRepresentation` / `vtkSHYXEndpointStentRepresentation`。不在 Vascular 工具条。

参数见同目录 `SHYXEndpointStentPlacement.xml`。

自定义直径、长度和测地影响范围都直接使用输入坐标的长度单位。内置冠脉支架规格表以毫米给出，数值直接用于几何计算，不做单位换算；使用规格表时，血管和中心线坐标应采用毫米。
