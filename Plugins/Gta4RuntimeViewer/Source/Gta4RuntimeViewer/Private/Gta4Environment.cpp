#include "Gta4Environment.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "GameFramework/PlayerController.h"
#include "Math/RotationMatrix.h"
#include "Engine/DirectionalLight.h"

AGta4Environment::AGta4Environment()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = false;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
    RainStreaks = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("RainStreaks"));
    RainStreaks->SetupAttachment(GetRootComponent());
    RainStreaks->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    RainStreaks->SetCastShadow(false);
    RainStreaks->SetAffectDistanceFieldLighting(false);
    RainStreaks->SetVisibleInRayTracing(false);
}

void AGta4Environment::SetRainWeather(int32 Weather)
{
    const int32 Count = Weather == 5 ? 690 : Weather == 6 ? 210 : Weather == 8 ? 950 : 0;
    RainStreaks->ClearInstances();
    RainPositions.Reset();
    RainTransforms.Reset();
    const bool bActive = Count > 0 && RainMesh && RainMaterial;
    SetActorTickEnabled(bActive);
    RainStreaks->SetVisibility(bActive);
    if (!bActive)
    {
        return;
    }

    RainStreaks->SetStaticMesh(RainMesh);
    RainStreaks->SetMaterial(0, RainMaterial);
    FRandomStream Random(2401);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        RainPositions.Emplace(Random.FRandRange(-1050.f, 1050.f), Random.FRandRange(-1050.f, 1050.f),
            Random.FRandRange(0.f, 1000.f));
        RainTransforms.Emplace(FQuat::Identity, FVector::ZeroVector,
            FVector(Random.FRandRange(0.012f, 0.023f), Random.FRandRange(0.24f, 0.48f), 1.f));
    }
    RainStreaks->AddInstances(RainTransforms, false);
    UpdateRain(0.f);
    UE_LOG(LogTemp, Display, TEXT("GTA4 weather rain streaks=%d"), Count);
}

void AGta4Environment::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    UpdateRain(DeltaSeconds);
}

void AGta4Environment::UpdateRain(float DeltaSeconds)
{
    APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
    if (!Controller)
    {
        return;
    }
    FVector Camera;
    FRotator Rotation;
    Controller->GetPlayerViewPoint(Camera, Rotation);
    const FVector Right = FRotationMatrix(FRotator(0, Rotation.Yaw, 0)).GetUnitAxis(EAxis::Y);
    const FQuat StreakRotation = FRotationMatrix::MakeFromXY(Right, FVector(0.045, 0.012, 1)).ToQuat();
    const float Fall = 1320.f * FMath::Min(DeltaSeconds, 0.1f);

    RainStreaks->SetWorldLocation(Camera);
    for (int32 Index = 0; Index < RainPositions.Num(); ++Index)
    {
        FVector& Position = RainPositions[Index];
        Position.Z = FMath::Fmod(Position.Z + 1000.f - Fall, 1000.f);
        const FVector Local = Position - FVector(0, 0, 450);
        const bool bNearLens = Local.SizeSquared() < FMath::Square(80.f);
        RainTransforms[Index].SetRotation(StreakRotation);
        RainTransforms[Index].SetTranslation(bNearLens ? FVector(0, 0, -1600) : Local);
    }
    RainStreaks->BatchUpdateInstancesTransforms(0, RainTransforms, false, true, true);
}

void AGta4Environment::ApplyTimecycle(int32 Weather, float Hour, float FogScale)
{
    if (!Sun || !Sky || !Fog || !Atmosphere)
    {
        return;
    }
    ULightComponent* SunLight = Sun->GetLightComponent();
    ULightComponent* FillLight = Fill ? Fill->GetLightComponent() : nullptr;
    if (!bCapturedInitial)
    {
        InitialRotation = Sun->GetActorRotation();
        InitialSunIntensity = SunLight->Intensity;
        // The preview fill has no shadows and can wash out indirect contact shading.
        if (FillLight) { FillLight->SetIntensity(0.f); }
        InitialSunColor = SunLight->GetLightColor();
        InitialSkyIntensity = Sky->Intensity;
        InitialSkyColor = Sky->GetLightColor();
        InitialFogDensity = Fog->FogDensity;
        InitialRayleighScale = Atmosphere->RayleighScatteringScale;
        InitialMieScale = Atmosphere->MieScatteringScale;
        InitialFogColor = Fog->FogInscatteringLuminance;
        bCapturedInitial = true;
    }

    if (RainWeather != Weather)
    {
        SetRainWeather(Weather);
        RainWeather = Weather;
    }
    const float CloudCover = Weather == 5 || Weather == 8 ? 1.f : Weather == 6 ? 0.84f : 0.f;
    // The sky dome is graded separately from direct light in the imported timecycle.
    Atmosphere->SetSkyLuminanceFactor(FMath::Lerp(
        FLinearColor(5.0f, 7.5f, 10.0f), FLinearColor::White, CloudCover));
    if (RainCloud)
    {
        RainCloud->SetVisibility(CloudCover > 0.f);
    }
    Atmosphere->SetRayleighScatteringScale(InitialRayleighScale * FMath::Lerp(1.f, 0.4f, CloudCover));
    Atmosphere->SetMieScatteringScale(InitialMieScale * FMath::Lerp(1.f, 5.f, CloudCover));
    if (SurfaceParameters)
    {
        constexpr float WetnessByWeather[] = {0, 0, 0, 0, 0, 0.85f, 0.45f, 0, 1.0f};
        const float Wetness = WetnessByWeather[FMath::Clamp(Weather, 0, UE_ARRAY_COUNT(WetnessByWeather) - 1)];
        GetWorld()->GetParameterCollectionInstance(SurfaceParameters)->SetScalarParameterValue(TEXT("Wetness"), Wetness);
    }

    auto ApplySky = [&](float Intensity, FLinearColor Tint, float Daylight)
    {
        // The atmosphere has no night light source. Keep the map's cubemap for
        // twilight, rain and lower quality settings where live capture is unavailable.
        static const IConsoleVariable* Capture = IConsoleManager::Get().FindConsoleVariable(
            TEXT("r.SkyLight.RealTimeReflectionCapture"));
        const bool bLive = GetWorld()->GetFeatureLevel() >= ERHIFeatureLevel::SM5 &&
            Capture && Capture->GetInt() != 0 && CloudCover == 0.f &&
            Daylight >= 0.35f && SunLight->Intensity > 0.1f;
        if (Sky->bRealTimeCapture != bLive)
        {
            Sky->SourceType = bLive ? SLS_CapturedScene : SLS_SpecifiedCubemap;
            Sky->SetRealTimeCaptureEnabled(bLive);
            Sky->SetCaptureIsDirty();
            Sky->MarkRenderStateDirty();
        }
        if (bLive)
        {
            // Compensate the blue sky-dome grade and avoid applying the solar
            // intensity curve twice (once in the capture and once in the timecycle).
            Tint *= FLinearColor(1.f, 0.67f, 0.48f);
            Intensity *= FMath::Clamp(0.245f * InitialSunIntensity / SunLight->Intensity, 0.15f, 1.f);
        }
        Sky->SetLightColor(Tint);
        Sky->SetIntensity(Intensity);
    };

    if (Weather == 0)
    {
        Sun->SetActorRotation(InitialRotation);
        SunLight->SetIntensity(InitialSunIntensity);
        SunLight->SetLightColor(InitialSunColor, false);
        ApplySky(InitialSkyIntensity, InitialSkyColor, 1.f);
        Fog->SetFogDensity(InitialFogDensity * FogScale);
        Fog->SetFogInscatteringColor(InitialFogColor);
        return;
    }

    const FGta4TimecycleKey* Earlier = nullptr;
    const FGta4TimecycleKey* Later = nullptr;
    float Back = 24.f;
    float Forward = 24.f;
    for (const FGta4TimecycleKey& Key : Keyframes)
    {
        if (Key.Weather != Weather)
        {
            continue;
        }
        const float ToEarlier = FMath::Fmod(Hour + 24.f - Key.Hour, 24.f);
        const float ToLater = FMath::Fmod(Key.Hour + 24.f - Hour, 24.f);
        if (ToEarlier < Back)
        {
            Earlier = &Key;
            Back = ToEarlier;
        }
        if (ToLater < Forward)
        {
            Later = &Key;
            Forward = ToLater;
        }
    }
    if (!Earlier || !Later)
    {
        return;
    }
    const float Blend = Back + Forward == 0.f ? 0.f : Back / (Back + Forward);
    const FLinearColor Ambient = FMath::Lerp(Earlier->Ambient, Later->Ambient, Blend);
    const FLinearColor Direct = FMath::Lerp(Earlier->SunColor, Later->SunColor, Blend);
    const FLinearColor Horizon = FMath::Lerp(Earlier->Horizon, Later->Horizon, Blend);
    const float FarClip = FMath::Lerp(Earlier->FarClip, Later->FarClip, Blend);
    const float FogStart = FMath::Lerp(Earlier->FogStart, Later->FogStart, Blend);

    // Adapt original colors to UE light components. The original table has no solar orbit.
    const float Solar = FMath::Cos((Hour - 12) * UE_PI / 12.0f);
    const float Daylight = FMath::Max(0.f, Solar);
    const float Haze = FMath::Clamp(FogStart / FMath::Max(50.f, FarClip), 0.f, 1.f);
    Sun->SetActorRotation(FRotator(-53.f * Solar, InitialRotation.Yaw + (Hour - 12) * 15.f, 0));
    SunLight->SetLightColor(FMath::Lerp(FLinearColor::White, Direct, 0.65f), false);
    SunLight->SetIntensity(InitialSunIntensity * Daylight * FMath::Lerp(0.25f, 1.15f, Direct.GetLuminance()) *
        (1.f - CloudCover));
    const FLinearColor SkyTint = FMath::Lerp(FLinearColor::White, Ambient, 0.58f);
    const FLinearColor OvercastTint(0.95f, 0.97f, 1.f);
    const float OriginalSky = FMath::Lerp(0.24f, 1.f, Daylight) * (0.55f + Ambient.GetLuminance());
    const float OvercastSky = FMath::Lerp(0.14f, 1.35f, Daylight);
    ApplySky(InitialSkyIntensity * FMath::Lerp(OriginalSky, OvercastSky, CloudCover),
        FMath::Lerp(SkyTint, OvercastTint, CloudCover), Daylight);
    Fog->SetFogDensity(InitialFogDensity * (1.f + 12.f * Haze) * (Weather == 7 ? 2.6f : 1.f) * FogScale);
    Fog->SetFogInscatteringColor(Horizon * FMath::Lerp(0.11f, 0.45f, Daylight));
    UE_LOG(LogTemp, Verbose, TEXT("GTA4 environment weather=%d, hour=%.2f, sun=%.3f, fill=%.3f, sky=%.3f, fog=%.4f"),
        Weather, Hour, SunLight->Intensity, FillLight ? FillLight->Intensity : 0.0f, Sky->Intensity, Fog->FogDensity);
}
