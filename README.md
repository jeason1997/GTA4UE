# GTA4UE

GTA IV 自由城的 UE 5.8 阅览项目。用 [RebuildWorld.py](Scripts/Gta4/RebuildWorld.py) 从本机原版游戏档案生成运行时关卡。查看[自由城阅览器](#自由城阅览器)了解预览和自由视角操作。

## 从源码开始

仓库保留 UE 项目配置、运行时插件和导入工具。地图、纹理、生成的 UE 关卡和构建缓存由本地游戏档案及工具生成。干净检出时，默认配置指向的 Jersey 样区关卡还未生成。

Windows 下准备已编译的 UE 5.8 编辑器、Visual Studio C++ 工具链、Windows SDK、GTA IV Complete Edition 和 Python 3.11 或更高版本。实时路径追踪需要支持 DX12、SM6 和硬件光追的显卡，以及带 NRD 的 NvRTX 引擎。仓库使用通用的 5.8 引擎关联，源码版引擎通过路径指定。

在项目根目录打开 PowerShell，关闭正在使用本项目的 UE 编辑器。第一次先安装 Python 依赖，并把下面两个路径换成本机目录。

```powershell
python -m pip install Pillow cryptography
$engine = 'F:/GTA4MAP/NvRTX-5.8-build'
$game = 'D:/SteamLibrary/steamapps/common/Grand Theft Auto IV/GTAIV'
python Scripts/Gta4/RebuildWorld.py --engine "$engine" --game "$game"
```

默认命令编译运行时模块，建立地图索引，转换水面、道路依赖、远景和近景，按区块导入 UE，生成沥青湿度绑定及昼夜天气，最后保存并重开两个关卡。固定地图 `JerseyViewerPilot` 仅放置 Jersey 街道区块。默认地图 `JerseyStreamingPilot` 使用全城流送目录，出生点在游乐园。两者共用 V3 近景资产，不需要复制旧的 Jersey 试验目录。源文件及生成的资产留在本机。

日志在 `Saved/RebuildLogs`，区块进度在 `Saved/Gta4WorldV3/Prepared`。中断后重新执行原命令即可，已验证的区块可以复用。引擎、转换器或游戏输入变更时可能会使整批缓存失效。生成进程使用 NullRHI 并停用可选的 DLSS 和 Streamline 插件。如目录中已有 `HoldBatchImport`，脚本不会覆盖暂停中的世界，请用新的检出目录重建。

```powershell
# 只检查已生成的资产、源清单和 SHA-256 校验值
python Scripts/Gta4/RebuildWorld.py --engine "$engine" --game "$game" --check
# 在另一个空检出中仅构建 Jersey、游乐园及其西侧地面共三个区块，检查时同时传 --sample --check
python Scripts/Gta4/RebuildWorld.py --engine "$engine" --game "$game" --sample
# 在支持实时路径追踪的 NvRTX 环境中重建并执行离屏飞行测试
python Scripts/Gta4/RebuildWorld.py --engine "$engine" --game "$game" --sample --test-rt
# 仅迁移旧版贴花，先备份到 Saved/Gta4WorldV3/BeforeSurfaceDecals
python Scripts/Gta4/RebuildWorld.py --engine "$engine" --game "$game" --migrate
```

旧缓存迁移按区块和原始着色器区分用途。旧网格若已将贴花和普通透明面合并到同一个材质槽，迁移会跳过该槽。全量重建时会将它们拆开。旧版试验用的特殊材质、手工调光及外部 NVIDIA 插件不随重建脚本分发。

可用下面的命令直接指定引擎，避免 Windows 文件关联指向另一套 UE。若引擎内的 DLSS 插件只有源码、缺少二进制模块，可在启动时追加 `-DisablePlugins=DLSS,StreamlineDLSSG,StreamlineCore,StreamlineNGXCommon,StreamlineReflex`。

```powershell
& "$engine/Engine/Binaries/Win64/UnrealEditor.exe" (Resolve-Path GTA4UE.uproject).Path -game
```

### 单独预览原版资源

```powershell
$engine = 'F:/Epic Games/UE_5.8'
$game = 'D:/SteamLibrary/steamapps/common/Grand Theft Auto IV/GTAIV'
$project = (Resolve-Path GTA4UE.uproject).Path
python -m pip install Pillow cryptography
& "$engine/Engine/Build/BatchFiles/Build.bat" UnrealEditor Win64 Development "-Project=$project" -NoHotReload
$env:UE_GTA4_GAME_ROOT = $game
& Scripts/PreviewGta4.ps1 -EngineRoot $engine -GameRoot $game
```

验证通过后，也可生成原版地图的远景概览。

```powershell
& Scripts/PreviewGta4World.ps1 -EngineRoot $engine -GameRoot $game -Stage Overview
```

上面两条预览命令分别生成单模型和全图远景。需要完整的运行时地图时使用前面的重建命令。

### 可选的 AutoPBR

默认导入使用原版底色、可用的原版法线，以及由原版高光贴图估算的粗糙度。AutoPBR 是可选的近景材质匹配。它读取用户自行取得的版本 1 `associations.json`，用原版贴图名、尺寸和 shader 查找对应的粗糙度通道。匹配唯一时，导入器从**本机 GTA IV 的原版贴图**取该通道。没有匹配或匹配有歧义时，继续使用默认换算。

用 `-AutoPbrAssociations` 传入外部关联表的 JSON 文件路径。该参数适用于 `-Stage Detail` 和 `-Stage Both`。例如，以下命令仅在已有远景缓存的目录中转换并导入近景。

```powershell
& Scripts/PreviewGta4World.ps1 -EngineRoot $engine -GameRoot $game -Stage Detail -AutoPbrAssociations 'D:/Assets/AutoPBR/associations.json'
```

普通导入只需要原版 GTA IV。关联表、AutoPBR 贴图包、Unity 项目和 RTX Remix 都留在各自的本地安装或来源中。

## 开发用清单样例

在项目根目录执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/ImportMap.ps1
```

用参数 `-EngineRoot` 指定其他 UE 5.8 安装路径，用 `-Manifest` 指定清单。脚本以隐藏窗口启动 UnrealEditor-Cmd，启用离屏渲染。截图输出到 `Saved/MapPreview/MapPreview.png`，每次运行的日志路径会显示在命令行。着色器缓存和临时目录位于项目目录内。

## 清单格式

`Maps/TestMap.json` 是一份完整示例。版本为 1，坐标类型为 `ue_cm`。位置为 UE 的 X、Y、Z，单位为厘米。旋转数组顺序为 Pitch、Yaw、Roll，单位为度。缩放为三个正数。每个实例有唯一 ID 和已存在 UE 静态网格的资产路径，另可指定线性 RGB 颜色覆盖第一个材质槽。相机由位置和目标位置定义。

生成的关卡为 `/Game/Maps/ImportedMap`。重复导入会替换标记为 `ManifestImport` 的 Actor。当前输入从 UE 静态网格引用开始，源文件转换由上游工具提供。


## GTA IV 原版美术预览

在项目根目录运行以下命令。需要本地 GTA IV Complete Edition、UE 5.8，以及安装了 Pillow 和 cryptography 的 Python。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/PreviewGta4.ps1
```

入口从 Steam 游戏安装目录的 IMG 读取 WDR 和 WTD，解码最高可用 LOD 的静态网格、UV 和基础色贴图。临时 GLB 交给 UE Interchange，UE 保存静态网格、材质实例、贴图和预览关卡。可用 `-GameRoot`、`-Archive`、`-Model` 和 `-Dictionaries` 指定源资源。默认样例取自 `pc/data/maps/manhat/manhat08.img`，模型是 `dinerbit_mh8.wdr`，贴图字典是 `mh8_14.wtd`。

单模型预览关卡为 `/Game/Maps/Gta4AssetPreview`，导入资产在 `/Game/Gta4Source`。离屏截图位于 `Saved/Gta4Source/MapPreview.png`。预览材质用原始基础色贴图和统一粗糙度，当前流程覆盖单个静态 WDR、显式指定的贴图字典以及编辑器展示。

## 自由城阅览器

`Scripts/PreviewGta4World.ps1` 从本机原版安装读取全图。IMG 目录索引包含 WDR、WDD 和 WFT，IDE 提供模型定义、包围球和贴图字典继承，WPL 提供位置、存储四元数和 LOD 索引。库在源坐标中应用 WFT 子部件骨骼和 WPL 摆放，再转换为 UE 厘米坐标。LOD 关系使用候选父组、模型名称与原始包围球交叉验证。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/PreviewGta4World.ps1
```

贴花修正版的生成物位于 `Saved/Gta4WorldV3`，UE 网格、材质和贴图缓存位于 `/Game/Gta4World`。全图和街区截图包括 `WorldOverview.png`、`ManhattanStreet.png`、`EastStreet.png` 和 `JerseyStreet.png`。每块记录已摆放、模型缺失、有贴图和无贴图分段的数量。已转换过地图时，可使用 `-Stage Render` 继续导入剩余区块并执行后台验收。`TraversalAudit.json` 保存三地在 UE 中的装载、LOD 切换和卸载检查结果。阅览器在修正版生成飞行报告后自动使用修正版，准备期间可浏览上一轮已导入的地图。

在 UE 的 Tools 菜单中选择 Open GTA IV World Viewer 会打开临时阅览关卡。阅览器只加载后台已准备完成的 UE 资源，尚未导入的细节区块继续显示概览网格。也可以在干净的 UE 关卡中通过 Python 控制台启动：

```python
import sys
sys.path.insert(0, r"F:/GTA4MAP/GTA4UE/Scripts/Gta4")
import WorldViewer
WorldViewer.start()
```

用编辑器透视视口的飞行控制移动。阅览器按水平距离装载和卸载区块，在近处使用细节网格，远处使用原版 LOD 关系筛选出的低细节网格。WFT 子部件按静态初始姿态呈现。水面的形状来自原版 `water.dat`，材质使用 UE 预览色。当前材质覆盖基础色与植被透明裁切，地表多层混合、法线、镜面和夜间发光仍需适配。

运行 `python Scripts/Gta4/AuditWorld.py --world-root Saved/Gta4WorldV3` 可核对原版摆放、已转换区块、UE 网格包落盘、缺失模型和透明贴图数量。实际渲染以后台截图和流送日志为准。


### 游戏内图形设置

游戏模式默认进入 `JerseyStreamingPilot`。在编辑器里也可通过 **Tools → Open GTA IV Jersey Streaming Pilot** 打开关卡，再点 **Play**。进入游戏后按 **Esc** 打开图形设置。修改会即时预览，点 **应用** 后写入本地 `Saved/Config/Gta4RuntimeGraphics.ini`。直接返回或按 Esc 会恢复上次应用的设置。分辨率和窗口模式可预览 15 秒，超时会还原。首次启动默认使用 1600×900 窗口模式，视野角默认 60°。

高级参数在对应设置下展开，当前渲染模式不适用的参数会隐藏。光栅模式可选择 SSAO 或光追 AO，光追 AO 需要硬件支持。**环境** 页使用原版 `timecyc.dat` 的天气档位，可以调节雾浓度并连续拖动时间滑杆来预览天空和太阳变化。选择 **固定日光** 可恢复样区的固定光照。

### NVIDIA DLSS 超分与帧生成

从 [NVIDIA Developer](https://developer.nvidia.com/rtx/dlss#dlss-in-unreal-engine-5) 下载 **UE 5.8 DLSS Plugin**。将压缩包 `Plugins` 下的 `DLSS`、`StreamlineCore`、`StreamlineDLSSG`、`StreamlineNGXCommon` 和 `StreamlineReflex` 五个目录放到项目的 `Plugins/NVIDIA/`，然后重新打开项目。插件包留在本机。未安装插件时可以继续使用原有渲染模式。

运行样区后，从 **Esc → 渲染** 的 **超分辨率** 下拉框选择手动渲染比例或 DLSS 超分档位。**DLSS 帧生成**单独设置，需要支持的硬件和独立游戏窗口。UE 5.8 的标准实时路径追踪使用空间缩放，该模式下可调手动渲染比例，也可以开启帧生成。点击 **应用** 保存。

### 编辑器视口图形设置

在编辑器的 **Tools → GTA IV Graphics** 选择总体画质，或单独调整渲染模式、阴影、AO、反射、分辨率比例、抗锯齿、可视距离、纹理、特效、全局光照、后处理、Bloom、镜头光晕、动态模糊、景深、体积雾、VSync 和帧率上限。路径追踪还提供采样数和降噪开关。

选择后立即保存到项目的 `Saved/Config/Gta4Graphics.json`。重新打开阅览器时会加载这份文件。菜单会标注当前保存的选项，**Restore Defaults** 会恢复默认值。硬件 Lumen、光追阴影和路径追踪需要在 UE 启动时具备光追支持。当前进程缺少支持时会提示重启并保留选择。编辑器版的分辨率比例作用于视口渲染，窗口尺寸由编辑器管理。


### Jersey 运行时试验关卡

`/Game/Maps/JerseyViewerPilot` 是供 PIE 和运行时图形菜单联调用的本地试验关卡。它由港区试验缓存生成，包含街道出生点和已修复的近景网格。重建命令如下：

```powershell
& Scripts/ImportMap.ps1 -WorldRoot Saved/Gta4JerseyMaterialPilot -WorldView jerseylevel -WorldCachedOnly -WorldRenderMode lumenhardware
```

这条旧命令依赖已有的试验缓存。将 `-WorldView jerseylevel` 改为 `-WorldView jerseystream` 可生成局部流送试验关卡。它与全城重建共用输出路径，会覆盖 `Content/Maps/JerseyStreamingPilot.umap`。运行时关卡使用原始 LOD 关系约束道路区块的交接，并在远离时卸载。

打开 `JerseyStreamingPilot` 后点 **Play**，区块流送器会按玩家位置加载街景。该关卡打开时只放置环境和出生点等启动所需的对象。

### iOS 安装与操作

在 `Builds/GTA4UE-iOS` 取出 `GTA4UE.ipa` 和 `GTA4-Map-v2` 文件夹。用 Sideloadly 签名并安装 IPA，启动一次应用，然后在「文件 → 我的 iPhone → GTA4UE」中复制整个地图文件夹。游戏检测到完整的地图包后会自动进入地图。原地更新时保持同一个 App 标识和地图包版本，才能复用已导入的地图。

横屏浏览时，在画面左半边拖动以平移，右半边拖动以转动视角。按住右下角的「上升」或「下降」改变高度，点右上角的「设置」打开图形菜单。

生成 iOS 包时，先在 macOS 上编译并导出未签名的原生应用 ZIP，内含 `Payload/GTA4UE.app`。接着在 Windows 使用相同版本的编辑器模块运行 iOS Shipping Cook/Stage，启用 `-VersionCookedContent`，将日志写入 `Saved/Logs/StageIOS-Versioned.log`。保留该次构建生成的 Zen Cook 数据和 AutomationTool 的 Pak/IoStore 响应文件，用下列命令拆分容器并覆盖输出目录中的 IPA。

```powershell
[Environment]::SetEnvironmentVariable('UE-ZenDataPath', (Resolve-Path DerivedDataCache/Zen).Path, 'Process')
python Scripts/PackageGta4IOS.py --engine 'F:/Epic Games/UE_5.8/Engine' --native 'Saved/Temp/iOSRemote/NativeMobile.zip'
```

仅更新原生代码且 Cook 数据仍兼容时，可加 `--reuse-containers` 复用已有容器。地图格式发生不兼容变更时，需要同步修改移动端读取的地图包版本和打包脚本的输出版本。
