# CS2 Hammer 导航网格导出工具

Windows 工具，用于自动化 Hammer 的**导航网格编辑**预览工作流，并将生成的网格导出为标准 Source 2 `.nav` 文件。非官方的 JSON 表示可作为可选的诊断/交换格式使用。

本项目接受可编辑的 Source 2 `.vmap` 或 Workshop/地图 `.vpk` 作为输入。对于 VPK 输入，它可以使用 ValveResourceFormat (VRF) 恢复 VMap 及其世界节点资源，然后再启动 Hammer。原始地图和 VPK 永远不会被原地修改。

> [!警告]
> 这是一个逆向工程工具。它会将 DLL 注入 Hammer 的 `cs2.exe` 进程，并使用 `hammer.dll`、`navsystem.dll` 和 `resourcecompiler.dll` 的内部布局。工具优先使用精确验证过的哈希；当配置为 `compatibility_mode=signatures` 时，未知版本只有在所有必要签名均唯一匹配、且运行时布局验证全部通过后才会继续。

本项目与 Valve Corporation 无关，也未获得其认可。

## 状态

当前运行时配置文件存储在 `config\cs2-build.ini` 中，已验证以下模块：

| 模块 | SHA-256 |
| --- | --- |
| `hammer.dll` | `897CF4150CEE6F754AF9301EAFBA7BC0FC599F4AB2EEF9817BC30F0E2FFB80A7` |
| `navsystem.dll` | `147E2A91F995BE24664901B70C714A601A2FF291526EE8AD6E8D0A4E53587D77` |
| `resourcecompiler.dll` | `9848E93F1A9A71E0859D46874531AABEBBA640A60B89DE178EA073DC02E33D16` |

已验证的案例包括一个无种子的 129 区域测试地图、一个 1,086 区域地图，以及对 `ze_ffxii_westersand_v8` Workshop 包的两阶段提取。129 区域的输出由 Source 2 Viewer 独立解析为 NAV 版本 36。

## 系统要求

- Windows 10 或 11，x64
- 安装了 Hammer 的 Counter-Strike 2 Workshop Tools
- PowerShell 7 (`pwsh`)
- 从源代码构建时需要 Visual Studio 2022 C++ 生成工具和 CMake 3.24+
- 首次运行 VPK 时需要互联网访问，或者手动安装 `Source2Viewer-CLI.exe`

**不要**使用 GUI 版 `Source2Viewer.exe` 进行无人值守的 VPK 提取。当缺少 CLI 时，VPK 包装器会查询最新的官方 [ValveResourceFormat 发布](https://github.com/ValveResourceFormat/ValveResourceFormat/releases)，下载 Windows x64 CLI ZIP，在 API 提供时验证 GitHub 的 SHA-256 摘要，并将其安装到仓库根目录的 `s2v-cli` 中。已安装的 CLI 永远不会自动更新。使用 `-SkipSource2ViewerDownload` 要求手动将 CLI 安装在 `tools\bin`、`D:\Source2Viewer-CLI.exe` 或 `PATH` 中。

## 构建

在 Visual Studio 开发者命令提示符中：

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

PowerShell 管道会在以下位置搜索 `HammerNavInjector.exe`、`HammerNavAutomationV16.dll` 和 `HammerNavSignatureVerifier.exe`：

1. `tools\bin`
2. `build\Release`
3. `build`
4. `out\build\Release`
5. `build-ninja`

运行时签名和对象布局**不**编译到这些二进制文件中。默认配置文件为 `config\cs2-build.ini`；传递 `-ConfigPath` 可测试其他配置文件。当前生成流程通过 Hammer 的 Qt 控件触发，不再依赖容易移动的 Hammer vtable 或 `GenerateNavPolyclip` 地址。Hammer 启动前，签名验证器会在不执行模块入口点的情况下映射相关 DLL，并要求所有配置签名唯一匹配；注入后的 DLL 会在访问内部地址前再次验证。有关 CS2 更新后的 IDA 恢复和验证流程，请参阅 [config/README.md](config/README.md)。

## 快速开始

首先关闭所有正在运行的 CS2 和 Hammer 进程。包装器在有其他 `cs2.exe` 运行时故意拒绝附加。

对于 VMap：

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File .\tools\Invoke-HammerNavPipeline.ps1 `
  -VMapPath "E:\maps\example_d.vmap" `
  -AllowInjection
```

对于 VPK：

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File .\tools\Invoke-VpkHammerNavPipeline.ps1 `
  -VpkPath "D:\workshop\example_dir.vpk" `
  -ExtractionDirectory "E:\decompiled-example" `
  -OutputDirectory "E:\nav-output" `
  -AllowInjection
```

您也可以将 `.vmap` 或 `.vpk` 拖放到 `tools\Run-HammerNavPipeline.cmd` 上（构建项目并安装可选的 VRF CLI 依赖项后）。

使用 `-PlanOnly` 可仅检查所有路径、依赖项检测、运行时配置文件和模块哈希，而不写入、启动 Hammer 或注入。使用 `-ExtractOnly`（在 VPK 包装器中）可在 VMap 恢复后停止。当还需要可选的修复 JSON 表示时，在两个管道中添加 `-ExportJson`。

## VPK 工作流

VPK 包装器：

1. 列出外层存档而不提取。
2. 选择直接的 VMap 或最大的匹配非天空盒嵌套 VPK。
3. 通过临时文件提取嵌套 VPK，与无关的 `gameinfo.gi` 文件隔离。
4. 加载 CS2 实际的 `game\csgo\gameinfo.gi`，并使用多个工作线程反编译所选地图。
5. 将 VRF 的扁平输出标准化为 Hammer 预期的 `maps/<map>/worldnodes` 和 `maps/<map>/_vrf/physics_surfaces` 布局。
6. 将标准化后的 VMap 交给 Hammer 管道。

当一个存档包含多个候选时，传递 `-MapPattern "ze_example*"`。`-FullVpkDecompile` 将处理整个选定包，可能会消耗更多时间和磁盘空间。

## 输出

默认输出目录位于输入 VMap 旁边的 `nav-output`。重要文件包括：

- `<map>.nav`：由游戏版本 36 序列化器写入的官方 Source 2 NAV
- `<map>.nav.summary.json`：运行元数据、二进制哈希和 NAV 头部验证
- `<map>.generation.log`、`<map>.status.log`、`<map>.export.log`：诊断日志

本机导出器将 Hammer 生成的 `CNavMesh` 传递给 `resourcecompiler.dll` 中的序列化器，因此主要输出保留引擎当前的 NAV 布局，而不是重新实现它。包装器在报告成功之前会验证 `0xFEEDFACE` 头部和支持的版本范围。

使用 `-ExportJson` 时，还会生成两个额外文件：

- `<map>.nav-preview.raw.json`：直接进程中预览提取
- `<map>.nav.json`：为自定义使用者修复的几何邻接信息

每个 JSON 区域包含其 ID、多边形索引、标志、中心点、顶点和连接。修复阶段会重建反向/几何邻接，并检查无效目标、非有限坐标、孤立区域和连通分量。此 JSON 是**非官方**的，原版 CS2 不会直接加载它，也不保留官方 `.nav` 的每个功能。

当没有可行走的种子时，自动化会临时禁用岛屿移除，以便所有可行走岛屿保留在预览中。使用者应根据生成点可达性、区域或地图特定边界来过滤组件。

## 项目结构

```text
src/        本机注入器、Hammer 自动化 DLL、官方写入器桥接和 JSON 提取器
tests/      合成内存布局、JSON 导出和运行时配置文件测试
tools/      端到端 PowerShell 和拖放入口点
tools/bin/  本地/发布二进制文件以及可选的 VRF CLI（不提交）
config/     运行时地址、布局、哈希和更新说明
s2v-cli/    自动下载的 VRF CLI 安装（不提交）
```

## 故障排除

- **二进制哈希不匹配：** `signatures` 模式会给出警告并继续，但签名必须唯一匹配，布局验证仍会失败关闭。签名缺失/多重匹配、Preview 布局变化或 NAV 校验失败时必须更新配置；不要用 `-AllowUnverifiedBuild` 绕过这些失败。
- **存在 `cs2.exe`：** 关闭 CS2/Hammer 后重试；该工具不会选择任意现有进程。
- **Workshop 包中没有 VMap：** 当存在多个嵌套地图包时，提供 `-MapPattern` 并检查 `source2viewer-cli.log`。
- **缺少材质警告：** 即使几何恢复成功，旧版/自定义材质引用也可能缺失。在信任结果之前，请检查 Hammer 渲染和碰撞。
- **防病毒警告：** 远程线程 DLL 加载属于注入行为，可能被标记。请从源代码构建并在使用前查看 `src/injector.cpp`。

## 第三方软件

基于 [Source 2 Viewer](https://s2v.app)（[ValveResourceFormat](https://github.com/ValveResourceFormat/ValveResourceFormat)）。

ValveResourceFormat 根据 MIT 许可证单独下载，不属于本仓库源代码的一部分。其声明保存在 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) 中，并复制到自动 CLI 安装中。Counter-Strike、Source 2 和 Hammer 是 Valve 的商标。

## 许可证

本仓库尚未授予许可证。在所有者选择许可证之前，适用默认版权限制。
