#include "Gta4ViewerGameMode.h"
#include "Gta4FlyCameraPawn.h"

#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"

#if WITH_EDITOR
#include "Editor/UnrealEdTypes.h"
#endif

AGta4ViewerGameMode::AGta4ViewerGameMode()
{
    DefaultPawnClass = AGta4FlyCameraPawn::StaticClass();
}

void AGta4ViewerGameMode::InitGame(const FString& MapName, const FString& InOptions, FString& ErrorMessage)
{
    Super::InitGame(MapName, InOptions, ErrorMessage);
    int32 RemovedPreviews = 0;
    for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
    {
        if (It->ActorHasTag(TEXT("Gta4EditorPreview")) && It->Destroy())
        {
            ++RemovedPreviews;
        }
    }
    UE_LOG(LogTemp, Display, TEXT("GTA4 viewer removed %d editor preview meshes before play"), RemovedPreviews);
}

AActor* AGta4ViewerGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
    for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
    {
        if (It->PlayerStartTag == TEXT("Gta4StreetStart"))
        {
            UE_LOG(LogTemp, Display, TEXT("GTA4 viewer street start at %s"), *It->GetActorLocation().ToString());
            return *It;
        }
    }
    return Super::ChoosePlayerStart_Implementation(Player);
}

void AGta4ViewerGameMode::ConfigureLevel(UWorld* World, FVector EditorLocation, FRotator EditorRotation)
{
#if WITH_EDITOR
    if (World)
    {
        World->GetWorldSettings()->DefaultGameMode = StaticClass();
        World->EditorViews[LVT_Perspective] = FLevelViewportInfo(EditorLocation, EditorRotation, DEFAULT_ORTHOZOOM);
    }
#endif
}

void AGta4ViewerGameMode::HideActorInEditorAtStartup(AActor* Actor)
{
#if WITH_EDITOR
    if (Actor && !Actor->IsHiddenEdAtStartup())
    {
        Actor->Modify();
        Actor->bHiddenEd = true;
    }
#endif
}
