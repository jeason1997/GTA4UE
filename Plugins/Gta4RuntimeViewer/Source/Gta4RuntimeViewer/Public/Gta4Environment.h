#pragma once

#include "GameFramework/Actor.h"
#include "Gta4Environment.generated.h"

class ADirectionalLight;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class USkyAtmosphereComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UMaterialParameterCollection;

USTRUCT(BlueprintType)
struct FGta4TimecycleKey
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    int32 Weather = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    int32 Hour = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FLinearColor Ambient = FLinearColor::White;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FLinearColor SunColor = FLinearColor::White;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FLinearColor Horizon = FLinearColor::Black;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float FarClip = 1500;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float FogStart = 0;
};

UCLASS()
class GTA4RUNTIMEVIEWER_API AGta4Environment : public AActor
{
    GENERATED_BODY()

public:
    AGta4Environment();
    void Tick(float DeltaSeconds) override;
    void ApplyTimecycle(int32 Weather, float Hour, float FogScale);

    UPROPERTY(EditAnywhere)
    TArray<FGta4TimecycleKey> Keyframes;

    UPROPERTY(EditAnywhere)
    TObjectPtr<ADirectionalLight> Sun;

    UPROPERTY(EditAnywhere)
    TObjectPtr<ADirectionalLight> Fill;

    UPROPERTY(EditAnywhere)
    TObjectPtr<USkyLightComponent> Sky;

    UPROPERTY(EditAnywhere)
    TObjectPtr<UExponentialHeightFogComponent> Fog;

    UPROPERTY(EditAnywhere)
    TObjectPtr<USkyAtmosphereComponent> Atmosphere;

    UPROPERTY(EditAnywhere)
    TObjectPtr<USceneComponent> RainCloud;

    UPROPERTY(EditAnywhere)
    TObjectPtr<UStaticMesh> RainMesh;

    UPROPERTY(EditAnywhere)
    TObjectPtr<UMaterialInterface> RainMaterial;

    UPROPERTY(EditAnywhere)
    TObjectPtr<UMaterialParameterCollection> SurfaceParameters;

private:
    void SetRainWeather(int32 Weather);
    void UpdateRain(float DeltaSeconds);

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UInstancedStaticMeshComponent> RainStreaks;

    TArray<FVector> RainPositions;
    TArray<FTransform> RainTransforms;
    bool bCapturedInitial = false;
    int32 RainWeather = INDEX_NONE;
    FRotator InitialRotation = FRotator::ZeroRotator;
    FLinearColor InitialSunColor = FLinearColor::White;
    FLinearColor InitialSkyColor = FLinearColor::White;
    FLinearColor InitialFogColor = FLinearColor::Black;
    float InitialSunIntensity = 0;
    float InitialFillIntensity = 0;
    float InitialSkyIntensity = 0;
    float InitialFogDensity = 0;
    float InitialRayleighScale = 1;
    float InitialMieScale = 1;
};
