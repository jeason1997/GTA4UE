#pragma once

#include "GameFramework/DefaultPawn.h"
#include "Gta4FlyCameraPawn.generated.h"

UCLASS()
class GTA4RUNTIMEVIEWER_API AGta4FlyCameraPawn : public ADefaultPawn
{
    GENERATED_BODY()

public:
    AGta4FlyCameraPawn(const FObjectInitializer& ObjectInitializer);
};
