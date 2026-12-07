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
};
