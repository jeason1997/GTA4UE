#include "Gta4GameViewport.h"
#include "Gta4Environment.h"
#include "Gta4NvidiaGraphics.h"
#include "EngineUtils.h"

#include "CanvasItem.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "InputKeyEventArgs.h"
#include "RenderUtils.h"
#include "Widgets/SCompoundWidget.h"
#include "Styling/CoreStyle.h"
#include "GameFramework/GameUserSettings.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Misc/ConfigCacheIni.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#endif
#include "Modules/ModuleManager.h"
#include "RHI.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SSafeZone.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, Gta4RuntimeViewer)

namespace
{
struct FOption
{
    const TCHAR* Key;
    const TCHAR* Label;
    TArray<int32> Values;
    int32 Default;
    TArray<FString> Labels;
    int32 Maximum = 0;
    const TCHAR* Unit = TEXT("");
    int32 Divisor = 1;

    bool Accepts(int32 Value) const
    {
        return Maximum > 0 ? Value >= Values[0] && Value <= Maximum : Values.Contains(Value);
    }
};

constexpr int32 RealtimePathTracingMode = 4;

const TArray<FOption> Options = {
    {TEXT("Mode"), TEXT("渲染"), {0, 1, 2, 3, RealtimePathTracingMode}, 1, {TEXT("光栅化"), TEXT("软件 Lumen"), TEXT("硬件 Lumen"), TEXT("路径追踪"), TEXT("实时路径追踪")}},
    {TEXT("Shadows"), TEXT("阴影"), {0, 1, 2}, 1, {TEXT("关闭"), TEXT("光栅化"), TEXT("光线追踪")}},
    {TEXT("Window"), TEXT("窗口模式"), {0, 1, 2}, 2, {TEXT("全屏"), TEXT("无边框"), TEXT("窗口化")}},
    {TEXT("Resolution"), TEXT("分辨率"), {720, 900, 1080, 1440, 2160}, 900, {TEXT("1280 x 720"), TEXT("1600 x 900"), TEXT("1920 x 1080"), TEXT("2560 x 1440"), TEXT("3840 x 2160")}},
    {TEXT("Scale"), TEXT("渲染比例 (%)"), {50, 67, 75, 85, 100}, 100},
    {TEXT("VSync"), TEXT("垂直同步"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("FPS"), TEXT("帧率上限"), {0, 30, 60, 90, 120, 144, 165, 240}, 0, {TEXT("不限")}},
    {TEXT("AA"), TEXT("抗锯齿"), {0, 1, 2, 4}, 4, {TEXT("关闭"), TEXT("FXAA"), TEXT("TAA"), TEXT("TSR")}},
    {TEXT("ViewDistance"), TEXT("视距"), {0, 1, 2, 3, 4}, 2},
    {TEXT("ShadowQuality"), TEXT("阴影质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("TextureQuality"), TEXT("纹理质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("EffectsQuality"), TEXT("特效质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("GIQuality"), TEXT("全局光照质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("ReflectionQuality"), TEXT("反射质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("PostQuality"), TEXT("后处理质量"), {0, 1, 2, 3, 4}, 2},
    {TEXT("AO"), TEXT("环境光遮蔽"), {0, 1, 2, 3}, 1, {TEXT("关闭"), TEXT("自动（Lumen 短程 / 光栅 SSAO）"), TEXT("光追 AO（RTAO）"), TEXT("SSAO")}},
    {TEXT("Reflections"), TEXT("反射"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("Bloom"), TEXT("泛光质量"), {0, 1, 3, 5}, 3, {TEXT("关闭"), TEXT("低"), TEXT("中"), TEXT("高")}},
    {TEXT("LensFlare"), TEXT("镜头光晕"), {0, 1, 2, 3}, 0, {TEXT("关闭"), TEXT("低"), TEXT("中"), TEXT("高")}},
    {TEXT("MotionBlur"), TEXT("动态模糊"), {0, 1, 2, 3, 4}, 0, {TEXT("关闭"), TEXT("低"), TEXT("中"), TEXT("高"), TEXT("最高")}},
    {TEXT("DOF"), TEXT("景深"), {0, 1, 2, 3, 4}, 2, {TEXT("关闭"), TEXT("低"), TEXT("中"), TEXT("高"), TEXT("最高")}},
    {TEXT("Fog"), TEXT("体积雾"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("Samples"), TEXT("路径追踪采样数"), {32, 96, 256, 512, 1024}, 96},
    {TEXT("Denoise"), TEXT("路径追踪降噪"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("Weather"), TEXT("天气"), {0, 1, 2, 3, 4, 5, 6, 7, 8}, 0,
        {TEXT("固定日光"), TEXT("大晴"), TEXT("晴"), TEXT("晴间有风"),
         TEXT("阴天"), TEXT("雨"), TEXT("小雨"), TEXT("雾"), TEXT("雷暴")}},
    {TEXT("Hour"), TEXT("时间"), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23}, 12},
    {TEXT("DLSS"), TEXT("超分辨率"), {0, 7, 5, 6, 1, 2, 3, 4}, 0,
        {TEXT("关闭"), TEXT("DLSS 自动"), TEXT("DLAA"), TEXT("DLSS 超高画质"), TEXT("DLSS 画质"), TEXT("DLSS 平衡"), TEXT("DLSS 性能"), TEXT("DLSS 超级性能")}},
    {TEXT("DLSSFrames"), TEXT("DLSS 帧生成"), {0, 6, 7, 1, 2, 3, 4, 5}, 0,
        {TEXT("关闭"), TEXT("自动"), TEXT("动态"), TEXT("2x"), TEXT("3x"), TEXT("4x"), TEXT("5x"), TEXT("6x")}},
    {TEXT("ShowFPS"), TEXT("显示渲染帧率"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("SSAOIntensity"), TEXT("SSAO 强度"), {0}, 100, {}, 100, TEXT("%"), 1},
    {TEXT("SSAORadius"), TEXT("SSAO 半径"), {1}, 150, {}, 1000, TEXT(" cm"), 1},
    {TEXT("SSAOPower"), TEXT("SSAO 幂指数"), {1}, 300, {}, 800, TEXT(""), 100},
    {TEXT("SSAOBias"), TEXT("SSAO 深度偏差"), {0}, 3, {}, 20, TEXT(""), 1},
    {TEXT("SSAOQuality"), TEXT("SSAO 采样质量"), {0}, 50, {}, 100, TEXT("%"), 1},
    {TEXT("SSAOFadeDistance"), TEXT("SSAO 淡出距离"), {1}, 80, {}, 500, TEXT(" m"), 1},
    {TEXT("SSAOFadeRadius"), TEXT("SSAO 淡出范围"), {1}, 50, {}, 500, TEXT(" m"), 1},
    {TEXT("SSAOMipBlend"), TEXT("SSAO Mip 混合"), {0}, 60, {}, 100, TEXT("%"), 1},
    {TEXT("SSAOMipScale"), TEXT("SSAO Mip 缩放"), {1}, 170, {}, 400, TEXT(""), 100},
    {TEXT("SSAOMipThreshold"), TEXT("SSAO Mip 阈值"), {0}, 10, {}, 1000, TEXT(""), 1000},
    {TEXT("RTAOIntensity"), TEXT("RTAO 强度"), {0}, 100, {}, 100, TEXT("%"), 1},
    {TEXT("RTAORadius"), TEXT("RTAO 半径"), {1}, 200, {}, 1000, TEXT(" cm"), 1},
    {TEXT("RTAOSamples"), TEXT("RTAO 每像素采样"), {1}, 2, {}, 16, TEXT(""), 1},
    {TEXT("LumenSceneLighting"), TEXT("Lumen 场景光照精度"), {25}, 200, {}, 400, TEXT(""), 100},
    {TEXT("LumenSceneDetail"), TEXT("Lumen 场景细节"), {25}, 100, {}, 400, TEXT(""), 100},
    {TEXT("LumenSceneRange"), TEXT("Lumen 场景距离"), {10}, 200, {}, 800, TEXT(" m"), 1},
    {TEXT("LumenGather"), TEXT("Lumen 间接光采样质量"), {25}, 200, {}, 400, TEXT(""), 100},
    {TEXT("LumenReflection"), TEXT("Lumen 反射精度"), {25}, 200, {}, 400, TEXT(""), 100},
    {TEXT("LumenTraceRange"), TEXT("Lumen 最大追踪距离"), {10}, 200, {}, 800, TEXT(" m"), 1},
    {TEXT("LumenRoughness"), TEXT("Lumen 反射粗糙度上限"), {0}, 40, {}, 100, TEXT("%"), 1},
    {TEXT("PathBounces"), TEXT("路径追踪反弹次数"), {1}, 32, {}, 64, TEXT(""), 1},
    {TEXT("BloomAmount"), TEXT("泛光强度"), {0}, 25, {}, 200, TEXT("%"), 1},
    {TEXT("FlareAmount"), TEXT("镜头光晕强度"), {0}, 100, {}, 400, TEXT("%"), 1},
    {TEXT("BlurAmount"), TEXT("动态模糊强度"), {0}, 50, {}, 100, TEXT("%"), 1},
    {TEXT("FocusDistance"), TEXT("景深焦点距离"), {0}, 0, {}, 10000, TEXT(" cm"), 1},
    {TEXT("FocusAperture"), TEXT("景深光圈 f 值"), {14}, 40, {}, 220, TEXT(""), 10},
    {TEXT("SSAOWorld"), TEXT("SSAO 半径单位"), {0, 1}, 1, {TEXT("屏幕空间"), TEXT("世界空间")}},
    {TEXT("RTAODenoise"), TEXT("RTAO 降噪"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("RTAOTwoSided"), TEXT("RTAO 双面几何"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("RTAOMaterials"), TEXT("RTAO 材质遮罩"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("LumenGIScreen"), TEXT("Lumen 间接光屏幕追踪"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("LumenRefScreen"), TEXT("Lumen 反射屏幕追踪"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("PathAtmosphere"), TEXT("路径追踪参考大气"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("SSAOMethod"), TEXT("屏幕空间算法"), {0, 1}, 0, {TEXT("标准 SSAO"), TEXT("GTAO")}},
    {TEXT("SSAOTemporal"), TEXT("GTAO 时间混合权重"), {1}, 10, {}, 100, TEXT("%")},
    {TEXT("LumenHitLighting"), TEXT("Lumen 命中光照"), {0, 1, 2, 3}, 0,
        {TEXT("项目默认"), TEXT("表面缓存"), TEXT("仅反射"), TEXT("全局光照和反射")}},
    {TEXT("LumenReflectionBounces"), TEXT("Lumen 反射反弹次数"), {1}, 1, {}, 8},
    {TEXT("LumenRefractionBounces"), TEXT("Lumen 反射中的折射次数"), {0}, 0, {}, 8},
    {TEXT("PathMaxIntensity"), TEXT("路径追踪光路强度上限"), {1}, 24, {}, 100},
    {TEXT("SSRIntensity"), TEXT("屏幕反射强度"), {0}, 100, {}, 100, TEXT("%"), 1},
    {TEXT("SSRQuality"), TEXT("屏幕反射精度"), {0}, 50, {}, 100, TEXT("%"), 1},
    {TEXT("SSRRoughness"), TEXT("屏幕反射粗糙度上限"), {1}, 60, {}, 100, TEXT("%"), 1},
    {TEXT("ExposureBias"), TEXT("曝光补偿"), {-40}, 0, {}, 40, TEXT(" EV"), 10},
    {TEXT("FlareThreshold"), TEXT("镜头光晕阈值"), {1}, 80, {}, 320, TEXT(""), 10},
    {TEXT("FlareSize"), TEXT("镜头光晕大小"), {0}, 30, {}, 320, TEXT(""), 10},
    {TEXT("BlurMax"), TEXT("最大模糊范围"), {0}, 5, {}, 100, TEXT("%"), 1},
    {TEXT("BlurFPS"), TEXT("动态模糊目标帧率"), {0}, 30, {}, 120, TEXT(" FPS"), 1},
    {TEXT("SunAngle"), TEXT("太阳角直径"), {0}, 54, {}, 500, TEXT("°"), 100},
    {TEXT("ShadowBias"), TEXT("阴影常量偏差"), {0}, 50, {}, 100, TEXT(""), 100},
    {TEXT("ShadowSlopeBias"), TEXT("阴影斜率偏差"), {0}, 50, {}, 100, TEXT(""), 100},
    {TEXT("FogGridPixels"), TEXT("体积雾横向采样间隔（0 自动）"), {0}, 0, {}, 32, TEXT(" px"), 1},
    {TEXT("FogSlices"), TEXT("体积雾深度切片数（0 自动）"), {0}, 0, {}, 256, TEXT(""), 1},
    {TEXT("PathEmissive"), TEXT("路径追踪自发光照明"), {0, 1}, 1, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("PathDOF"), TEXT("路径追踪参考景深"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("WeatherFogDensity"), TEXT("雾浓度"), {0}, 100, {}, 400, TEXT("%")},
    {TEXT("FOV"), TEXT("视野角（FOV）"), {30}, 60, {}, 120, TEXT("°")},
    {TEXT("DLSSRayReconstruction"), TEXT("DLSS 光线重构"), {0, 1}, 0, {TEXT("关闭"), TEXT("开启")}},
    {TEXT("ExposureMode"), TEXT("曝光模式"), {0, 1, 2}, 0, {TEXT("手动"), TEXT("自动（基础）"), TEXT("自动（直方图）")}},
    {TEXT("ExposureMin"), TEXT("最低曝光值"), {-100}, -40, {}, 199, TEXT(" EV100"), 10},
    {TEXT("ExposureMax"), TEXT("最高曝光值"), {-99}, 80, {}, 200, TEXT(" EV100"), 10},
    {TEXT("ExposureUp"), TEXT("暗处到亮处适应速度"), {1}, 30, {}, 200, TEXT(" EV/s"), 10},
    {TEXT("ExposureDown"), TEXT("亮处到暗处适应速度"), {1}, 10, {}, 200, TEXT(" EV/s"), 10},
    {TEXT("HistogramLow"), TEXT("直方图低百分位"), {1}, 10, {}, 98, TEXT("%"), 1},
    {TEXT("HistogramHigh"), TEXT("直方图高百分位"), {2}, 90, {}, 99, TEXT("%"), 1},
};

constexpr const TCHAR* Section = TEXT("GTAIV.Graphics");

FString GraphicsSettingsFilename()
{
#if WITH_DEV_AUTOMATION_TESTS
    FString IsolatedSettings;
    if (FParse::Value(FCommandLine::Get(), TEXT("Gta4GraphicsTestIni="), IsolatedSettings) &&
        IsolatedSettings.EndsWith(TEXT("Gta4GraphicsTest.ini")))
    {
        return IsolatedSettings;
    }
#endif
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"), TEXT("Gta4RuntimeGraphics.ini"));
}

void SetCVar(const TCHAR* Name, int32 Value)
{
    if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
    {
        Variable->Set(Value, ECVF_SetByGameOverride);
    }
}

FText RealtimePathTracingUnavailable()
{
    if (!IConsoleManager::Get().FindConsoleVariable(TEXT("r.SampledLighting.Indirect.Mode")))
    {
        return FText::FromString(TEXT("实时路径追踪需要 NvRTX 引擎"));
    }
    if (!GRHISupportsRayTracing || !IsRayTracingEnabled() || GMaxRHIShaderPlatform != SP_PCD3D_SM6)
    {
        return FText::FromString(TEXT("实时路径追踪需要 DX12、SM6 和硬件光追"));
    }
    if (!FModuleManager::Get().IsModuleLoaded(TEXT("NRD")))
    {
        return FText::FromString(TEXT("实时路径追踪需要 NVIDIA NRD 降噪插件"));
    }
    return FText::GetEmpty();
}

void SetFogGridOverride(const TCHAR* Name, int32 Value, int32 Minimum)
{
    if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
    {
        if (Value == 0)
        {
            Variable->Unset(ECVF_SetByGameOverride);
        }
        else
        {
            Variable->Set(FMath::Max(Value, Minimum), ECVF_SetByGameOverride);
        }
    }
}
}

class FGta4GraphicsState
{
public:
    TMap<FString, int32> Draft;
    FText Status;
    float DraftHour = 12.f;

    void Load()
    {
        FConfigFile LocalSettings;
        LocalSettings.Read(GraphicsSettingsFilename());
        for (const FOption& Option : Options)
        {
            int32 Value = Option.Default;
            LocalSettings.GetInt(Section, Option.Key, Value);
            Draft.Add(Option.Key, Option.Accepts(Value) ? Value : Option.Default);
        }
#if PLATFORM_IOS
        Draft.FindChecked(TEXT("Mode")) = 0;
#endif
        DraftHour = Get(TEXT("Hour"));
        SavedResolution = Get(TEXT("Resolution"));
        SavedWindowMode = Get(TEXT("Window"));
        bPreviewChanges = false;
        ValidateExposureRanges(FStringView());
        float SavedHour = DraftHour;
        if (LocalSettings.GetFloat(Section, TEXT("TimeOfDay"), SavedHour) && FMath::IsFinite(SavedHour))
        {
            DraftHour = FMath::Clamp(SavedHour, 0.f, 23.999998f);
        }
        Status = FText::GetEmpty();
    }

    void Reset()
    {
        for (const FOption& Option : Options)
        {
            Draft.Add(Option.Key, Option.Default);
        }
#if PLATFORM_IOS
        Draft.FindChecked(TEXT("Mode")) = 0;
#endif
        DraftHour = Get(TEXT("Hour"));
    }

    void ValidateExposureRanges(FStringView Changed)
    {
        const auto Order = [this, Changed](const TCHAR* Low, const TCHAR* High)
        {
            if (Get(Low) >= Get(High))
            {
                if (Changed == High)
                {
                    Draft[Low] = Get(High) - 1;
                }
                else
                {
                    Draft[High] = Get(Low) + 1;
                }
            }
        };
        Order(TEXT("ExposureMin"), TEXT("ExposureMax"));
        Order(TEXT("HistogramLow"), TEXT("HistogramHigh"));
    }

    int32 Get(const TCHAR* Key) const { return Draft.FindChecked(Key); }

    void RestoreEnvironment(UGta4GameViewport& Viewport) const
    {
        Viewport.SetEnvironment(AppliedWeather, AppliedHour, AppliedFogScale);
    }

    bool IsPreviewingVideo() const { return VideoDeadline > 0; }

    FIntPoint RequestedResolution() const
    {
        const int32 Height = Get(TEXT("Resolution"));
        return FIntPoint(FMath::RoundToInt(Height * (16.0 / 9.0)), Height);
    }

    bool PreviewDisplay(UGta4GameViewport& Viewport)
    {
        UGameUserSettings* Settings = GEngine->GetGameUserSettings();
        const bool bCanPreview = Settings && Viewport.GetWorld() &&
            Viewport.GetWorld()->WorldType != EWorldType::PIE;
        const EWindowMode::Type Mode = static_cast<EWindowMode::Type>(Get(TEXT("Window")));
        if (bCanPreview && (RequestedResolution() != Settings->GetScreenResolution() ||
            Mode != Settings->GetFullscreenMode()))
        {
            PreviousResolution = Settings->GetScreenResolution();
            PreviousWindowMode = Settings->GetFullscreenMode();
            Settings->SetScreenResolution(RequestedResolution());
            Settings->SetFullscreenMode(Mode);
            Settings->ApplyResolutionSettings(false);
            VideoDeadline = FPlatformTime::Seconds() + 15.0;
            return true;
        }
        return false;
    }

    void RequestApply(UGta4GameViewport& Viewport)
    {
        if (IsPreviewingVideo())
        {
            EndVideoPreview(Viewport, true);
        }
        else if ((SavedResolution == Get(TEXT("Resolution")) && SavedWindowMode == Get(TEXT("Window"))) ||
            !PreviewDisplay(Viewport))
        {
            Apply(Viewport, true);
        }
    }

    void MarkPreview()
    {
        bPreviewChanges = true;
        Status = FText::FromString(TEXT("正在预览，应用后保存"));
    }

    void PreviewSettings(UGta4GameViewport& Viewport, bool bDisplay)
    {
        MarkPreview();
        Apply(Viewport, false);
        if (bDisplay)
        {
            PreviewDisplay(Viewport);
        }
    }

    void DiscardPreview(UGta4GameViewport& Viewport)
    {
        EndVideoPreview(Viewport, false);
        if (bPreviewChanges)
        {
            Load();
            Apply(Viewport, false);
        }
    }

    void EndVideoPreview(UGta4GameViewport& Viewport, bool bKeep)
    {
        if (!IsPreviewingVideo())
        {
            return;
        }
        VideoDeadline = 0;
        if (bKeep)
        {
            Apply(Viewport, true, true);
            return;
        }

        if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
        {
            Settings->SetScreenResolution(PreviousResolution);
            Settings->SetFullscreenMode(PreviousWindowMode);
            Settings->ApplyResolutionSettings(false);
        }
        Draft[TEXT("Resolution")] = SavedResolution;
        Draft[TEXT("Window")] = SavedWindowMode;
        Status = FText::FromString(TEXT("已恢复原来的显示设置。"));
    }

    void UpdateVideoPreview(UGta4GameViewport& Viewport, double Now)
    {
        if (IsPreviewingVideo() && Now >= VideoDeadline)
        {
            EndVideoPreview(Viewport, false);
        }
    }

    FText CurrentStatus() const
    {
        if (IsPreviewingVideo())
        {
            return FText::Format(NSLOCTEXT("GTA4Graphics", "VideoCountdown",
                "保留新的显示设置？{0} 秒后自动还原。"),
                FMath::Max(0, FMath::CeilToInt(VideoDeadline - FPlatformTime::Seconds())));
        }
        return Status;
    }

    void ApplyRealtimeEditorBudget(bool bEnabled, float RenderScale = 75.f)
    {
        const FName Tag(TEXT("Gta4RealtimeEditorBudget"));
        const auto Override = [bEnabled, Tag](const TCHAR* Name, float Value)
        {
            if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
            {
                if (bEnabled)
                {
                    Variable->Set(Value, { ECVF_SetByGameOverride, Tag });
                }
                else
                {
                    Variable->Unset(ECVF_SetByGameOverride, Tag);
                }
            }
        };
        Override(TEXT("r.Editor.Viewport.OverridePIEScreenPercentage"), 0);
        Override(TEXT("r.ScreenPercentage"), RenderScale);
        Override(TEXT("r.Streaming.PoolSize"), 1000);
        Override(TEXT("r.RayTracing.NumAlwaysResidentLODs"), 0);
    }

    void ApplyNvidia(UGta4GameViewport& Viewport)
    {
        UWorld* World = Viewport.GetWorld();
        if (!World || !World->HasBegunPlay())
        {
            return;
        }
        const bool bPathTracing = Viewport.GetEngineShowFlags()->PathTracing;
        const bool bStandalone = World->WorldType != EWorldType::PIE;
        const int32 Mode = Get(TEXT("Mode"));
        const bool bUseEditorBudget = !bStandalone && Mode == RealtimePathTracingMode &&
            RealtimePathTracingUnavailable().IsEmpty();
        const int32 Dlss = Get(TEXT("DLSS"));
        const int32 Frames = Get(TEXT("DLSSFrames"));
        // UE's stock Path Tracer switches the final view to spatial upscaling on the render thread.
        const int32 RequestedDlss = bPathTracing ? 0 : Dlss;
        const bool bVSyncCompatible = Get(TEXT("VSync")) == 0 || Gta4NvidiaGraphics::SupportsFrameGenerationVSync();
        const int32 RequestedFrames = bStandalone && bVSyncCompatible ? Frames : 0;

        FVector2D ViewportSize;
        Viewport.GetViewportSize(ViewportSize);
        const FIntPoint Output = ViewportSize.X > 0 && ViewportSize.Y > 0
            ? FIntPoint(FMath::RoundToInt(ViewportSize.X), FMath::RoundToInt(ViewportSize.Y))
            : RequestedResolution();
        float Scale = Get(TEXT("Scale"));
        const bool bSuperResolutionApplied = Gta4NvidiaGraphics::SetSuperResolution(RequestedDlss, Output, Scale);
        const bool bDlssActive = RequestedDlss != 0 && bSuperResolutionApplied;
        bManagedScreenPercentage |= bDlssActive;
        if (bManagedScreenPercentage && !bUseEditorBudget)
        {
            if (IConsoleVariable* ScreenPercentage = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage")))
            {
                ScreenPercentage->Set(Scale, ECVF_SetByGameOverride);
            }
        }
        ApplyRealtimeEditorBudget(bUseEditorBudget, bDlssActive ? Scale : FMath::Min(Scale, 75.f));
        SetCVar(TEXT("r.AntiAliasingMethod"), bDlssActive ? 2 : Get(TEXT("AA")));
        const bool bRayReconstruction = Get(TEXT("DLSSRayReconstruction")) &&
            (Mode == 2 || (Mode == RealtimePathTracingMode && RealtimePathTracingUnavailable().IsEmpty())) &&
            GRHISupportsRayTracing && IsRayTracingEnabled() && bDlssActive;
        const bool bRayReconstructionApplied = Gta4NvidiaGraphics::SetRayReconstruction(bRayReconstruction);
        const bool bFramesApplied = Gta4NvidiaGraphics::SetFrameGeneration(RequestedFrames);
        if (Frames && !bStandalone)
        {
            Status = FText::FromString(TEXT("DLSS 帧生成请在独立游戏窗口中使用。"));
        }
        else if (Frames && !bVSyncCompatible)
        {
            Status = FText::FromString(TEXT("当前配置下，请先关闭垂直同步再开启 DLSS 帧生成。"));
        }
        else if (!bSuperResolutionApplied || !bFramesApplied)
        {
            Status = FText::FromString(!bFramesApplied ? Gta4NvidiaGraphics::FrameGenerationUnavailableReason()
                : TEXT("当前配置不支持所选的 DLSS 超分档位。"));
        }
        else if (!bRayReconstructionApplied)
        {
            Status = FText::FromString(TEXT("当前配置无法切换 DLSS 光线重构。"));
        }
        UE_LOG(LogTemp, Display, TEXT("GTA4 NVIDIA: SR requested=%d applied=%d scale=%.2f FG requested=%d applied=%d RR requested=%d applied=%d"),
            Dlss, bDlssActive ? RequestedDlss : 0, Scale, Frames, bFramesApplied ? RequestedFrames : 0,
            Get(TEXT("DLSSRayReconstruction")), bRayReconstruction && bRayReconstructionApplied);
    }

    void ApplyWorldSettings(UWorld* World, bool bRayTracedAO) const
    {
        if (!World)
        {
            return;
        }
        if (APlayerController* Player = World->GetFirstPlayerController(); Player && Player->PlayerCameraManager)
        {
            Player->PlayerCameraManager->SetFOV(Get(TEXT("FOV")));
        }
        for (TActorIterator<APostProcessVolume> It(World); It; ++It)
        {
            if (!It->bUnbound)
            {
                continue;
            }
            FPostProcessSettings& Post = It->Settings;
            Post.bOverride_RayTracingAO = true;
            Post.RayTracingAO = bRayTracedAO;
            Post.bOverride_AmbientOcclusionIntensity = true;
            Post.AmbientOcclusionIntensity = Get(TEXT("SSAOIntensity")) / 100.f;
            Post.bOverride_AmbientOcclusionRadiusInWS = true;
            Post.AmbientOcclusionRadiusInWS = Get(TEXT("SSAOWorld")) != 0;
            Post.bOverride_AmbientOcclusionRadius = true;
            Post.AmbientOcclusionRadius = Get(TEXT("SSAORadius"));
            Post.bOverride_AmbientOcclusionPower = true;
            Post.AmbientOcclusionPower = Get(TEXT("SSAOPower")) / 100.f;
            Post.bOverride_AmbientOcclusionBias = true;
            Post.AmbientOcclusionBias = Get(TEXT("SSAOBias"));
            Post.bOverride_AmbientOcclusionQuality = true;
            Post.AmbientOcclusionQuality = Get(TEXT("SSAOQuality"));
            Post.bOverride_AmbientOcclusionFadeDistance = true;
            Post.AmbientOcclusionFadeDistance = Get(TEXT("SSAOFadeDistance")) * 100.f;
            Post.bOverride_AmbientOcclusionFadeRadius = true;
            Post.AmbientOcclusionFadeRadius = Get(TEXT("SSAOFadeRadius")) * 100.f;
            Post.bOverride_AmbientOcclusionMipBlend = true;
            Post.AmbientOcclusionMipBlend = Get(TEXT("SSAOMipBlend")) / 100.f;
            Post.bOverride_AmbientOcclusionMipScale = true;
            Post.AmbientOcclusionMipScale = Get(TEXT("SSAOMipScale")) / 100.f;
            Post.bOverride_AmbientOcclusionMipThreshold = true;
            Post.AmbientOcclusionMipThreshold = Get(TEXT("SSAOMipThreshold")) / 1000.f;
            Post.bOverride_RayTracingAOIntensity = true;
            Post.RayTracingAOIntensity = Get(TEXT("RTAOIntensity")) / 100.f;
            Post.bOverride_RayTracingAORadius = true;
            Post.RayTracingAORadius = Get(TEXT("RTAORadius"));
            Post.bOverride_RayTracingAOSamplesPerPixel = true;
            Post.RayTracingAOSamplesPerPixel = Get(TEXT("RTAOSamples"));
            Post.bOverride_LumenSceneLightingQuality = true;
            Post.LumenSceneLightingQuality = Get(TEXT("LumenSceneLighting")) / 100.f;
            Post.bOverride_LumenSceneDetail = true;
            Post.LumenSceneDetail = Get(TEXT("LumenSceneDetail")) / 100.f;
            Post.bOverride_LumenSceneViewDistance = true;
            Post.LumenSceneViewDistance = Get(TEXT("LumenSceneRange")) * 100.f;
            Post.bOverride_LumenFinalGatherQuality = true;
            Post.LumenFinalGatherQuality = Get(TEXT("LumenGather")) / 100.f;
            Post.bOverride_LumenReflectionQuality = true;
            Post.LumenReflectionQuality = Get(TEXT("LumenReflection")) / 100.f;
            Post.bOverride_LumenMaxTraceDistance = true;
            Post.LumenMaxTraceDistance = Get(TEXT("LumenTraceRange")) * 100.f;
            Post.bOverride_LumenMaxRoughnessToTraceReflections = true;
            Post.LumenMaxRoughnessToTraceReflections = Get(TEXT("LumenRoughness")) / 100.f;
            Post.bOverride_LumenFinalGatherScreenTraces = true;
            Post.LumenFinalGatherScreenTraces = Get(TEXT("LumenGIScreen")) != 0;
            Post.bOverride_LumenReflectionsScreenTraces = true;
            Post.LumenReflectionsScreenTraces = Get(TEXT("LumenRefScreen")) != 0;
            Post.bOverride_PathTracingMaxBounces = true;
            Post.PathTracingMaxBounces = Get(TEXT("PathBounces"));
            Post.bOverride_BloomIntensity = true;
            Post.BloomIntensity = Get(TEXT("BloomAmount")) / 100.f;
            Post.bOverride_LensFlareIntensity = true;
            Post.LensFlareIntensity = Get(TEXT("FlareAmount")) / 100.f;
            Post.bOverride_MotionBlurAmount = true;
            Post.MotionBlurAmount = Get(TEXT("BlurAmount")) / 100.f;
            Post.bOverride_DepthOfFieldFocalDistance = true;
            Post.DepthOfFieldFocalDistance = Get(TEXT("FocusDistance"));
            Post.bOverride_DepthOfFieldFstop = true;
            Post.DepthOfFieldFstop = Get(TEXT("FocusAperture")) / 10.f;
            Post.bOverride_AmbientOcclusionTemporalBlendWeight = true;
            Post.AmbientOcclusionTemporalBlendWeight = Get(TEXT("SSAOTemporal")) / 100.f;
            Post.bOverride_LumenRayLightingMode = true;
            Post.LumenRayLightingMode = static_cast<ELumenRayLightingModeOverride>(Get(TEXT("LumenHitLighting")));
            Post.bOverride_LumenMaxReflectionBounces = true;
            Post.LumenMaxReflectionBounces = Get(TEXT("LumenReflectionBounces"));
            Post.bOverride_LumenMaxRefractionBounces = true;
            Post.LumenMaxRefractionBounces = Get(TEXT("LumenRefractionBounces"));
            Post.bOverride_PathTracingMaxPathIntensity = true;
            Post.PathTracingMaxPathIntensity = Get(TEXT("PathMaxIntensity"));
            Post.bOverride_ScreenSpaceReflectionIntensity = true;
            Post.ScreenSpaceReflectionIntensity = Get(TEXT("SSRIntensity"));
            Post.bOverride_ScreenSpaceReflectionQuality = true;
            Post.ScreenSpaceReflectionQuality = Get(TEXT("SSRQuality"));
            Post.bOverride_ScreenSpaceReflectionMaxRoughness = true;
            Post.ScreenSpaceReflectionMaxRoughness = Get(TEXT("SSRRoughness")) / 100.f;
            const int32 ExposureMode = Get(TEXT("ExposureMode"));
            Post.bOverride_AutoExposureMethod = true;
            Post.AutoExposureMethod = ExposureMode == 0 ? AEM_Manual : (ExposureMode == 1 ? AEM_Basic : AEM_Histogram);
            Post.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
            Post.AutoExposureApplyPhysicalCameraExposure = false;
            static const IConsoleVariable* ExtendedRange = IConsoleManager::Get().FindConsoleVariable(
                TEXT("r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange"));
            const auto Brightness = [](float EV)
            {
                return ExtendedRange && ExtendedRange->GetInt() ? EV : FMath::Exp2(EV);
            };
            Post.bOverride_AutoExposureMinBrightness = true;
            Post.AutoExposureMinBrightness = Brightness(Get(TEXT("ExposureMin")) / 10.f);
            Post.bOverride_AutoExposureMaxBrightness = true;
            Post.AutoExposureMaxBrightness = Brightness(Get(TEXT("ExposureMax")) / 10.f);
            Post.bOverride_AutoExposureSpeedUp = true;
            Post.AutoExposureSpeedUp = Get(TEXT("ExposureUp")) / 10.f;
            Post.bOverride_AutoExposureSpeedDown = true;
            Post.AutoExposureSpeedDown = Get(TEXT("ExposureDown")) / 10.f;
            Post.bOverride_AutoExposureLowPercent = true;
            Post.AutoExposureLowPercent = Get(TEXT("HistogramLow"));
            Post.bOverride_AutoExposureHighPercent = true;
            Post.AutoExposureHighPercent = Get(TEXT("HistogramHigh"));
            Post.bOverride_AutoExposureBias = true;
            Post.AutoExposureBias = Get(TEXT("ExposureBias")) / 10.f;
            Post.bOverride_LensFlareThreshold = true;
            Post.LensFlareThreshold = Get(TEXT("FlareThreshold")) / 10.f;
            Post.bOverride_LensFlareBokehSize = true;
            Post.LensFlareBokehSize = Get(TEXT("FlareSize")) / 10.f;
            Post.bOverride_MotionBlurMax = true;
            Post.MotionBlurMax = Get(TEXT("BlurMax"));
            Post.bOverride_MotionBlurTargetFPS = true;
            Post.MotionBlurTargetFPS = Get(TEXT("BlurFPS"));
            Post.bOverride_PathTracingEnableEmissiveMaterials = true;
            Post.PathTracingEnableEmissiveMaterials = Get(TEXT("PathEmissive")) != 0;
            Post.bOverride_PathTracingEnableReferenceDOF = true;
            Post.PathTracingEnableReferenceDOF = Get(TEXT("PathDOF")) != 0;
        }
        for (TActorIterator<AGta4Environment> It(World); It; ++It)
        {
            if (It->Sun)
            {
                auto* Sun = CastChecked<UDirectionalLightComponent>(It->Sun->GetLightComponent());
                Sun->SetLightSourceAngle(Get(TEXT("SunAngle")) / 100.f);
                Sun->SetShadowBias(Get(TEXT("ShadowBias")) / 100.f);
                Sun->SetShadowSlopeBias(Get(TEXT("ShadowSlopeBias")) / 100.f);
            }
        }
    }

    void Apply(UGta4GameViewport& Viewport, bool Save, bool bCommitDisplay = false)
    {
        const bool InEditor = Viewport.GetWorld() && Viewport.GetWorld()->WorldType == EWorldType::PIE;
        if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
        {
            Settings->SetVSyncEnabled(Get(TEXT("VSync")) != 0);
            Settings->SetFrameRateLimit(Get(TEXT("FPS")));
            Settings->SetResolutionScaleValueEx(Get(TEXT("Scale")));
            Settings->SetViewDistanceQuality(Get(TEXT("ViewDistance")));
            Settings->SetShadowQuality(Get(TEXT("ShadowQuality")));
            Settings->SetTextureQuality(Get(TEXT("TextureQuality")));
            Settings->SetVisualEffectQuality(Get(TEXT("EffectsQuality")));
            Settings->SetGlobalIlluminationQuality(Get(TEXT("GIQuality")));
            Settings->SetReflectionQuality(Get(TEXT("ReflectionQuality")));
            Settings->SetPostProcessingQuality(Get(TEXT("PostQuality")));
            if (!InEditor && bCommitDisplay)
            {
                Settings->SetScreenResolution(RequestedResolution());
                Settings->SetFullscreenMode(static_cast<EWindowMode::Type>(Get(TEXT("Window"))));
                Settings->ApplyResolutionSettings(false);
                Settings->ConfirmVideoMode();
            }
            Settings->ApplyNonResolutionSettings();
            if (Save && !GraphicsSettingsFilename().EndsWith(TEXT("Gta4GraphicsTest.ini")))
            {
                Settings->SaveSettings();
            }
        }

        Viewport.bShowFrameRate = Get(TEXT("ShowFPS")) != 0;
        AppliedWeather = Get(TEXT("Weather"));
        AppliedHour = DraftHour;
        AppliedFogScale = Get(TEXT("WeatherFogDensity")) / 100.f;
        Draft[TEXT("Hour")] = FMath::FloorToInt(DraftHour);
        RestoreEnvironment(Viewport);
        int32 Mode = Get(TEXT("Mode"));
        const FText RealtimeUnavailable = Mode == RealtimePathTracingMode ? RealtimePathTracingUnavailable() : FText::GetEmpty();
        int32 Shadows = Get(TEXT("Shadows"));
        const IConsoleVariable* PathTracing = IConsoleManager::Get().FindConsoleVariable(TEXT("r.PathTracing"));
        const bool bRayTracing = GRHISupportsRayTracing && IsRayTracingEnabled();
        const bool bMissingSupport = ((Mode >= 2 || Shadows == 2) && !bRayTracing)
            || (Mode == 3 && (!PathTracing || PathTracing->GetInt() == 0))
            || !RealtimeUnavailable.IsEmpty();
        if (bMissingSupport)
        {
            Mode = Mode >= 2 ? 1 : Mode;
            Shadows = Shadows == 2 ? 1 : Shadows;
        }
        const bool bRealtimePathTracing = Mode == RealtimePathTracingMode;
        Viewport.GetEngineShowFlags()->SetPathTracing(Mode == 3);
        Viewport.GetEngineShowFlags()->SetDynamicShadows(Mode == 3 || bRealtimePathTracing || Shadows != 0);
        SetCVar(TEXT("r.DynamicGlobalIlluminationMethod"), Mode == 0 ? 0 : 1);
        SetCVar(TEXT("r.ReflectionMethod"), Get(TEXT("Reflections")) ? (Mode == 0 ? 2 : 1) : 0);
        // The Jersey streaming tiles exceed the engine's 400 MiB geometry pool.
        SetCVar(TEXT("r.RayTracing.ResidentGeometryMemoryPoolSizeInMB"), 768);
        SetCVar(TEXT("r.Lumen.HardwareRayTracing"), Mode == 2 || bRealtimePathTracing);
        // NvRTX ReSTIR PT runs in the deferred view and denoises each frame with temporal history.
        SetCVar(TEXT("r.SampledLighting.Direct"), bRealtimePathTracing);
        SetCVar(TEXT("r.SampledLighting.Indirect"), bRealtimePathTracing);
        if (bRealtimePathTracing)
        {
            SetCVar(TEXT("r.SampledLighting.Indirect.Mode"), 2);
            // Preserve first-bounce paths in occluded interiors. One candidate keeps
            // the extra path depth affordable without lifting direct lighting.
            SetCVar(TEXT("r.SampledLighting.Indirect.MaxBounces"), 4);
            SetCVar(TEXT("r.SampledLighting.Indirect.AggressiveRussianRoulette"), 0);
            SetCVar(TEXT("r.SampledLighting.Indirect.ReSTIRPT.InitialCandidates"), 1);
            SetCVar(TEXT("r.SampledLighting.Indirect.MultiBounceWithLumen"), 0);
            SetCVar(TEXT("r.SampledLighting.Indirect.FallbackLightingEval"), 0);
            SetCVar(TEXT("r.SampledLighting.AccumulationMode"), 0);
            SetCVar(TEXT("r.SampledLighting.Denoiser"), 2);
        }
        SetCVar(TEXT("r.RayTracing.Shadows"), Shadows == 2);
        const int32 AO = Get(TEXT("AO"));
        const bool bShortRangeAO = AO == 1 && (Mode == 1 || Mode == 2);
        const bool bSSAO = (AO == 1 && Mode == 0) || (AO == 3 && Mode >= 0 && Mode <= 2);
        const bool bRTAO = AO == 2 && Mode == 0 && bRayTracing;
        Viewport.GetEngineShowFlags()->SetAmbientOcclusion(bSSAO || bRTAO || bShortRangeAO);
        SetCVar(TEXT("r.Lumen.ScreenProbeGather.ShortRangeAO"), bShortRangeAO);
        SetCVar(TEXT("r.Lumen.DiffuseIndirect.SSAO"), bSSAO && Mode != 0);
        SetCVar(TEXT("r.AmbientOcclusionLevels"), bSSAO ? -1 : 0);
        SetCVar(TEXT("r.AmbientOcclusion.Method"), Get(TEXT("SSAOMethod")));
        SetCVar(TEXT("r.RayTracing.AmbientOcclusion"), bRTAO ? 1 : 0);
        SetCVar(TEXT("r.AmbientOcclusion.Denoiser"), Get(TEXT("RTAODenoise")) ? 2 : 0);
        SetCVar(TEXT("r.RayTracing.AmbientOcclusion.EnableTwoSidedGeometry"), Get(TEXT("RTAOTwoSided")));
        SetCVar(TEXT("r.RayTracing.AmbientOcclusion.EnableMaterials"), Get(TEXT("RTAOMaterials")));
        ApplyWorldSettings(Viewport.GetWorld(), bRTAO);
        SetCVar(TEXT("r.PathTracing.EnableReferenceAtmosphere"), Get(TEXT("PathAtmosphere")));

        SetCVar(TEXT("r.AntiAliasingMethod"), Get(TEXT("AA")));
        SetCVar(TEXT("r.BloomQuality"), Get(TEXT("Bloom")));
        SetCVar(TEXT("r.LensFlareQuality"), Get(TEXT("LensFlare")));
        SetCVar(TEXT("r.MotionBlurQuality"), Get(TEXT("MotionBlur")));
        SetCVar(TEXT("r.DepthOfFieldQuality"), Get(TEXT("DOF")));
        SetCVar(TEXT("r.VolumetricFog"), Get(TEXT("Fog")));
        SetFogGridOverride(TEXT("r.VolumetricFog.GridPixelSize"), Get(TEXT("FogGridPixels")), 4);
        SetFogGridOverride(TEXT("r.VolumetricFog.GridSizeZ"), Get(TEXT("FogSlices")), 16);
        SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), Get(TEXT("Samples")));
        SetCVar(TEXT("r.PathTracing.Denoiser"), Get(TEXT("Denoise")));
        if (Save)
        {
            const FString Filename = GraphicsSettingsFilename();
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
            FString Contents = FString::Printf(TEXT("[%s]\n"), Section);
            for (const FOption& Option : Options)
            {
                Contents += FString::Printf(TEXT("%s=%d\n"), Option.Key, Get(Option.Key));
            }
            Contents += FString::Printf(TEXT("TimeOfDay=%.8f\n"), DraftHour);
            const FString Temporary = Filename + TEXT(".tmp");
            if (!FFileHelper::SaveStringToFile(Contents, *Temporary) ||
                !IFileManager::Get().Move(*Filename, *Temporary))
            {
                Status = FText::FromString(TEXT("本次已应用，设置写入失败。"));
                return;
            }
            SavedResolution = Get(TEXT("Resolution"));
            SavedWindowMode = Get(TEXT("Window"));
            bPreviewChanges = false;
        }

        Status = !RealtimeUnavailable.IsEmpty() ? RealtimeUnavailable : bMissingSupport
            ? FText::FromString(TEXT("当前无法启用光线追踪，本次使用兼容模式。请确认显卡支持并重启引擎。"))
            : !Save ? (bPreviewChanges ? FText::FromString(TEXT("正在预览，应用后保存")) : FText::GetEmpty())
            : InEditor
                ? FText::FromString(TEXT("已应用。窗口模式和分辨率将在独立游戏中生效。"))
                : FText::FromString(TEXT("已应用并保存。"));
        ApplyNvidia(Viewport);
    }

private:
    int32 SavedResolution = 900;
    int32 SavedWindowMode = EWindowMode::Windowed;
    bool bPreviewChanges = false;
    int32 AppliedWeather = 0;
    float AppliedHour = 12.f;
    float AppliedFogScale = 1.f;
    bool bManagedScreenPercentage = false;
    FIntPoint PreviousResolution = FIntPoint::ZeroValue;
    EWindowMode::Type PreviousWindowMode = EWindowMode::Windowed;
    double VideoDeadline = 0;
};

class SGta4GraphicsMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SGta4GraphicsMenu) {}
        SLATE_ARGUMENT(TSharedPtr<FGta4GraphicsState>, State)
        SLATE_ARGUMENT(TWeakObjectPtr<UGta4GameViewport>, Viewport)
        SLATE_EVENT(FSimpleDelegate, OnClose)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        State = Args._State;
        Viewport = Args._Viewport;
        OnClose = Args._OnClose;
        for (int32 Mode : Options[26].Values)
        {
            if (Gta4NvidiaGraphics::SupportsSuperResolutionMode(Mode))
            {
                SupportedSuperResolution.Add(Mode);
            }
        }
        for (int32 Mode : Options[27].Values)
        {
            if (Gta4NvidiaGraphics::SupportsFrameGenerationMode(Mode))
            {
                SupportedFrameGeneration.Add(Mode);
            }
        }
        TSharedRef<SHorizontalBox> Tabs = SNew(SHorizontalBox);
        Pages = SNew(SWidgetSwitcher)
            .IsEnabled_Lambda([this] { return !State->IsPreviewingVideo(); });
        Tabs->SetEnabled(TAttribute<bool>::CreateLambda([this] { return !State->IsPreviewingVideo(); }));
        const TCHAR* Titles[] = {TEXT("显示"), TEXT("画质"), TEXT("渲染"), TEXT("特效"), TEXT("环境")};
        const TArray<TArray<int32>> Sections = {
            {2, 3, 84, 5, 6, 28, 7}, {8, 9, 10, 11, 12, 13, 14},
            {0, 1, 26, 85, 27, 15, 16}, {71, 17, 18, 19, 20, 21}, {24, 25},
        };
        const TMap<int32, TArray<int32>> Advanced = {
            {0, {42, 43, 44, 45, 47, 59, 64, 22, 23, 49, 61, 67, 81, 82}},
            {1, {77, 78, 76}},
            {15, {62, 29, 30, 55, 31, 32, 33, 34, 35, 36, 37, 38, 63, 39, 40, 41, 56, 57, 58}},
            {16, {68, 69, 70, 46, 48, 60, 65, 66}},
            {71, {86, 87, 88, 89, 90, 91, 92}},
            {17, {50}}, {18, {51, 72, 73}}, {19, {52, 74, 75}},
            {20, {53, 54}}, {21, {79, 80}}, {24, {83}},
        };
        for (int32 Page = 0; Page < UE_ARRAY_COUNT(Titles); ++Page)
        {
            Tabs->AddSlot().FillWidth(1).Padding(0, 0, 6, 0)
            [
                SNew(SButton)
#if PLATFORM_IOS
                .ContentPadding_Lambda([this] { return MobileButtonPadding(); })
#else
                .ContentPadding(FMargin(12, 8))
#endif
                .ButtonColorAndOpacity_Lambda([this, Page]
                {
                    return ActiveTab == Page
                        ? FLinearColor(0.12f, 0.48f, 0.78f)
                        : FLinearColor(0.11f, 0.17f, 0.25f);
                })
#if PLATFORM_IOS
                .HAlign(HAlign_Center).VAlign(VAlign_Center)
#else
                .Text(FText::FromString(Titles[Page]))
#endif
                .OnClicked_Lambda([this, Page]
                {
                    SelectPage(Page);
                    return FReply::Handled();
                })
#if PLATFORM_IOS
                [MobileButtonLabel(FText::FromString(Titles[Page]))]
#endif
            ];

            TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
            for (int32 Index : Sections[Page])
            {
                Rows->AddSlot().AutoHeight().Padding(0, 3)[BuildRow(Options[Index])];
                if (const TArray<int32>* Children = Advanced.Find(Index))
                {
                    TSharedRef<SVerticalBox> Details = SNew(SVerticalBox);
                    for (int32 Child : *Children)
                    {
                        Details->AddSlot().AutoHeight().Padding(26, 2, 0, 2)[BuildRow(Options[Child])];
                    }
                    const TArray<int32> ChildIndices = *Children;
                    TSharedRef<SExpandableArea> Area =
                        SNew(SExpandableArea).InitiallyCollapsed(true)
                        .AreaTitle(FText::FromString(TEXT("详细设置")))
#if PLATFORM_IOS
                        .AreaTitleFont_Lambda([this] { return MobileMenuFont(); })
                        .HeaderPadding_Lambda([this] { return MobileButtonPadding(); })
#else
                        .HeaderPadding(FMargin(10, 2))
#endif
                        .Visibility_Lambda([this, ChildIndices]
                        {
                            return ChildIndices.ContainsByPredicate([this](int32 Child)
                            {
                                return Unavailable(Options[Child], 0).IsEmpty();
                            }) ? EVisibility::Visible : EVisibility::Collapsed;
                        })
                        .BodyContent()[Details];
                    ExpandableSettings.Add(Options[Index].Key, Area);
                    Rows->AddSlot().AutoHeight().Padding(14, 0, 0, 3)[Area];
                }
            }
            Pages->AddSlot()[SNew(SScrollBox).ScrollBarVisibility(EVisibility::Visible) + SScrollBox::Slot()[Rows]];
        }
        const TSharedRef<SWidget> Layout =
            SNew(SBorder)
#if PLATFORM_IOS
            .Padding_Lambda([this] { return FMargin(0, 10 * MobileMenuScale(), 44 * MobileMenuScale(), 10 * MobileMenuScale()); })
            .HAlign(HAlign_Right).VAlign(VAlign_Fill)
#else
            .Padding(24).HAlign(HAlign_Center).VAlign(VAlign_Center)
#endif
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor::Transparent)
            [
                SNew(SBorder)
#if PLATFORM_IOS
                .Padding_Lambda([this] { return FMargin(9 * MobileMenuScale()); })
#else
                .Padding(24)
#endif
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.025f, 0.038f, 0.065f, 1.0f))
                [
                  SNew(SBox)
#if PLATFORM_IOS
                  .WidthOverride_Lambda([this]
                  {
                      const FVector2D Size = GetCachedGeometry().GetLocalSize();
                      return FOptionalSize(Size.X > 0.0 ? Size.X * 0.45 : 360.0);
                  })
#else
                  .WidthOverride(850).HeightOverride(620)
#endif
                  [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 12)
                    [ SNew(STextBlock).Text(FText::FromString(TEXT("图形设置")))
                        .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
#if PLATFORM_IOS
                        .Font_Lambda([this] { return MobileMenuFont(); }) ]
#else
                        .Font(FCoreStyle::GetDefaultFontStyle("Bold", 26)) ]
#endif
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 14)
                    [ Tabs ]
                    + SVerticalBox::Slot().FillHeight(1)
                    [ Pages.ToSharedRef() ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 12)
                    [ SNew(STextBlock).AutoWrapText(true)
#if PLATFORM_IOS
                        .Font_Lambda([this] { return MobileMenuFont(); })
                        .Visibility_Lambda([this] { return State->CurrentStatus().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
#endif
                        .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
                        .Text_Lambda([this] { return State->CurrentStatus(); }) ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().FillWidth(1)
                        [ SNew(SButton)
#if PLATFORM_IOS
                            .HAlign(HAlign_Center).VAlign(VAlign_Center)
                            .ContentPadding_Lambda([this] { return MobileButtonPadding(); })
#else
                            .Text(FText::FromString(TEXT("恢复默认")))
#endif
                            .IsEnabled_Lambda([this] { return !State->IsPreviewingVideo(); }).OnClicked_Lambda([this]
                            {
                                State->Reset();
                                if (auto* Client = Viewport.Get())
                                {
                                    State->PreviewSettings(*Client, true);
                                }
                                return FReply::Handled();
                            })
#if PLATFORM_IOS
                            [MobileButtonLabel(FText::FromString(TEXT("恢复默认")))]
#endif
                        ]
                        + SHorizontalBox::Slot().FillWidth(1).Padding(8, 0)
                        [ SNew(SButton).ButtonColorAndOpacity(FLinearColor(0.12f, 0.48f, 0.78f))
#if PLATFORM_IOS
                            .HAlign(HAlign_Center).VAlign(VAlign_Center)
                            .ContentPadding_Lambda([this] { return MobileButtonPadding(); })
#else
                            .Text(FText::FromString(TEXT("应用")))
#endif
                            .OnClicked_Lambda([this]
                            {
                                if (auto* Client = Viewport.Get())
                                {
                                    bQueuedPreview = false;
                                    bQueuedDisplayPreview = false;
                                    State->RequestApply(*Client);
                                }
                                return FReply::Handled();
                            })
#if PLATFORM_IOS
                            [MobileButtonLabel(FText::FromString(TEXT("应用")))]
#endif
                        ]
                        + SHorizontalBox::Slot().FillWidth(1)
                        [ SNew(SButton)
#if PLATFORM_IOS
                            .HAlign(HAlign_Center).VAlign(VAlign_Center)
                            .ContentPadding_Lambda([this] { return MobileButtonPadding(); })
#else
                            .Text(FText::FromString(TEXT("返回")))
#endif
                            .OnClicked_Lambda([this] { OnClose.ExecuteIfBound(); return FReply::Handled(); })
#if PLATFORM_IOS
                            [MobileButtonLabel(FText::FromString(TEXT("返回")))]
#endif
                        ]
                    ]
                  ]
                ]
            ];
#if PLATFORM_IOS
        ChildSlot
        [
            SNew(SSafeZone).HAlign(HAlign_Fill).VAlign(VAlign_Fill)
            [Layout]
        ];
#else
        ChildSlot[Layout];
#endif
    }

    void Tick(const FGeometry& Geometry, const double Now, const float DeltaTime) override
    {
        SCompoundWidget::Tick(Geometry, Now, DeltaTime);
        if (auto* Client = Viewport.Get())
        {
            State->UpdateVideoPreview(*Client, FPlatformTime::Seconds());
            if (bQueuedPreview)
            {
                bQueuedPreview = false;
                const bool bDisplay = bQueuedDisplayPreview;
                bQueuedDisplayPreview = false;
                State->PreviewSettings(*Client, bDisplay);
            }
        }
    }

    bool SupportsKeyboardFocus() const override { return true; }
    void SelectPage(int32 Page)
    {
        ActiveTab = Page;
        Pages->SetActiveWidgetIndex(Page);
    }
#if WITH_DEV_AUTOMATION_TESTS
    friend class FGta4RuntimeGraphicsTest;
#endif
    FReply OnPreviewKeyDown(const FGeometry&, const FKeyEvent& Event) override
    {
        if (Event.GetKey() == EKeys::Escape)
        {
            OnClose.ExecuteIfBound();
            return FReply::Handled();
        }
        return FReply::Unhandled();
    }

private:
    void PreviewTime(float Value)
    {
        State->MarkPreview();
        State->DraftHour = FMath::Clamp(Value, 0.f, 23.999998f);
        if (auto* Client = Viewport.Get())
        {
            Client->SetEnvironment(State->Get(TEXT("Weather")), State->DraftHour,
                State->Get(TEXT("WeatherFogDensity")) / 100.f);
        }
        State->Status = FText::FromString(TEXT("正在预览时间，点击应用保存"));
    }

    FText ValueLabel(const FOption& Option, int32 Value) const
    {
        if (FCString::Strcmp(Option.Key, TEXT("DLSS")) == 0 && Value >= 50)
        {
            return FText::Format(NSLOCTEXT("GTA4Graphics", "ManualResolutionScale", "手动渲染比例 {0}%"), Value);
        }
        const int32 Index = Option.Values.IndexOfByKey(Value);
        if (Option.Labels.IsValidIndex(Index))
        {
            return FText::FromString(Option.Labels[Index]);
        }
        if (FStringView(Option.Key).EndsWith(TEXT("Quality")) ||
            FCString::Strcmp(Option.Key, TEXT("ViewDistance")) == 0)
        {
            const TCHAR* QualityNames[] = {TEXT("低"), TEXT("中"), TEXT("高"), TEXT("史诗"), TEXT("电影级")};
            return FText::FromString(QualityNames[Value]);
        }
        return FText::AsNumber(Value);
    }

    FText Unavailable(const FOption& Option, int32 Value) const
    {
        const FStringView Key(Option.Key);
#if PLATFORM_IOS
        if (Key == TEXT("Mode") || Key == TEXT("GIQuality"))
        {
            return NSLOCTEXT("GTA4Graphics", "IOSRasterOnly", "iOS 使用移动光栅渲染");
        }
#endif
        const int32 Mode = State->Get(TEXT("Mode"));
        if (Key.StartsWith(TEXT("Histogram")) && State->Get(TEXT("ExposureMode")) != 2)
        {
            return FText::FromString(TEXT("请选择自动（直方图）模式"));
        }
        if ((Key == TEXT("ExposureMin") || Key == TEXT("ExposureMax") ||
             Key == TEXT("ExposureUp") || Key == TEXT("ExposureDown")) && !State->Get(TEXT("ExposureMode")))
        {
            return FText::FromString(TEXT("请选择自动曝光模式"));
        }
        const bool bLumen = Mode == 1 || Mode == 2;
        const bool bRayTracing = GRHISupportsRayTracing && IsRayTracingEnabled();
        const bool bAO = Key == TEXT("AO") || Key.StartsWith(TEXT("SSAO")) || Key.StartsWith(TEXT("RTAO"));
        if (bAO && (Mode == 3 || Mode == RealtimePathTracingMode))
        {
            return FText::FromString(TEXT("路径追踪直接计算遮蔽"));
        }
        if ((Key == TEXT("AO") && Value == 2) || Key.StartsWith(TEXT("RTAO")))
        {
            if (Mode != 0)
            {
                return FText::FromString(TEXT("RTAO 仅在光栅化模式下可用"));
            }
            if (!bRayTracing)
            {
                return FText::FromString(TEXT("需要 DX12 和可用的硬件光追"));
            }
            if (Key != TEXT("AO") && State->Get(TEXT("AO")) != 2)
            {
                return FText::FromString(TEXT("先选择光追 AO（RTAO）"));
            }
        }
        if (Key.StartsWith(TEXT("SSAO")) && State->Get(TEXT("AO")) != 3 &&
            !(Mode == 0 && State->Get(TEXT("AO")) == 1))
        {
            return FText::FromString(TEXT("先选择 SSAO"));
        }
        if (Key == TEXT("SSAOTemporal") && State->Get(TEXT("SSAOMethod")) != 1)
        {
            return FText::FromString(TEXT("先选择 GTAO"));
        }
        if ((Key == TEXT("LumenHitLighting") || Key == TEXT("LumenReflectionBounces") ||
             Key == TEXT("LumenRefractionBounces")) && Mode != 2)
        {
            return FText::FromString(TEXT("仅在硬件 Lumen 模式下可用"));
        }
        if ((Key == TEXT("LumenReflectionBounces") || Key == TEXT("LumenRefractionBounces")) &&
            State->Get(TEXT("LumenHitLighting")) < 2)
        {
            return FText::FromString(TEXT("先启用 Lumen 反射命中光照"));
        }
        if (Key.StartsWith(TEXT("Lumen")) && !bLumen)
        {
            return FText::FromString(TEXT("仅在 Lumen 模式下可用"));
        }
        if (Key.StartsWith(TEXT("SSR")) && (Mode != 0 || !State->Get(TEXT("Reflections"))))
        {
            return FText::FromString(TEXT("需要光栅化模式并开启反射"));
        }
        if ((Key == TEXT("ShadowBias") || Key == TEXT("ShadowSlopeBias")) &&
            (Mode == 3 || Mode == RealtimePathTracingMode || State->Get(TEXT("Shadows")) != 1))
        {
            return FText::FromString(TEXT("仅光栅化阴影使用此偏差"));
        }
        if (Key.StartsWith(TEXT("Fog")) && Key != TEXT("Fog") && !State->Get(TEXT("Fog")))
        {
            return FText::FromString(TEXT("先开启体积雾"));
        }
        if ((Key.StartsWith(TEXT("LumenRef")) || Key == TEXT("LumenRoughness")) && !State->Get(TEXT("Reflections")))
        {
            return FText::FromString(TEXT("先开启反射"));
        }
        if ((Key.StartsWith(TEXT("Path")) || Key == TEXT("Samples") || Key == TEXT("Denoise")) && Mode != 3)
        {
            return FText::FromString(TEXT("仅在路径追踪模式下可用"));
        }
        if ((Key == TEXT("Mode") && Value >= 2) || (Key == TEXT("Shadows") && Value == 2))
        {
            if (Key == TEXT("Mode") && Value == RealtimePathTracingMode)
            {
                return RealtimePathTracingUnavailable();
            }
            if (!bRayTracing)
            {
                return FText::FromString(TEXT("需要可用的硬件光追"));
            }
            const IConsoleVariable* PathTracing = IConsoleManager::Get().FindConsoleVariable(TEXT("r.PathTracing"));
            if (Key == TEXT("Mode") && Value == 3 && (!PathTracing || PathTracing->GetInt() == 0))
            {
                return FText::FromString(TEXT("当前项目未启用路径追踪着色器"));
            }
        }
        if ((Mode == 3 || Mode == RealtimePathTracingMode) && (Key == TEXT("Shadows") || Key == TEXT("Reflections")))
        {
            return FText::FromString(TEXT("路径追踪直接计算阴影和反射"));
        }
        if ((Key == TEXT("BloomAmount") && !State->Get(TEXT("Bloom"))) ||
            (Key.StartsWith(TEXT("Flare")) && !State->Get(TEXT("LensFlare"))) ||
            (Key.StartsWith(TEXT("Blur")) && !State->Get(TEXT("MotionBlur"))) ||
            ((Key == TEXT("FocusDistance") || Key == TEXT("FocusAperture")) && !State->Get(TEXT("DOF"))))
        {
            return FText::FromString(TEXT("先开启对应特效"));
        }
        if (Key == TEXT("AA") && (Mode == 3 ||
            (State->Get(TEXT("DLSS")) != 0 && SupportedSuperResolution.Contains(State->Get(TEXT("DLSS"))))))
        {
            return FText::FromString(Mode == 3 ? TEXT("由路径追踪采样控制") : TEXT("由 DLSS 超分辨率控制"));
        }
        if (Key == TEXT("Hour") && State->Get(TEXT("Weather")) == 0)
        {
            return FText::FromString(TEXT("先选择随时间变化的天气"));
        }
        if (Key == TEXT("DLSS") && Value > 0 && Value < 50)
        {
            if (Mode == 3)
            {
                return FText::FromString(TEXT("当前 UE 路径追踪使用空间缩放，未运行 DLSS 超分"));
            }
            if (!SupportedSuperResolution.Contains(Value))
            {
                return FText::FromString(TEXT("当前显卡或驱动不支持此 DLSS 档位"));
            }
        }
        if (Key == TEXT("DLSSRayReconstruction"))
        {
            if ((Mode != 2 && Mode != RealtimePathTracingMode) || !bRayTracing)
            {
                return FText::FromString(TEXT("需要硬件 Lumen 或实时路径追踪"));
            }
            if (!Gta4NvidiaGraphics::SupportsRayReconstruction())
            {
                return FText::FromString(TEXT("当前显卡、驱动或 DLSS 插件不支持光线重构"));
            }
            const int32 Dlss = State->Get(TEXT("DLSS"));
            if (Dlss == 0 || !SupportedSuperResolution.Contains(Dlss))
            {
                return FText::FromString(TEXT("先选择可用的 DLSS 超分辨率档位或 DLAA"));
            }
        }
        if (Key == TEXT("DLSSFrames"))
        {
            if (!Viewport.IsValid() || !Viewport->GetWorld() || Viewport->GetWorld()->WorldType == EWorldType::PIE)
            {
                return FText::FromString(TEXT("仅独立游戏可用"));
            }
            if (State->Get(TEXT("VSync")) && !Gta4NvidiaGraphics::SupportsFrameGenerationVSync())
            {
                return FText::FromString(TEXT("先关闭垂直同步"));
            }
            if ((Value == 0 && SupportedFrameGeneration.Num() <= 1) ||
                (Value != 0 && !SupportedFrameGeneration.Contains(Value)))
            {
                return FText::FromString(Gta4NvidiaGraphics::FrameGenerationUnavailableReason());
            }
        }
        return FText::GetEmpty();
    }


#if PLATFORM_IOS
    float MobileMenuScale() const
    {
        const FVector2D Size = GetCachedGeometry().GetLocalSize();
        return FMath::Max(1.0, FMath::Min(Size.X, Size.Y) / 390.0);
    }

    FSlateFontInfo MobileMenuFont() const
    {
        return FCoreStyle::GetDefaultFontStyle("Regular", FMath::RoundToInt(12 * MobileMenuScale()));
    }

    FMargin MobileButtonPadding() const
    {
        return FMargin(3 * MobileMenuScale(), 12 * MobileMenuScale());
    }

    TSharedRef<SWidget> MobileButtonLabel(FText Label)
    {
        return SNew(STextBlock).Text(MoveTemp(Label)).Font_Lambda([this] { return MobileMenuFont(); });
    }
#endif

    TSharedRef<SWidget> BuildRow(const FOption& Option)
    {
        using FChoice = TSharedPtr<int32>;
        const FOption* Item = &Option;
        const auto Values = MakeShared<TArray<FChoice>>();
        const bool bDlss = FCString::Strcmp(Option.Key, TEXT("DLSS")) == 0;
        const bool bHour = FCString::Strcmp(Option.Key, TEXT("Hour")) == 0;
        const auto RowReason = [this, Item] { return Unavailable(*Item, 0); };
        TArray<FChoice> AllChoices;
        const TArray<int32>& Choices = bDlss ? Options[4].Values : Option.Values;
        for (const int32 Value : Choices)
        {
            AllChoices.Add(MakeShared<int32>(Value));
        }
        if (bDlss)
        {
            for (const int32 Value : Option.Values)
            {
                if (Value != 0)
                {
                    AllChoices.Add(MakeShared<int32>(Value));
                }
            }
        }
        const auto RefreshChoices = [this, Item, Values, AllChoices]
        {
            TArray<FChoice> Available = AllChoices.FilterByPredicate([this, Item](const FChoice& Choice)
            {
#if PLATFORM_WINDOWS
                if (FCString::Strcmp(Item->Key, TEXT("Mode")) == 0 && *Choice == RealtimePathTracingMode)
                {
                    return true;
                }
#endif
                return Unavailable(*Item, *Choice).IsEmpty();
            });
            if (*Values == Available)
            {
                return false;
            }
            *Values = MoveTemp(Available);
            return true;
        };
        RefreshChoices();
        const auto ComboReference = MakeShared<TWeakPtr<SComboBox<FChoice>>>();
        TSharedPtr<SComboBox<FChoice>> Combo;
        TSharedRef<SWidget> Control =
            SAssignNew(Combo, SComboBox<FChoice>)
#if PLATFORM_IOS
            .ContentPadding_Lambda([this] { return FMargin(6 * MobileMenuScale(), 7 * MobileMenuScale()); })
#endif
            .Method(EPopupMethod::UseCurrentWindow)
            .OptionsSource(&*Values)
            .OnComboBoxOpening_Lambda([RefreshChoices, ComboReference]
            {
                if (auto Widget = ComboReference->Pin(); Widget && RefreshChoices())
                {
                    Widget->RefreshOptions();
                }
            })
            .OnGenerateWidget_Lambda([this, Item, Values](FChoice Value)
            {
                FText ChoiceLabel = ValueLabel(*Item, *Value);
                if (FCString::Strcmp(Item->Key, TEXT("Mode")) == 0 && *Value == RealtimePathTracingMode &&
                    !RealtimePathTracingUnavailable().IsEmpty())
                {
                    ChoiceLabel = FText::FromString(TEXT("实时路径追踪（不可用）"));
                }
                TSharedRef<STextBlock> Label = SNew(STextBlock).Text(ChoiceLabel)
                    .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black);
#if PLATFORM_IOS
                Label->SetFont(TAttribute<FSlateFontInfo>::CreateLambda([this] { return MobileMenuFont(); }));
                return SNew(SBox).MinDesiredHeight_Lambda([this] { return FOptionalSize(42 * MobileMenuScale()); })
                    .VAlign(VAlign_Center)[Label];
#else
                return Label;
#endif
            })
            .OnSelectionChanged_Lambda([this, Item, bDlss](FChoice Value, ESelectInfo::Type)
            {
                if (!Value)
                {
                    return;
                }
                const FText Reason = Unavailable(*Item, *Value);
                if (!Reason.IsEmpty())
                {
                    State->Status = Reason;
                    return;
                }
                if (bDlss && *Value >= 50)
                {
                    State->Draft[TEXT("Scale")] = *Value;
                    State->Draft[TEXT("DLSS")] = 0;
                }
                else
                {
                    State->Draft[Item->Key] = *Value;
                }
                const FStringView Key(Item->Key);
                State->MarkPreview();
                bQueuedPreview = true;
                bQueuedDisplayPreview |= Key == TEXT("Resolution") || Key == TEXT("Window");
            })
            [
                SNew(STextBlock).ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
#if PLATFORM_IOS
                .Font_Lambda([this] { return MobileMenuFont(); })
#endif
                .Text_Lambda([this, Item, bDlss]
                {
                    int32 Value = State->Get(Item->Key);
                    if (!Unavailable(*Item, Value).IsEmpty())
                    {
                        Value = Item->Default;
                        if (FCString::Strcmp(Item->Key, TEXT("AO")) == 0)
                        {
                            Value = 0;
                        }
                    }
                    return ValueLabel(*Item, bDlss && Value == 0 ? State->Get(TEXT("Scale")) : Value);
                })
            ];
        *ComboReference = Combo;
#if WITH_DEV_AUTOMATION_TESTS
        if (FCString::Strcmp(Item->Key, TEXT("Weather")) == 0)
        {
            WeatherCombo = Combo;
            WeatherChoices = Values;
        }
#endif
        if (Option.Maximum > 0)
        {
            const float Scale = float(Option.Divisor);
            Control = SNew(SHorizontalBox)
                .IsEnabled_Lambda([RowReason] { return RowReason().IsEmpty(); })
                .ToolTipText_Lambda(RowReason)
                + SHorizontalBox::Slot().FillWidth(1)
                [
                    SNew(SSpinBox<float>)
#if PLATFORM_IOS
                    .Font_Lambda([this] { return MobileMenuFont(); })
#endif
                    .MinValue(float(Option.Values[0]) / Scale).MaxValue(float(Option.Maximum) / Scale)
                    .MinSliderValue(float(Option.Values[0]) / Scale).MaxSliderValue(float(Option.Maximum) / Scale)
                    .Delta(1.f / Scale)
                    .Value_Lambda([this, Item, Scale] { return State->Get(Item->Key) / Scale; })
                    .OnValueChanged_Lambda([this, Item, Scale](float Value)
                    {
                        State->Draft[Item->Key] = FMath::Clamp(FMath::RoundToInt(Value * Scale), Item->Values[0], Item->Maximum);
                        State->ValidateExposureRanges(Item->Key);
                        State->MarkPreview();
                        bQueuedPreview = true;
                    })
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0).VAlign(VAlign_Center)
                [
                    SNew(STextBlock).Text_Lambda([this, Item]
                    {
                        if (FCString::Strcmp(Item->Key, TEXT("SSAORadius")) == 0 && !State->Get(TEXT("SSAOWorld")))
                        {
                            return FText::FromString(TEXT(" 屏幕空间"));
                        }
                        return FText::FromString(Item->Unit);
                    })
#if PLATFORM_IOS
                    .Font_Lambda([this] { return MobileMenuFont(); })
#endif
                ];
        }
        if (bHour)
        {
            Control = SNew(SHorizontalBox)
                .IsEnabled_Lambda([this] { return State->Get(TEXT("Weather")) != 0; })
                + SHorizontalBox::Slot().FillWidth(1).VAlign(PLATFORM_IOS ? VAlign_Fill : VAlign_Center)
                [
                    SNew(SSlider)
                    .SliderBarColor(FLinearColor(0.6f, 0.85f, 1.f))
                    .MinValue(0.f).MaxValue(24.f).StepSize(1.f / 60.f).MouseUsesStep(false)
                    .Value_Lambda([this] { return State->DraftHour; })
                    .OnValueChanged(this, &SGta4GraphicsMenu::PreviewTime)
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(12, 0, 0, 0).VAlign(VAlign_Center)
                [
                    SNew(STextBlock).ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
#if PLATFORM_IOS
                    .Font_Lambda([this] { return MobileMenuFont(); })
#endif
                    .Text_Lambda([this]
                    {
                        const int32 Seconds = FMath::Min(86399, FMath::FloorToInt(State->DraftHour * 3600.f));
                        return FText::FromString(FString::Printf(TEXT("%02d:%02d:%02d"),
                            Seconds / 3600, Seconds / 60 % 60, Seconds % 60));
                    })
                ];
        }
        return SNew(SBorder)
            .Visibility_Lambda([RowReason] { return RowReason().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
            .Padding(FMargin(12, 5))
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(0.045f, 0.062f, 0.09f))
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(1.35f).VAlign(VAlign_Center)
                [
                    SNew(STextBlock)
                    .Text(FText::FromString(Option.Label))
                    .ColorAndOpacity(FSlateColor(FLinearColor(0.88f, 0.91f, 0.96f)))
                    .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
#if PLATFORM_IOS
                    .Font_Lambda([this] { return MobileMenuFont(); })
                    .AutoWrapText(true)
#else
                    .Font(FCoreStyle::GetDefaultFontStyle("Regular", 14))
#endif
                ]
                + SHorizontalBox::Slot().FillWidth(1)
                [
#if PLATFORM_IOS
                    SNew(SBox).MinDesiredHeight_Lambda([this] { return FOptionalSize(42 * MobileMenuScale()); })
                    [Control]
#else
                    Control
#endif
                ]
            ];
    }

    int32 ActiveTab = 0;
    bool bQueuedPreview = false;
    bool bQueuedDisplayPreview = false;
    TSharedPtr<SWidgetSwitcher> Pages;
    TMap<FString, TSharedPtr<SExpandableArea>> ExpandableSettings;
#if WITH_DEV_AUTOMATION_TESTS
    TWeakPtr<SComboBox<TSharedPtr<int32>>> WeatherCombo;
    TSharedPtr<TArray<TSharedPtr<int32>>> WeatherChoices;
#endif
    TSharedPtr<FGta4GraphicsState> State;
    TSet<int32> SupportedSuperResolution;
    TSet<int32> SupportedFrameGeneration;
    TWeakObjectPtr<UGta4GameViewport> Viewport;
    FSimpleDelegate OnClose;
};

void UGta4GameViewport::Init(FWorldContext& Context, UGameInstance* OwningGameInstance, bool bCreateNewAudioDevice)
{
    Super::Init(Context, OwningGameInstance, bCreateNewAudioDevice);
    Graphics = MakeShared<FGta4GraphicsState>();
    Graphics->Load();
    Graphics->Apply(*this, false);
}

void UGta4GameViewport::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
#if PLATFORM_IOS
    if (!MobileControls)
    {
        CreateMobileControls();
    }
    if (!bMobileMapMountAttempted && GetWorld() && GetWorld()->HasBegunPlay() &&
        FPlatformTime::Seconds() >= NextMobileMapCheck)
    {
        NextMobileMapCheck = FPlatformTime::Seconds() + 1.0;
        TryOpenMobileMap();
    }
    TickMobileMovement();
#endif
    if (DeltaTime > 0.0f)
    {
        AverageFrameSeconds = AverageFrameSeconds > 0.0f
            ? FMath::Lerp(AverageFrameSeconds, DeltaTime, 1.0f - FMath::Exp(-4.0f * DeltaTime))
            : DeltaTime;
    }
    if (UWorld* CurrentWorld = GetWorld(); CurrentWorld && CurrentWorld->HasBegunPlay() &&
        CurrentWorld->GetTimeSeconds() >= 0.35f && (bEnvironmentDirty || CurrentWorld != EnvironmentWorld.Get()))
    {
        const bool bNewWorld = CurrentWorld != EnvironmentWorld.Get();
        for (TActorIterator<AGta4Environment> It(CurrentWorld); It; ++It)
        {
            It->ApplyTimecycle(EnvironmentWeather, EnvironmentHour, EnvironmentFogScale);
        }
        EnvironmentWorld = CurrentWorld;
        bEnvironmentDirty = false;
        if (Graphics && bNewWorld)
        {
            const bool bRayTracedAO = Graphics->Get(TEXT("AO")) == 2 && Graphics->Get(TEXT("Mode")) == 0
                && GRHISupportsRayTracing && IsRayTracingEnabled();
            Graphics->ApplyWorldSettings(CurrentWorld, bRayTracedAO);
            Graphics->ApplyNvidia(*this);
        }
    }
}

void UGta4GameViewport::PostRender(UCanvas* Canvas)
{
    Super::PostRender(Canvas);
#if !PLATFORM_IOS
    if (bShowFrameRate && Canvas && AverageFrameSeconds > 0.0f)
    {
        const FText Label = FText::Format(NSLOCTEXT("GTA4Graphics", "RenderedFrameRate", "{0} FPS"),
            FMath::RoundToInt(1.0f / AverageFrameSeconds));
        FCanvasTextItem Counter(FVector2D(12.0f, 12.0f), Label,
            GEngine->GetSmallFont(), FLinearColor::White);
        Counter.EnableShadow(FLinearColor::Black);
        Canvas->DrawItem(Counter);
    }
#endif
}

void UGta4GameViewport::SetEnvironment(int32 Weather, float Hour, float FogScale)
{
    if (EnvironmentWeather != Weather || EnvironmentHour != Hour || EnvironmentFogScale != FogScale)
    {
        EnvironmentWeather = Weather;
        EnvironmentHour = Hour;
        EnvironmentFogScale = FogScale;
        bEnvironmentDirty = true;
    }
}

bool UGta4GameViewport::InputKey(const FInputKeyEventArgs& Event)
{
    if (Event.Key == EKeys::Escape && Event.Event == IE_Pressed)
    {
        ToggleGraphicsMenu();
        return true;
    }
    return Super::InputKey(Event);
}

void UGta4GameViewport::Gta4Graphics()
{
    if (!GraphicsMenu)
    {
        ToggleGraphicsMenu();
    }
}

void UGta4GameViewport::ToggleGraphicsMenu()
{
    APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
    if (GraphicsMenu)
    {
        RemoveViewportWidgetContent(GraphicsMenu.ToSharedRef());
        GraphicsMenu.Reset();
        Graphics->DiscardPreview(*this);
        if (Controller)
        {
            Controller->SetInputMode(FInputModeGameOnly());
            Controller->bShowMouseCursor = false;
        }
        return;
    }

    Graphics->Load();
    GraphicsMenu = SNew(SGta4GraphicsMenu).State(Graphics).Viewport(this)
        .OnClose(FSimpleDelegate::CreateUObject(this, &UGta4GameViewport::ToggleGraphicsMenu));
    AddViewportWidgetContent(GraphicsMenu.ToSharedRef(), 100);
    UE_LOG(LogTemp, Display, TEXT("GTA4 runtime graphics menu opened"));
    if (Controller)
    {
        FInputModeGameAndUI Input;
        Input.SetWidgetToFocus(GraphicsMenu);
        Input.SetHideCursorDuringCapture(false);
        Controller->SetInputMode(Input);
        Controller->bShowMouseCursor = true;
    }
}

void UGta4GameViewport::DetachViewportClient()
{
#if PLATFORM_IOS
    if (MobileControls)
    {
        RemoveViewportWidgetContent(MobileControls.ToSharedRef());
        MobileControls.Reset();
    }
#endif
    if (Graphics && Graphics->IsPreviewingVideo())
    {
        Graphics->EndVideoPreview(*this, false);
    }
    if (GraphicsMenu)
    {
        RemoveViewportWidgetContent(GraphicsMenu.ToSharedRef());
        GraphicsMenu.Reset();
    }
    if (Graphics && Graphics->Get(TEXT("DLSSRayReconstruction")))
    {
        Gta4NvidiaGraphics::SetRayReconstruction(false);
    }
    if (Graphics)
    {
        Graphics->ApplyRealtimeEditorBudget(false);
    }
    Super::DetachViewportClient();
}


#if WITH_DEV_AUTOMATION_TESTS
DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(FGta4NvidiaScreenshot, FString, File, double, Deadline);
bool FGta4NvidiaScreenshot::Update()
{
    return IFileManager::Get().FileExists(*File) || FPlatformTime::Seconds() >= Deadline;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4NvidiaGraphicsTest, "GTA4.Runtime.NvidiaGraphics",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4NvidiaGraphicsTest::RunTest(const FString&)
{
    IConsoleManager& Console = IConsoleManager::Get();
    const auto* SuperResolution = Console.FindConsoleVariable(TEXT("r.NGX.DLSS.Enable"));
    const auto* ScreenPercentage = Console.FindConsoleVariable(TEXT("r.ScreenPercentage"));
    const auto* FrameGeneration = Console.FindConsoleVariable(TEXT("r.Streamline.DLSSG.Enable"));
    auto* GameViewport = GEngine ? Cast<UGta4GameViewport>(GEngine->GameViewport) : nullptr;
    const bool bTestPathTracing = FParse::Param(FCommandLine::Get(), TEXT("Gta4TestPathTracingNvidia"));
    if (bTestPathTracing)
    {
        TestTrue(TEXT("Path Tracing is active"), GameViewport && GameViewport->GetEngineShowFlags()->PathTracing);
        TestTrue(TEXT("Stock Path Tracer bypasses temporal DLSS Super Resolution"),
            SuperResolution && !SuperResolution->GetBool());
    }
    else
    {
        TestTrue(TEXT("DLSS Quality is enabled"), SuperResolution && SuperResolution->GetBool());
        TestTrue(TEXT("DLSS Quality applies sub-native resolution"),
            ScreenPercentage && ScreenPercentage->GetFloat() > 0 && ScreenPercentage->GetFloat() < 100);
    }
    TestTrue(TEXT("DLSS Frame Generation is enabled"), FrameGeneration && FrameGeneration->GetInt() != 0);

    for (int32 OptionIndex : {26, 27})
    {
        const FOption& Option = Options[OptionIndex];
        TArray<FString> Available;
        for (int32 Index = 0; Index < Option.Values.Num(); ++Index)
        {
            const int32 Mode = Option.Values[Index];
            if (OptionIndex == 26 ? Gta4NvidiaGraphics::SupportsSuperResolutionMode(Mode)
                                 : Gta4NvidiaGraphics::SupportsFrameGenerationMode(Mode))
            {
                Available.Add(Option.Labels[Index]);
            }
        }
        UE_LOG(LogTemp, Display, TEXT("GTA4 NVIDIA available %s modes: %s"), Option.Key, *FString::Join(Available, TEXT(", ")));
    }
    const int32 PresentedFrames = Gta4NvidiaGraphics::GetPresentedFrames();
    UE_LOG(LogTemp, Display, TEXT("GTA4 NVIDIA Frame Generation presented frames per rendered frame: %d"), PresentedFrames);
    if (bTestPathTracing && !FParse::Param(FCommandLine::Get(), TEXT("RenderOffscreen")))
    {
        if (FParse::Param(FCommandLine::Get(), TEXT("Gta4NvidiaManualFocus")))
        {
            ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Deadline = FPlatformTime::Seconds() + 60.]
            {
                const int32 Frames = Gta4NvidiaGraphics::GetPresentedFrames();
                if (Frames >= 2 || FPlatformTime::Seconds() >= Deadline)
                {
                    UE_LOG(LogTemp, Display, TEXT("GTA4 NVIDIA Path Tracing frames presented: %d"), Frames);
                    TestTrue(TEXT("Path Tracing generates presented frames after focus"), Frames >= 2);
                    return true;
                }
                return false;
            }));
        }
        else
        {
            TestTrue(TEXT("Path Tracing generates presented frames"), PresentedFrames >= 2);
        }
    }
    if (FParse::Param(FCommandLine::Get(), TEXT("Gta4NvidiaScreenshot")))
    {
        auto* Client = GEngine ? Cast<UGta4GameViewport>(GEngine->GameViewport) : nullptr;
        if (TestNotNull(TEXT("Graphics menu viewport"), Client))
        {
            Client->Gta4Graphics();
            StaticCastSharedPtr<SGta4GraphicsMenu>(Client->GraphicsMenu)->SelectPage(2);
            const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() /
                TEXT("Gta4JerseyMaterialPilot/Gta4GraphicsChinese.png"));
            FScreenshotRequest::RequestScreenshot(File, true, false);
            ADD_LATENT_AUTOMATION_COMMAND(FGta4NvidiaScreenshot(File, FPlatformTime::Seconds() + 10.0));
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4RuntimeGraphicsTest, "GTA4.Runtime.Graphics",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4RuntimeGraphicsTest::RunTest(const FString&)
{
    auto* Client = GEngine ? Cast<UGta4GameViewport>(GEngine->GameViewport) : nullptr;
    if (!TestNotNull(TEXT("GTA IV game viewport"), Client))
    {
        return false;
    }
    if (!TestTrue(TEXT("Isolated user settings file"), GraphicsSettingsFilename().EndsWith(TEXT("Gta4GraphicsTest.ini"))))
    {
        return false;
    }

    int32 ScreenshotPage = INDEX_NONE;
    if (FParse::Value(FCommandLine::Get(), TEXT("Gta4GraphicsScreenshotPage="), ScreenshotPage) &&
        ScreenshotPage >= 0 && ScreenshotPage <= 4)
    {
        const int32 Mode = Client->Graphics->Get(TEXT("Mode"));
        const int32 AO = Client->Graphics->Get(TEXT("AO"));
        const bool bRTAO = Mode == 0 && AO == 2 && GRHISupportsRayTracing && IsRayTracingEnabled();
        TestEqual(TEXT("Independent ray traced AO only applies in supported raster mode"),
            IConsoleManager::Get().FindConsoleVariable(TEXT("r.RayTracing.AmbientOcclusion"))->GetInt(), bRTAO ? 1 : 0);
        if (bRTAO)
        {
            for (TActorIterator<APostProcessVolume> It(Client->GetWorld()); It; ++It)
            {
                if (It->bUnbound)
                {
                    TestTrue(TEXT("Ray tracing AO enabled on unbound post-process volume"), It->Settings.RayTracingAO != 0);
                    TestEqual(TEXT("Ray tracing AO radius restored"), It->Settings.RayTracingAORadius,
                        float(Client->Graphics->Get(TEXT("RTAORadius"))));
                    TestEqual(TEXT("Ray tracing AO sample count restored"), It->Settings.RayTracingAOSamplesPerPixel,
                        Client->Graphics->Get(TEXT("RTAOSamples")));
                }
            }
        }
        Client->Gta4Graphics();
        auto Menu = StaticCastSharedPtr<SGta4GraphicsMenu>(Client->GraphicsMenu);
        Menu->SelectPage(ScreenshotPage);
        if (ScreenshotPage == 2)
        {
            const int32 SavedBloom = Client->Graphics->Get(TEXT("Bloom"));
            const int32 PreviewBloom = SavedBloom == 0 ? 5 : 0;
            Client->Graphics->Draft[TEXT("Bloom")] = PreviewBloom;
            Client->Graphics->PreviewSettings(*Client, false);
            const IConsoleVariable* Bloom = IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"));
            TestEqual(TEXT("Graphics choices take effect immediately for preview"), Bloom->GetInt(), PreviewBloom);
            FGta4GraphicsState BeforeApply;
            BeforeApply.Load();
            TestEqual(TEXT("Preview does not write local settings"), BeforeApply.Get(TEXT("Bloom")), SavedBloom);
            Client->ToggleGraphicsMenu();
            TestEqual(TEXT("Returning restores the previously applied graphics value"), Bloom->GetInt(), SavedBloom);
            Client->Gta4Graphics();
            Menu = StaticCastSharedPtr<SGta4GraphicsMenu>(Client->GraphicsMenu);
            Menu->SelectPage(ScreenshotPage);
            TestTrue(TEXT("Ambient occlusion details belong to the rendering page"),
                Menu->ExpandableSettings.Contains(TEXT("AO")));
            Menu->ExpandableSettings.FindChecked(TEXT("AO"))->SetExpanded(true);
            const bool bWorldSupportsRTAO = GRHISupportsRayTracing && IsRayTracingEnabled();
            TestEqual(TEXT("Unsupported RTAO choices are excluded"),
                Menu->Unavailable(Options[15], 2).IsEmpty(), Mode == 0 && bWorldSupportsRTAO);
            TestEqual(TEXT("Raster shadow bias is available only for raster shadows"),
                Menu->Unavailable(Options[77], 0).IsEmpty(),
                Mode != 3 && Mode != RealtimePathTracingMode && Client->Graphics->Get(TEXT("Shadows")) == 1);
        }
        if (ScreenshotPage == 4)
        {
            TActorIterator<AGta4Environment> Environment(Client->GetWorld());
            if (Environment && Environment->Sun && Client->Graphics->Get(TEXT("Weather")) != 0)
            {
                const FRotator Before = Environment->Sun->GetActorRotation();
                const float AppliedHour = Client->EnvironmentHour;
                APlayerCameraManager* Camera = Client->GetWorld()->GetFirstPlayerController()->PlayerCameraManager;
                const int32 SavedFOV = Client->Graphics->Get(TEXT("FOV"));
                Client->Graphics->Draft[TEXT("FOV")] = 75;
                Client->Graphics->PreviewSettings(*Client, false);
                TestEqual(TEXT("FOV applies to the player camera in preview"), Camera->GetFOVAngle(), 75.f);
                if (Environment->Fog)
                {
                    const float OriginalFog = Environment->Fog->FogDensity;
                    Client->Graphics->Draft[TEXT("WeatherFogDensity")] = 0;
                    Client->Graphics->PreviewSettings(*Client, false);
                    Client->Tick(0.f);
                    TestEqual(TEXT("Zero fog density clears the height fog"), Environment->Fog->FogDensity, 0.f);
                    Client->Graphics->Draft[TEXT("WeatherFogDensity")] = 200;
                    Client->Graphics->PreviewSettings(*Client, false);
                    Client->Tick(0.f);
                    TestTrue(TEXT("Fog density slider scales the original weather preset"),
                        FMath::IsNearlyEqual(Environment->Fog->FogDensity, 2.f * OriginalFog));
                    Menu->ExpandableSettings.FindChecked(TEXT("Weather"))->SetExpanded(true);
                }
                constexpr float PreviewTime = 14.62375f;
                Menu->PreviewTime(PreviewTime);
                Client->Tick(0.f);
                TestEqual(TEXT("Slider previews sub-minute time before Apply"), Client->EnvironmentHour, PreviewTime);
                const FRotator PreviewRotation = Environment->Sun->GetActorRotation();
                TestFalse(TEXT("Preview rotates the sun"), Environment->Sun->GetActorRotation().Equals(Before));
                Menu->PreviewTime(PreviewTime + 0.001f);
                Client->Tick(0.f);
                TestFalse(TEXT("Moving by less than a minute still updates the sun"),
                    Environment->Sun->GetActorRotation().Equals(PreviewRotation, 0.001f));
                Client->ToggleGraphicsMenu();
                Client->Tick(0.f);
                TestEqual(TEXT("Leaving without applying restores the time"), Client->EnvironmentHour, AppliedHour);
                TestEqual(TEXT("Leaving without applying restores FOV"), Camera->GetFOVAngle(), float(SavedFOV));
                TestTrue(TEXT("Leaving without applying restores the sun"), Environment->Sun->GetActorRotation().Equals(Before));
                Client->Gta4Graphics();
                Menu = StaticCastSharedPtr<SGta4GraphicsMenu>(Client->GraphicsMenu);
                Menu->SelectPage(ScreenshotPage);
                Menu->ExpandableSettings.FindChecked(TEXT("Weather"))->SetExpanded(true);
                Menu->PreviewTime(PreviewTime);
                Client->Graphics->RequestApply(*Client);
                FGta4GraphicsState Reloaded;
                Reloaded.Load();
                TestTrue(TEXT("Applying preserves fractional time across a reload"),
                    FMath::IsNearlyEqual(Reloaded.DraftHour, PreviewTime));
            }
            else
            {
                AddError(TEXT("Time preview requires a movable sun and non-fixed weather"));
            }
        }
        const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / FString::Printf(
            TEXT("Gta4JerseyMaterialPilot/GraphicsAcceptance-%d.png"), ScreenshotPage));
        IFileManager::Get().Delete(*File);
        FScreenshotRequest::RequestScreenshot(File, true, false);
        ADD_LATENT_AUTOMATION_COMMAND(FGta4NvidiaScreenshot(File, FPlatformTime::Seconds() + 15.0));
        if (ScreenshotPage == 4)
        {
            ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Menu, bSelected = false, ReopenAfter = 0.0]() mutable
            {
                const auto Combo = Menu->WeatherCombo.Pin();
                if (!TestTrue(TEXT("Weather dropdown available"), Combo.IsValid() && Menu->WeatherChoices->Num() > 2))
                {
                    return true;
                }
                if (FPlatformTime::Seconds() < ReopenAfter)
                {
                    return false;
                }
                FSlateApplication& Slate = FSlateApplication::Get();
                const TSharedRef<SWidget> ComboWidget = Combo.ToSharedRef();
                if (!TestTrue(TEXT("Weather dropdown has a clickable button"), ComboWidget->GetChildren()->Num() > 0))
                {
                    return true;
                }
                const TSharedRef<SWidget> Button = ComboWidget->GetChildren()->GetChildAt(0);
                FWidgetPath ButtonPath;
                if (!TestTrue(TEXT("Weather dropdown button is on the Slate input path"),
                              Slate.GeneratePathToWidgetUnchecked(Button, ButtonPath)))
                {
                    return true;
                }
                const FGeometry Geometry = Button->GetCachedGeometry();
                const FVector2D Position = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5f);
                Button->OnMouseButtonDown(Geometry, FPointerEvent(0, Position, Position,
                    {EKeys::LeftMouseButton}, EKeys::LeftMouseButton, 0.f, FModifierKeysState()));
                Button->OnMouseButtonUp(Geometry, FPointerEvent(0, Position, Position,
                    {}, EKeys::LeftMouseButton, 0.f, FModifierKeysState()));
                if (!TestTrue(bSelected ? TEXT("First click after selection reopens the dropdown")
                                        : TEXT("First click opens the dropdown"), Combo->IsOpen()) || bSelected)
                {
                    Combo->SetIsOpen(false);
                    return true;
                }
                Combo->SetSelectedItem((*Menu->WeatherChoices)[2]);
                TestFalse(TEXT("Choosing a weather option closes the dropdown"), Combo->IsOpen());
                bSelected = true;
                ReopenAfter = FPlatformTime::Seconds() + 0.05;
                return false;
            }));
        }
        return true;
    }

    const bool bReload = FParse::Param(FCommandLine::Get(), TEXT("Gta4VerifyGraphicsReload"));
    if (!bReload)
    {
        FInputKeyEventArgs Escape;
        Escape.Key = EKeys::Escape;
        Escape.Event = IE_Pressed;
        TestTrue(TEXT("Escape handled by the game viewport"), Client->InputKey(Escape));
        TestTrue(TEXT("Graphics menu opened"), Client->GraphicsMenu.IsValid());

        UGameUserSettings* Settings = GEngine->GetGameUserSettings();
        const FIntPoint PreviousResolution = Settings->GetScreenResolution();
        Client->Graphics->Draft.Add(TEXT("Resolution"), PreviousResolution.Y == 720 ? 900 : 720);
        Client->Graphics->RequestApply(*Client);
        TestTrue(TEXT("Display change requires confirmation"), Client->Graphics->IsPreviewingVideo());
        Client->Graphics->UpdateVideoPreview(*Client, FPlatformTime::Seconds() + 16.0);
        TestFalse(TEXT("Display confirmation expired"), Client->Graphics->IsPreviewingVideo());
        TestEqual(TEXT("Display resolution restored"), Settings->GetScreenResolution(), PreviousResolution);
        Client->Graphics->Load();

        Client->Graphics->Draft.Add(TEXT("Mode"), 0);
        Client->Graphics->Draft.Add(TEXT("FPS"), 60);
        Client->Graphics->Draft.Add(TEXT("Bloom"), 1);
        Client->Graphics->Apply(*Client, true);
        TestTrue(TEXT("Settings file written"), IFileManager::Get().FileExists(*GraphicsSettingsFilename()));

        TestTrue(TEXT("Second Escape handled"), Client->InputKey(Escape));
        TestFalse(TEXT("Graphics menu closed"), Client->GraphicsMenu.IsValid());
    }
    else
    {
        TestEqual(TEXT("Saved raster mode restored at startup"), Client->Graphics->Get(TEXT("Mode")), 0);
        TestEqual(TEXT("Saved frame rate restored at startup"), Client->Graphics->Get(TEXT("FPS")), 60);
        TestEqual(TEXT("Saved bloom restored at startup"), Client->Graphics->Get(TEXT("Bloom")), 1);
    }
    TestEqual(TEXT("Raster GI override applied"),
        IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"))->GetInt(), 0);
    TestEqual(TEXT("Bloom override applied"),
        IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"))->GetInt(), 1);
    return true;
}
#endif
