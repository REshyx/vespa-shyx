# vtkSHYXSnappyHexMesh

进程内调用 **shyx-snappyhex** adapter（仓库根目录 `shyx-snappyhex/`）编进来的 `SHYXSnappyHex.lib`。菜单在 **Filters → SHYX**（不进 Vascular 工具条）。

**源码不进 vespa。** 官方树（`FOAM_SOURCE_DIR`，例如 sibling `OpenFOAM-v2412`）只读，不在那里 `Allwmake`、不生成 `OpenFOAMConfig.cmake`。CMake 只按 meshing 闭包编译需要的 `.C`，不把子集拷进仓库。边界、库列表、单独编译命令见 [`shyx-snappyhex/README.md`](../../../shyx-snappyhex/README.md)。

开启：`VESPA_USE_SNAPPYHEXMESH=ON`。默认探测 `../OpenFOAM-v2412`（需含 `src/wmake/etc`）。vespa 用 clang-cl + Ninja ExternalProject 编 adapter，不必先在 OpenFOAM 目录里安装。

MSVC 下 `VESPAPlugin.dll` 必须 `/WHOLEARCHIVE` 该 `.lib`（插件 CMake 已接）。不要用 WSL/MinGW 的 `.a`。滤镜在进程内调用静态库，不需要旁边再放 `snappy_cli.exe`。

加载时会尽量删除 `%TEMP%\shyx-snappy-*` 残留目录；目录里只要有文件被占用，整棵都不删。**Case Directory** 可选手动指定 OpenFOAM case 根目录（占位提示可留空）；留空则写到 `%TEMP%\shyx-snappy-<id>-<mtime>\case`。同一行 📂 打开实际写出目录。用户自选目录不会在下次 Apply 时删掉。加载时用 adapter 内存中的 `controlDict`，不读磁盘 etc。真正跑 snappy 时把内嵌 `cellModels` 写到 `%TEMP%\shyx-openfoam\etc`。

## 输入

- **Input**：`vtkPartitionedDataSetCollection`（推荐上游 **SHYX Selection Append Patches**）。每个分块写成一张整体 STL（`type triSurfaceMesh`），作为一个 searchable / patch。**不**解析 STL 多 `solid`，也**不**写 `regions { firstSolid / secondSolid }`。Append Patches 的 selection / pipeline / box / sphere 行在输出里都是同等分块；要做体积加密时把封闭的 box、sphere 或管线封闭面加进 Append Patches，再到本滤镜 **Region patches** 里按名引用（`inside` / `outside` / `distance`）。
- 单张 **`vtkPolyData`** 仍可直连，内部当成名为 `geometry` 的一块。
- **Feature edges**（可选，Properties 面板 pipeline 下拉，创建滤镜时不必选）：必须是 **`vtkPolyData` 线**（`VTK_LINE` / `VTK_POLY_LINE`），不要选 Input 那个 **PDC** 节点。正确来源：上游三角面 → **SHYX Extended Feature Edge Mesh**（或 VTK **Feature Edges**）→ 把该节点填进本下拉。Extended 输出（`FoamExtendedFeatureEdgeMesh` field）写成 `constant/extendedFeatureEdgeMesh/features.extendedFeatureEdgeMesh`；普通线写成 `constant/triSurface/features.eMesh`。已有 `.eMesh` 时用 **SHYX OpenFOAM eMesh Reader**（File → Open）。都会打开 `explicitFeatureSnap`。留空 `(none)` 则不写特征文件。若开了 Auto Apply，改下拉会立刻重跑整个 snappy。

Properties 三张表（Add partition 从 Input 分块名下拉，不是 3D 选择）：

- **Castellated** 组内
  - **Surface patches**（写入 `refinementSurfaces`）：Patch、Level min/max、`patchInfo` type（`wall` / `patch`）。空表 = 全部分块，用 Default surface level。
  - **Region patches**（写入 `refinementRegions`）：Patch、mode（`inside` / `outside` / `distance`）、Level；distance 时用 Distance。空表 = 不写体积加密。
- **Layer patches**（在 Layers 组后，写入 `addLayers`）：Patch、`nSurfaceLayers`（0 = 该 patch 不铺层）。空表且 Add layers 开 = 每个 surface patch 用 Default surface layers。全局 expansion / thickness 仍在 Layers 组。

关掉 castellated / snap / layers 时，用输入表面 AABB（加 Bounds margin）直接生成笛卡尔 `VTK_HEXAHEDRON` 背景盒，不写 OpenFOAM ASCII、不调用 snappyHexMesh。格子尺寸：`Background cell size > 0` 用该值，否则取加 margin 后最长边的 1/16。

每次跑完（成功或失败）都保留这一次的 Foam case，并在 case 根目录写 `case.foam`。Apply 过程中 ParaView 底部进度条会显示阶段（写 STL、castellated / snap / layers 迭代、读网格），点 Cancel 可中止。**Case Directory 留空**时每次 Apply 另开 `%TEMP%\shyx-snappy-<id>-<mtime>\case`，并尽量删掉上一轮自动创建的目录；指定了文件夹则写进该目录（覆盖），不删用户目录。滤镜输出用 ParaView 自带的 `vtkOpenFOAMReader` 读整棵 `vtkMultiBlockDataSet`（`internalMesh` 和 boundary patches），与 **File → Open** Case Folder 里的 `case.foam` 相同。关掉 castellated 时背景盒也包成单块 MultiBlock。分块 STL / `.eMesh` 在该 case 的 `constant/triSurface/`，面板 **Case Directory** 可选路径，**Case Folder** 显示实际写出位置。

**Inside points** 列表可 Add insidePoint：选中一行后视图里出现可拖动手柄。空列表仍用 AABB 中心；多个点写成 OpenFOAM `locationsInMesh`（zone `none`）。点必须落在要保留的单元格内，不要贴在面上。

## Block variables

网格划分成功后，Properties 里的 **Block variables** 表列出输出里的 **internalMesh** 和各 patch（名称只读，点 **Refresh** 从当前输出刷新）。**Add variable / Delete variable** 增删列，写法对齐 **SHYX Partitioned Collection Boundary Fields**。Patch 行可勾选 **Write Normal**；上方 **Compute Boundary Radial Value** 与 **Falloff Factor (a)** 控制是否把径向系数乘进法线。

有限值写成 OpenFOAM `0/shyx_BoundaryVariableN`（`type calculated` 的均匀 `volScalarField`），与 **SHYX Partitioned Collection To OpenFOAM** 的 `0/shyx_<name>` 相同：internalMesh 行写入 `internalField`，patch 行写入该 patch 的 `boundaryField`；空单元格 / NaN 写成 **0**（OpenFOAM 场文件不能含 NaN）。勾选 Write Normal 的 patch 写成 `0/shyx_BoundaryRadialValueNormal`（`volVectorField`，该 patch 的平均面法向；开启 Compute Boundary Radial Value 时为 `BoundaryRadialValue * patchNormal`，`BoundaryRadialValue = 1 - x^a`，同时写出 `0/shyx_BoundaryRadialValue`）。只改这些列 / Write Normal / 径向系数时，只要上一份 `constant/polyMesh` 仍匹配网格指纹，就**不会**重跑 snappyHexMesh，也不会另开 `%TEMP%/shyx-snappy-*-<mtime>`。关掉 castellated 时不写 `0/`，而是在背景 hex 的 CellData 上挂同名数组 `shyx_BoundaryVariableN`。

示例 dict 与笔记：

- `example/snappyHexMeshDict`：接近当前默认的示例配置，但显式关闭了 addLayers（滤镜默认开启）；使用前需准备背景网格及引用的 STL。
- `example/snappyHexMeshDict.official.zh`：OpenFOAM-v2412 官方 `etc/caseDicts/annotated/snappyHexMeshDict` 的中文注释译本（关键字仍是英文）。
- `example/snappyHexMesh.pipeline.zh.md`：三阶段、开口/孔洞、refinementSurfaces vs Regions、特征边与质量迭代（对照 v2412 源码）。
