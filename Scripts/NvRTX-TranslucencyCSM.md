# NvRTX 5.8 半透明接收方向光阴影

本机 NvRTX-5.8-build 已应用补丁。更换引擎源码时，在 GTA4UE 根目录运行以下 PowerShell 命令。检查失败时先确认引擎版本及补丁是否已经应用。

```powershell
$EngineRoot = Resolve-Path ../NvRTX-5.8-build
$Patch = Resolve-Path Scripts/NvRTX-TranslucencyCSM.patch
git -C $EngineRoot apply --check $Patch
if ($LASTEXITCODE -ne 0) { throw "Check engine revision or existing patch" }
git -C $EngineRoot apply $Patch
if ($LASTEXITCODE -ne 0) { throw "Patch failed" }
& "$EngineRoot/Engine/Build/BatchFiles/Build.bat" UnrealEditor Win64 Development -Module=Renderer -NoHotReloadFromIDE -MaxParallelActions=4
```

此命令仅编译编辑器 Renderer。打包需要用同一份打过补丁的源码重编相应游戏目标。仅复制项目配置无法给原版引擎添加功能。

引擎默认关闭，项目 DefaultEngine.ini 开启 r.Shadow.RayTracedDirectional.TranslucencyCSM。使用光追方向光阴影时额外生成级联阴影贴图，供前向半透明表面采样。额外渲染有成本，作用距离及精度取决于级联设置。不适用于虚拟阴影贴图、移动端或离线路径追踪。

回归时固定时间 14.66596、天气 1、FOV 60 和曝光，分别在硬件 Lumen 和实时路径追踪下切换该变量 0 和 1。位置和旋转按 X Y Z Pitch Yaw 排列。

- 103720 57340 1520 -4 61 检查机柜玻璃、地面和右侧木板上的三角光斑。
- 104450 60400 1530 -10 70 检查围网后的另一台机柜。
- 104800 59200 1460 -6 62 检查近处阴影里的围栏与远处受光墙体。

离线路径追踪作为独立对照。等待地图和光照稳定后再截图。
