#pragma once

#include "GameFramework/GameModeBase.h"
#include "Gta4ViewerGameMode.generated.h"

UCLASS()
class GTA4RUNTIMEVIEWER_API AGta4ViewerGameMode : public AGameModeBase
{
    GENERATED_BODY()

public:
    AGta4ViewerGameMode();
    void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
    AActor* ChoosePlayerStart_Implementation(AController* Player) override;

    UFUNCTION(BlueprintCallable, Category = "GTA IV Viewer")
    static void ConfigureLevel(UWorld* World, FVector EditorLocation, FRotator EditorRotation);

    UFUNCTION(BlueprintCallable, Category = "GTA IV Viewer")
    static void HideActorInEditorAtStartup(AActor* Actor);
};
