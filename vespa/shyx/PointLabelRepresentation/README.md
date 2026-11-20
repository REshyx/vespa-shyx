# vtkPointLabelRepresentation

Display 下拉 **`Point Label`**（不是 Filters 菜单）。不要 `PointLabelRepresentation()`。

Python：`GetDisplayProperties().Representation = 'Point Label'`，下表为 **SM exposed 键** `PL_*`。Python 用 `disp.SetPropertyWithName('PL_ShowPointLabels', 1)` / `disp.GetPropertyValue('PL_ShowPointLabels')`；这些 exposed 键也可直接作为点属性，例如 `disp.PL_ShowPointLabels = 1`：

| 属性 | 默认 | 说明 |
|------|------|------|
| `PL_ShowPointLabels` | 1 | 显示点标签 |
| `PL_OccludeLabels` | **0** | 0 = 在 renderer overlay 阶段绘制并关闭深度测试（始终置顶，不遮挡）；XML 默认关 |
| `PL_ShowEdges` | 0 | |
| `PL_VertexOnly` | 1 | |
| `PL_PointLabelArray` | 空 | 空则用当前 active scalars |
| `PL_MaximumNumberOfLabels` | 2000 | |
| `PL_LabelFormat` | | |
| `PL_LabelColor` | 0 0 0（黑） | 浅色背景上的剪裁面数字默认用黑色 |
| `PL_DepthOffset` | -4 | |

XML：同目录 `PointLabelRepresentation.xml`。
