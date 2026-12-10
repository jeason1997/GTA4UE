#include "Gta4NvidiaGraphics.h"

#include "UObject/Class.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
constexpr TCHAR DlssLibrary[] = TEXT("/Script/DLSSBlueprint.DLSSLibrary");
constexpr TCHAR FrameGenerationLibrary[] = TEXT("/Script/StreamlineDLSSGBlueprint.StreamlineLibraryDLSSG");
constexpr TCHAR ReflexLibrary[] = TEXT("/Script/StreamlineReflexBlueprint.StreamlineLibraryReflex");
constexpr const TCHAR* SuperResolutionModes[] = {
    TEXT("Off"), TEXT("Quality"), TEXT("Balanced"), TEXT("Performance"), TEXT("UltraPerformance"), TEXT("DLAA"),
    TEXT("UltraQuality"), TEXT("Auto")
};
constexpr const TCHAR* FrameGenerationModes[] = {
    TEXT("Off"), TEXT("On2X"), TEXT("On3X"), TEXT("On4X"), TEXT("On5X"), TEXT("On6X"), TEXT("Auto"), TEXT("OnDynamic")
};

// NVIDIA's plugins are optional, so call their Blueprint libraries without a link-time dependency.
class FNvidiaCall
{
public:
    FNvidiaCall(const TCHAR* LibraryName, const TCHAR* FunctionName)
    {
        if (UClass* Class = FindObject<UClass>(nullptr, LibraryName))
        {
            Library = Class->GetDefaultObject();
            Function = Class->FindFunctionByName(FunctionName);
            if (Function)
            {
                Parameters.Initialize(Function);
            }
        }
    }

    bool SetEnum(FName Name, const TCHAR* Value)
    {
        FEnumProperty* Property = Function ? FindFProperty<FEnumProperty>(Function, Name) : nullptr;
        if (!Property)
        {
            return false;
        }
        const int64 Index = Property->GetEnum()->GetValueByNameString(Value);
        if (Index == INDEX_NONE)
        {
            return false;
        }
        Property->GetUnderlyingProperty()->SetIntPropertyValue(
            Property->ContainerPtrToValuePtr<void>(Parameters.GetStructMemory()), Index);
        return true;
    }

    FString EnumResult()
    {
        FEnumProperty* Property = Function ? FindFProperty<FEnumProperty>(Function, TEXT("ReturnValue")) : nullptr;
        if (!Property || !Invoke())
        {
            return {};
        }
        const int64 Value = Property->GetUnderlyingProperty()->GetSignedIntPropertyValue(
            Property->ContainerPtrToValuePtr<void>(Parameters.GetStructMemory()));
        return Property->GetEnum()->GetNameStringByValue(Value);
    }

    bool SetResolution(const FVector2D& Value)
    {
        FStructProperty* Property = Function ? FindFProperty<FStructProperty>(Function, TEXT("ScreenResolution")) : nullptr;
        if (!Property || Property->Struct != TBaseStructure<FVector2D>::Get())
        {
            return false;
        }
        *Property->ContainerPtrToValuePtr<FVector2D>(Parameters.GetStructMemory()) = Value;
        return true;
    }

    template <typename PropertyType, typename ValueType>
    bool Set(FName Name, const ValueType& Value)
    {
        if (PropertyType* Property = Function ? FindFProperty<PropertyType>(Function, Name) : nullptr)
        {
            Property->SetPropertyValue_InContainer(Parameters.GetStructMemory(), Value);
            return true;
        }
        return false;
    }

    template <typename PropertyType, typename ValueType>
    ValueType Get(FName Name, ValueType Default)
    {
        if (PropertyType* Property = Function ? FindFProperty<PropertyType>(Function, Name) : nullptr)
        {
            return Property->GetPropertyValue_InContainer(Parameters.GetStructMemory());
        }
        return Default;
    }

    bool Invoke()
    {
        if (!Function)
        {
            return false;
        }
        Library->ProcessEvent(Function, Parameters.GetStructMemory());
        return true;
    }

    bool Result()
    {
        return Invoke() && Get<FBoolProperty>(TEXT("ReturnValue"), false);
    }

private:
    UObject* Library = nullptr;
    UFunction* Function = nullptr;
    FStructOnScope Parameters;
};
}

bool Gta4NvidiaGraphics::SupportsSuperResolutionMode(int32 Mode)
{
    if (Mode == 0)
    {
        return true;
    }
    FNvidiaCall Check(DlssLibrary, TEXT("IsDLSSModeSupported"));
    return Mode > 0 && Mode < UE_ARRAY_COUNT(SuperResolutionModes)
        && Check.SetEnum(TEXT("DLSSMode"), SuperResolutionModes[Mode]) && Check.Result();
}

bool Gta4NvidiaGraphics::SupportsRayReconstruction()
{
    return FNvidiaCall(DlssLibrary, TEXT("IsDLSSRRSupported")).Result();
}

bool Gta4NvidiaGraphics::SetRayReconstruction(bool bEnabled)
{
    if (!SupportsRayReconstruction())
    {
        return !bEnabled;
    }

    FNvidiaCall Set(DlssLibrary, TEXT("EnableDLSSRR"));
    return Set.Set<FBoolProperty>(TEXT("bEnabled"), bEnabled) && Set.Invoke() &&
        FNvidiaCall(DlssLibrary, TEXT("IsDLSSRREnabled")).Result() == bEnabled;
}

bool Gta4NvidiaGraphics::SupportsFrameGenerationMode(int32 Mode)
{
    if (Mode == 0)
    {
        return true;
    }
    FNvidiaCall Check(FrameGenerationLibrary, TEXT("IsDLSSGModeSupported"));
    return Mode > 0 && Mode < UE_ARRAY_COUNT(FrameGenerationModes)
        && Check.SetEnum(TEXT("DLSSGMode"), FrameGenerationModes[Mode]) && Check.Result()
        && FNvidiaCall(ReflexLibrary, TEXT("IsReflexSupported")).Result();
}

bool Gta4NvidiaGraphics::SetSuperResolution(int32 Mode, FIntPoint OutputSize, float& ScreenPercentage)
{
    bool bEnable = Mode != 0 && SupportsSuperResolutionMode(Mode);
    float OptimalPercentage = ScreenPercentage;
    if (bEnable)
    {
        FNvidiaCall Info(DlssLibrary, TEXT("GetDLSSModeInformation"));
        const FVector2D Resolution(OutputSize.X, OutputSize.Y);
        bEnable = Info.SetEnum(TEXT("DLSSMode"), SuperResolutionModes[Mode]) &&
            Info.SetResolution(Resolution) &&
            Info.Invoke() && Info.Get<FBoolProperty>(TEXT("bIsSupported"), false);
        OptimalPercentage = Info.Get<FFloatProperty>(TEXT("OptimalScreenPercentage"), 0.0f);
        bEnable = bEnable && OptimalPercentage > 0.0f && OptimalPercentage <= 100.0f;
    }

    FNvidiaCall Set(DlssLibrary, TEXT("EnableDLSS"));
    if (Set.Set<FBoolProperty>(TEXT("bEnabled"), bEnable))
    {
        Set.Invoke();
    }
    if (bEnable && FNvidiaCall(DlssLibrary, TEXT("IsDLSSEnabled")).Result())
    {
        ScreenPercentage = OptimalPercentage;
        return true;
    }
    return Mode == 0;
}

bool Gta4NvidiaGraphics::SetFrameGeneration(int32 Mode)
{
    const bool bSupported = SupportsFrameGenerationMode(Mode);
    const int32 AppliedMode = bSupported ? Mode : 0;
    FNvidiaCall Reflex(ReflexLibrary, TEXT("SetReflexMode"));
    if (Reflex.SetEnum(TEXT("Mode"), AppliedMode ? TEXT("Enabled") : TEXT("Off")))
    {
        Reflex.Invoke();
    }
    FNvidiaCall FrameGeneration(FrameGenerationLibrary, TEXT("SetDLSSGMode"));
    const bool bApplied = FrameGeneration.SetEnum(TEXT("DLSSGMode"), FrameGenerationModes[AppliedMode]) &&
        FrameGeneration.Invoke();
    return Mode == 0 || (bSupported && bApplied);
}

bool Gta4NvidiaGraphics::SupportsFrameGenerationVSync()
{
    return FNvidiaCall(FrameGenerationLibrary, TEXT("GetDLSSGIsVsyncSupportAvailable")).Result();
}

FString Gta4NvidiaGraphics::FrameGenerationUnavailableReason()
{
    const FString Support = FNvidiaCall(FrameGenerationLibrary, TEXT("QueryDLSSGSupport")).EnumResult();
    if (Support.Contains(TEXT("SchedulingDisabled")))
    {
        return TEXT("Windows 硬件加速 GPU 调度已关闭");
    }
    if (Support == TEXT("NotSupportedDriverOutOfDate"))
    {
        return TEXT("请更新 NVIDIA 显卡驱动");
    }
    return Support.IsEmpty() ? TEXT("NVIDIA 插件不可用") : TEXT("不可用");
}

#if WITH_DEV_AUTOMATION_TESTS
int32 Gta4NvidiaGraphics::GetPresentedFrames()
{
    FNvidiaCall Timing(FrameGenerationLibrary, TEXT("GetDLSSGFrameTiming"));
    return Timing.Invoke() ? Timing.Get<FIntProperty>(TEXT("FramesPresented"), 0) : 0;
}
#endif
