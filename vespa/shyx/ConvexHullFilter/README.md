# vtkSHYXConvexHullFilter

输入点集的三维凸包：可选 `vtkCleanPolyData` → `vtkDelaunay3D`（Alpha=0）→ 表面提取 → 三角化。纯 VTK，不依赖 CGAL。

正常三维凸包需要至少四个非共面点，清洗后也须保留至少四点。滤镜会让所有输入点参与清洗，纯坐标点云无需先生成 vertex cells；未被原始单元引用的点同样参与凸包。

`CleanInputToleranceIsAbsolute` 关闭时，清洗容差是点集包围盒对角线的比例；开启时是输入坐标的绝对长度。

参数：是否清洗重合点、清洗容差。详见同目录 `SHYXConvexHullFilter.xml`。
