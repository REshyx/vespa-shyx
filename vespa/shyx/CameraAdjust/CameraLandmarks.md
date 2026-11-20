# SHYX Camera Landmarks

**Sources → SHYX → SHYX Camera Landmarks** 是无输入的点位与视角记录节点。复用 Camera Adjust 的相机存储和客户端表格；原有 Camera Adjust 的机位顶点输出保持兼容。

每条预设保存当前 RenderView 的 Position、FocalPoint、ViewUp、ViewAngle、ParallelScale 和 ParallelProjection，并在 **FocalPoint** 处生成一个实体小球。

| 操作 | 行为 |
|------|------|
| Add (current camera) | 记录当前活动三维视图，新增预设，默认显示小球 |
| Update selected | 用当前相机覆盖选中行，保留名字和可见性 |
| Delete selected | 删除选中预设，支持多选 |
| Name | 双击改名 |
| 第一列眼睛 | 显示或隐藏该预设的小球，保留相机记录 |
| 表头眼睛 | 全部显示或全部隐藏；部分隐藏时点击全部显示 |
| 每行右侧 Apply | 立即恢复该行相机，并将旋转中心设到焦点 |
| Apply to view / 双击焦点 | 恢复所选相机 |

列表编辑、删除、可见性和半径修改遵循 Properties 面板的 **Apply / Reset** 流程。行末 Apply 只应用相机，隐藏的点位仍可应用；切换视角不重新执行源节点。预设和可见性保存在节点 SM 属性中，随 `.pvsm` 工程恢复。

**Marker Radius** 使用世界坐标单位。`0` 自动取各预设相机到焦点距离的 1%，相机与焦点重合时使用 `0.01`；正数统一指定所有小球半径。输出为 `vtkPolyData`，默认 Surface。点和单元数组 `CameraIndex` / `CameraName` 标识原始预设行；隐藏中间行不会重编号。字段数据保留全部 `CameraName`、`CameraPositions`、`CameraFocalPoints`、`CameraViewUps`、`CameraLens`、`CameraVisibilities`，即使全部隐藏也保留记录。

`CameraVisibilities` 是与相机列表行对齐的换行分隔 `0/1` 字符串，缺失条目默认可见。其余相机属性格式见 [Camera Adjust](README.md)。

```python
from paraview.simple import *

marks = SHYXCameraLandmarks()
marks.CameraNames = 'Front\nSide'
marks.CameraPositions = '0,0,100\n100,0,0'
marks.CameraFocalPoints = '0,0,0\n10,0,0'
marks.CameraViewUps = '0,1,0\n0,1,0'
marks.CameraLens = '30,1,0\n30,1,0'
marks.CameraVisibilities = '1\n0'
marks.MarkerRadius = 0.5
Show(marks)
Render()
```

实现与 XML 位于 CameraAdjust 模块，新增依赖 `VTK::FiltersCore` 和 `VTK::FiltersSources`，无 CGAL 依赖。菜单暂用共享 `:/VESPA/SHYX_Default.svg`。
