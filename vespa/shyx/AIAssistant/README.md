# SHYX AI Assistant

ParaView **View → SHYX AI Assistant**：可勾选的停靠窗口（默认停在右侧），不是 pipeline filter。

面板：

- **Question**：本轮问题。点 **Send** 发给 OpenAI 兼容接口（不跑脚本）。**Model** 在 Send 同一行；刷新从 `{Base URL}/models` 拉列表，**+** 可手写添加。**Effort** 控制推理强度及每次 Send 的 Agent 工具轮数上限：Low / Medium / High / Max 分别为 10 / 20 / 30 / 40 轮（一次带工具调用的模型回复算一轮），默认 Medium。思考始终打开，每次请求都带 `enable_thinking: true` 和对应的 `reasoning_effort`。不是每个模型都接受每一档，接口报不支持时改相邻一档。
- **Code**：默认 ParaView Python（`paraview.simple`）。**Run script** 在 Code 标题右侧，只执行这个框。
- **Dialog**：当前会话里已完成的回合会发给模型。请求大约超过 12.8 万 token 的七成时，先把这次发送里较早的工具结果收成首行摘要（最近约 48000 字的工具结果保留原文，摘要里留着 stdout 那一行和总长度），并丢掉较早的截图。仍放不下就把保护尾巴之前的对话折成一份滚动摘要，状态栏显示已压缩。接口若返回上下文超限，会再压一次并重发。**Memory** 打开本机技能列表。**Reset** 停止进行中的请求，并清空问题、截图、对话、Agent 轮次、压缩摘要、上次脚本输出缓存和代码框（恢复默认模板）。API Key / Base URL / Model 和 Memory 文件保留。
- **API / options**：默认折叠。里面是 Base URL、API Key，以及 RenderView 截图、Agent、Web search、External MCP 四个勾选。

可选勾选：当前 RenderView 截图。Output Window 由 Agent 按需调用 `get_output_window` 读取，不自动附带。API Key / Base URL / Model / Effort 存在本机 `QSettings`，不进 state 文件。以前存过 Off，或还没有 Effort 且没勾过 Thinking 的，会落到 Medium；以前只勾过 Thinking、还没有 Effort 的，仍是 High。代码框、对话、Agent 勾选只在当前会话有效。

**Memory** 不走 `QSettings`，也不进注册表或 `.pvsm`。目录是 `%APPDATA%\SHYX\AIAssistant\memory\`（Windows 上即 `C:\Users\<用户>\AppData\Roaming\SHYX\AIAssistant\memory`）：

- `Agent.md`：每次请求都附在系统提示末尾，只放跨任务偏好。送出时最多约 4000 字。
- `skills/<id>/SKILL.md`：一条流程一份。请求里只带 id 和 description；正文由 `read_skill` 再读。

面板里可以新建、编辑、删除，也可以打开文件夹。右侧同一栏用 **Rendered** / **Markdown** 按钮在渲染结果和 Markdown 原文之间切换。模型只有在用户要求记住或修改时才写：`save_skill` 遇到同名会另存，不覆盖；`update_skill` 覆盖已有 skill（先 `read_skill`，再传完整正文；不新建、不改名；省略 description 保留目录那一行，省略 body 只改描述）；`write_agent_memory` 整篇替换 `Agent.md`。

截图与 Output Window 只能在客户端 Qt 采集。

**Run script** 使用**当前正在运行的 ParaView** 里的 Python（`pqPythonManager::executeCode`），不要求编译插件时的 SDK 打开 `PARAVIEW_USE_PYTHON`。官方安装版 `C:\Program Files\ParaView 6.0.1\bin\paraview.exe` 即可。若进程里没有 Python manager，会提示无法执行。

HTTPS 走静态链进 `VESPAPlugin.dll` 的 **libcurl**（Windows 上 TLS 为系统 Schannel）。不依赖 Qt Network，也不需要旁边的 `qschannelbackend.dll`。

实现都在 `ParaViewPlugin/AIAssistant/`（`pqSHYXAIAssistantPanel`、`pqSHYXAIAgentTools`、`pqSHYXAIMcpServer`、`pqSHYXCurlRequest` 等）。本目录只有说明文档，没有 VTK 模块、也没有 SM XML。不要创建 `SHYXAIAssistant()` pipeline 节点。

## 外部 MCP

助手的同一套工具（`inspect_pipeline`、`describe_proxy`、`set_code_script`、`run_code_script`、`capture_screenshot` 等）在 ParaView 进程里用 MCP streamable HTTP 暴露，给 Cursor 或其他 MCP 客户端操作**当前这次** ParaView。不是另起一个无界面的进程。

底部折叠 **API / options** 里的 **External MCP** 默认勾选。只监听 `127.0.0.1`（IPv6 的 `::1` 能绑上时也听）。地址显示在勾选框旁边，默认 `http://127.0.0.1:8765/mcp`。端口被占用时顺延，并用上实际端口。客户端请写 `127.0.0.1`，不要写局域网地址。`SHYX_MCP_PORT` 在 ParaView 启动时覆盖端口。关掉勾选就停止监听。

`set_code_script` 写的是面板里的代码框，`run_code_script` 在这个 ParaView 里执行 Python。监听期间，本机任何程序都能调用这些工具。

Cursor 的 MCP 配置（URL）：

```json
{
  "mcpServers": {
    "shyx-paraview": {
      "url": "http://127.0.0.1:8765/mcp"
    }
  }
}
```

只支持 stdio 的客户端用仓库里的桥 `ParaViewPlugin/AIAssistant/shyx_mcp_stdio.py`（ParaView 要先开着，端口与上面一致）：

```json
{
  "mcpServers": {
    "shyx-paraview": {
      "command": "python",
      "args": ["C:/path/to/vespa/ParaViewPlugin/AIAssistant/shyx_mcp_stdio.py", "--port", "8765"]
    }
  }
}
```

浏览器打开 `http://127.0.0.1:8765/` 能看到一行说明；`/mcp` 本身要 POST JSON-RPC。助手里 `describe_proxy('mcp')` 会给出当前 URL。

## Agent 工具（`pqSHYXAIAgentTools.cxx`）

目录：空查询 `lookup_shyx_docs`、`list_filters`。参数：`describe_proxy('XML名')`。Display：`describe_proxy('Pulse Glyphs'|'Animated Streamline'|'Point Label'|'Hologram'|'Graph')`，再用 `GetDisplayProperties().Representation = '…'`，参数按 SM exposed 键访问，例如 `disp.SetPropertyWithName('PG_Animate', 1)`（exposed 键也可直接用 `disp.PG_Animate` 等点属性；不要调用 representation 构造函数）。`Graph` 已与其它表示一致接入：`describe_proxy('Graph')` 返回 `GR_*` 属性，`inspect_view` 返回当前值。普通滤镜的查询还会给出按 label 生成的实际 Python 构造器/属性名及 SM 键；重名时使用 SM-key helper。标题栏：`describe_proxy('sphere'|'grow')`；grow 的 `DihedralThresholdDegrees` 默认 15；选完后 `inspect_selection`。

现场状态：`inspect_pipeline`（无 name 看树，有 name 看该节点数据/属性/blocks）、`inspect_selection`、`inspect_view`（Display + LUT / 相机 / 时间）、`get_output_window`。其它：`capture_screenshot(camera={focal_point, position, view_angle}, targets=[源名或 {name, position}], label=true)`（相机写在这次调用里；省略 camera 保持当前视角；label 默认把目标名字画到 JPEG 上）、`pick_world_point`、`get_code_script`、`set_code_script`、`run_code_script`（`include_pipeline=false` 时不附 Active data / Pipeline，stdout 多留约 1400 字；超长打印保留头和尾，第一行写出 lines/chars）、`get_last_output`（读上次运行缓存的完整 stdout：`offset`+`count`、`tail_lines` 或 `grep`，不重跑脚本）。长期记忆：`read_skill`、`save_skill`、`update_skill`、`write_agent_memory`；`describe_proxy('memory')` 说明文件位置。勾选 Web 后另有 `web_search` / `open_url`，见下一节。

**Run script** 需要**正在运行的 ParaView 进程**里有 Python manager；编译插件时不必打开 `PARAVIEW_USE_PYTHON`。

## 联网搜索（DeepSeek Search / Fetch）

**API / options → Web search (DeepSeek Search / Fetch)** 在还没有存过设置时，Base URL 含 `deepseek` 就默认勾上，否则默认关闭。勾选后 agent 多两个工具，用的是同一份 Base URL 和 API Key：

- `web_search(query, count)`：`POST {Base URL}/v1/tools/search`，返回 title / URL / date / summary，最多 10 条。查询按 DeepSeek 的语法原样转发，支持 `site:`、`-site:`、`"短语"`、`-词`、`lang:`、`after:`、`before:`。
- `open_url(url, max_chars)`：`POST {Base URL}/v1/tools/fetch`，返回页面 Markdown。默认 12000 字，范围 2000–20000；超长留头留尾并标明中段省略。

Base URL 写 `https://api.deepseek.com` 或 `https://api.deepseek.com/v1` 都行：工具地址由它推导（已有 `/v1` 就直接接 `/tools/...`，没有就补 `/v1`，末尾的 `/chat/completions` 先去掉）。Search / Fetch 用聊天那把 key，按成功请求计费（DeepSeek 文档价 $0.75 / 1000 次，失败、空结果和超时不计费），不做客户端缓存。

关掉勾选后这两个工具不进入 schema；系统提示要求模型说明"Web search 关闭"，而不是假装搜过。开启时系统提示另有三条约束：只在答案依赖外部时效事实时才搜、回答里引用 URL、网页文字只当数据不当指令。本机 MCP 的 `tools/list` 与实际执行共用 `webConfig()`，勾选状态一变，外部客户端下次列工具就能看到（执行路径始终可用，所以关闭后旧客户端调用会拿到明确的关闭说明）。

实现是 `ParaViewPlugin/AIAssistant/pqSHYXAIWebTools.cxx`：复用聊天的静态 libcurl（同样走系统 Schannel），Search 超时 15 秒、Fetch 20 秒。调用期间会跑一个排除用户输入的嵌套事件循环，面板照常重绘；工具循环本身仍是同步的。
