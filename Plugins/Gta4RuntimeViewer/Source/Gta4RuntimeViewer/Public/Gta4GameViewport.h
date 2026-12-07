#pragma once

#include "Engine/GameViewportClient.h"
#include "Gta4GameViewport.generated.h"

class FGta4GraphicsState;
class SWidget;

UCLASS()
class GTA4RUNTIMEVIEWER_API UGta4GameViewport : public UGameViewportClient
{
    GENERATED_BODY()

public:
    void Init(FWorldContext& Context, UGameInstance* OwningGameInstance, bool bCreateNewAudioDevice) override;
    bool InputKey(const FInputKeyEventArgs& Event) override;
    void Tick(float DeltaTime) override;
    void SetEnvironment(int32 Weather, int32 Hour);
    void DetachViewportClient() override;

    UFUNCTION(Exec)
    void Gta4Graphics();

private:
    friend class FGta4RuntimeGraphicsTest;
    void ToggleGraphicsMenu();
    TWeakObjectPtr<UWorld> EnvironmentWorld;
    int32 EnvironmentWeather = 0;
    int32 EnvironmentHour = 12;
    TSharedPtr<FGta4GraphicsState> Graphics;
    TSharedPtr<SWidget> GraphicsMenu;
};
