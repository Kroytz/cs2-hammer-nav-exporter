# 逐项复现 `cs2-build.ini`

[English](RECOVERY.md)

最新记录：[2026-11-06 构建核对](updates/2026-11-06.md)。当前已完成静态分析和离线
测试，尚未重新运行 Hammer 生成/导出。配方中的 `accept` 是验收条件，不是已通过记录。

`recipes/*.yaml` 为 `cs2-build.ini` 的每个 `Section.key` 提供一条独立记录，
包括当前值、类型、置信度、搜索锚点、恢复步骤、当前版本证据和验收条件。地址只作为
分析证据，绝不写入运行配置。

覆盖测试 `tests/config_recipe_coverage_tests.ps1` 会检查：

- INI 的 49 个键都有且只有一条配方；
- 配方不存在已经从 INI 删除的孤立键；
- 每条配方的 `ini_value` 与 INI 完全一致；
- 新增 offset/signature 后如果没有配方，CTest 立即失败。

## 通用静态分析流程

1. 对刚更新的 `hammer.dll`、`navsystem.dll` 和 `resourcecompiler.dll` 计算
   SHA-256，再用同一批文件建立 IDA 数据库。
2. 从 YAML 记录的字符串、RTTI、导入函数或立即数锚点进入，不以旧 RVA 作为入口。
3. 按 `recover` 追踪 xref 和对象链；结构偏移必须来自实际内存操作数。
4. 生成字节特征时，通配重定位、相对调用目标、绝对地址和不稳定栈位移；补充稳定的
   opcode/控制流字节，直到可执行节内只有一个匹配。
5. 按 `accept` 同时验证语义、唯一性、目标所在模块和实时对象约束。旧版同样匹配只能
   作为辅助证据，不能替代新版语义验证。

签名生成后运行：

```powershell
.\build\Release\HammerNavSignatureVerifier.exe `
  .\config\cs2-build.ini `
  '<cs2>\game\bin\win64\navsystem.dll' `
  '<cs2>\game\bin\win64\resourcecompiler.dll'
```

## 各组字段如何找

- `recipes/hammer.yaml`：从 `CToolNavMeshPolyclip` 与
  `CQToolNavMeshPolyclipUI` RTTI 进入，交叉核对 Activate、Deactivate、目标 mesh
  解析器和 UI 构造函数。当前 `0xA5A` 导航编辑标志必须同时满足“进入时写 1、退出时
  写 0、解析 mesh 前测试”三处证据。
- `recipes/navsystem.yaml`：搜索两个完整 ConVar 名称，分别沿注册和使用 xref 找到
  `48 8B 05 disp32` 的实时指针加载。`displacement_offset=3` 与
  `instruction_end_offset=7` 必须由该条指令编码重新计算，不能照抄旧值。
- `recipes/resourcecompiler.yaml`：用 `SaveNavMeshToBuffer:` 诊断字符串与
  `0xFEEDFACE` NAV magic 的 xref 交集确认写入函数，再从函数入口生成唯一特征。
- `recipes/qt.yaml`：在 `QApplication::topLevelWidgets` 或 `QObject::children`
  返回后观察 QList，共同恢复 begin、end 和数据区；用实际 QObject 数量和 Navigation/
  Nav Preview 控件指针验证。
- `recipes/preview.yaml`：先生成已知 129-area 预览，以 UI area count 搜索可写内存；
  随后把 header、area、mesh、polygon 和 connection 当成一个完整指针图恢复。每条
  preview 配方都写出了本字段的独立判据。

## Preview 偏移的最低验收标准

单个“看起来合理”的浮点或指针不算证据。候选布局必须同时满足：

- header 数量等于 UI 数量，area 指针数组完整可读；
- `areaArray[i]` 内的 stored index 对所有区域都等于 `i`；
- polygon index 为 `-1` 或有界非负数，中心和顶点均为有限世界坐标；
- 每个 polygon 只有 3 或 4 个有效顶点索引；
- connection 的目标指针一定回到同一 area 集合，目标边号有界；
- 129-area 小图和另一张大型图使用同一布局均通过。

因此不要只修改一个 Preview 数值后直接发布；必须整组重验。

## 更新顺序

1. 先更新对应 YAML 的 `ini_value`、新版证据与验收说明。
2. 再修改 `cs2-build.ini`。
3. 运行配置覆盖测试、完整 CTest 和实际 DLL 签名验证器。
4. 用 129-area 图与大型图各导出一次，验证官方 NAV 和可选 JSON。
5. 新 hash 应附带已完成与待完成的验证范围；确认成功/失败路径都恢复 ConVar 与导航
   编辑标志后，才能标注实时验证完成。
