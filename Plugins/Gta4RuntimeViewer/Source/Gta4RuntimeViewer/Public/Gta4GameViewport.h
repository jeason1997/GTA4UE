#pragma once

#include "Engine/GameViewportClient.h"
#include "Gta4GameViewport.generated.h"

class FGta4GraphicsState;
class UCanvas;
class SWidget;

UCLASS()
class GTA4RUNTIMEVIEWER_API UGta4GameViewport : public UGameViewportClient
{
    GENERATED_BODY()

public:
    void Init(FWorldContext& Context, UGameInstance* OwningGameInstance, bool bCreateNewAudioDevice) override;
    bool InputKey(const FInputKeyEventArgs& Event) override;
    void Tick(float DeltaTime) override;
    void PostRender(UCanvas* Canvas) override;
    void SetEnvironment(int32 Weather, float Hour, float FogScale = 1.f);
    void DetachViewportClient() override;

#if PLATFORM_IOS
    bool InputTouch(FViewport* InViewport, const FTouchId TouchId, ETouchType::Type Type,
        const FVector2D& TouchLocation, float Force, uint64 Timestamp) override;
#endif

    UFUNCTION(Exec)
    void Gta4Graphics();

private:
    friend class FGta4RuntimeGraphicsTest;
    friend class FGta4NvidiaGraphicsTest;
    friend class FGta4GraphicsState;
    void ToggleGraphicsMenu();
    TWeakObjectPtr<UWorld> EnvironmentWorld;
    int32 EnvironmentWeather = 0;
    float EnvironmentHour = 12.f;
    float EnvironmentFogScale = 1.f;
    bool bEnvironmentDirty = true;
    bool bShowFrameRate = false;
    float AverageFrameSeconds = 0.0f;
    TSharedPtr<FGta4GraphicsState> Graphics;
    TSharedPtr<SWidget> GraphicsMenu;
#if PLATFORM_IOS
    void CreateMobileControls();
    void TryOpenMobileMap();
    void TickMobileMovement();
    TSharedPtr<SWidget> MobileControls;
    FText ImportStatus;
    TOptional<FTouchId> MoveTouch;
    TOptional<FTouchId> LookTouch;
    FVector2D MoveOrigin = FVector2D::ZeroVector;
    FVector2D MoveInput = FVector2D::ZeroVector;
    FVector2D LookPrevious = FVector2D::ZeroVector;
    bool bAscending = false;
    bool bDescending = false;
    bool bMobileMapMounted = false;
    bool bMobileMapMountAttempted = false;
    double NextMobileMapCheck = 0.0;
#endif
};
