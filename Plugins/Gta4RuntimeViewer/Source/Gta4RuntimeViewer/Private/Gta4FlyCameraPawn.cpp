#include "Gta4FlyCameraPawn.h"

#include "Components/SphereComponent.h"

AGta4FlyCameraPawn::AGta4FlyCameraPawn(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer.DoNotCreateDefaultSubobject(ADefaultPawn::MeshComponentName))
{
    USphereComponent* Root = GetCollisionComponent();
    Root->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Root->SetGenerateOverlapEvents(false);
    Root->SetShouldUpdatePhysicsVolume(false);
    Root->bDynamicObstacle = false;
    SetActorEnableCollision(false);
}
