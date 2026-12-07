#pragma once

#include "Engine/DataAsset.h"
#include "GameFramework/Actor.h"
#include "UObject/SoftObjectPath.h"
#include "Gta4WorldStream.generated.h"

class AStaticMeshActor;
struct FStreamableHandle;

USTRUCT(BlueprintType)
struct FGta4StreamCell
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FIntPoint Cell = FIntPoint::ZeroValue;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FVector Origin = FVector::ZeroVector;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FSoftObjectPath Overview;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FSoftObjectPath Detail;
};

USTRUCT(BlueprintType)
struct FGta4SurfaceLink
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FIntPoint Parent = FIntPoint::ZeroValue;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FIntPoint Child = FIntPoint::ZeroValue;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    FVector Anchor = FVector::ZeroVector;
};

UCLASS(BlueprintType)
class GTA4RUNTIMEVIEWER_API UGta4StreamCatalog : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float CellSize = 51200;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TArray<FGta4StreamCell> Cells;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TArray<FGta4SurfaceLink> SurfaceLinks;
};

UCLASS()
class GTA4RUNTIMEVIEWER_API AGta4WorldStream : public AActor
{
    GENERATED_BODY()

public:
    AGta4WorldStream();
    void Tick(float DeltaTime) override;

    UPROPERTY(EditAnywhere)
    TObjectPtr<UGta4StreamCatalog> Catalog;

    UPROPERTY(EditAnywhere)
    float VisibleCellRadius = 5.0f;

private:
    friend class FGta4StreamingFlightTest;
    friend class FGta4WeatherCaptureTest;
    struct FTile
    {
        FSoftObjectPath Path;
        FVector Origin = FVector::ZeroVector;
        bool bDetail = false;
    };

    float GetVisibleRadius() const;
    void UpdateTiles(const FVector& Camera);
    void GuardSurfaceLinks(const FVector& Camera, TMap<FIntPoint, FTile>& Desired) const;
    void CommitReadyGroups(const FVector& Camera, const TMap<FIntPoint, FTile>& Desired);
    bool TryCommit(const TMap<FIntPoint, FTile>& Desired);

    UPROPERTY(Transient)
    TMap<FIntPoint, TObjectPtr<AStaticMeshActor>> LiveActors;

    TMap<FIntPoint, FTile> LiveTiles;
    TMap<FSoftObjectPath, TSharedPtr<FStreamableHandle>> Pending;
    TSet<FSoftObjectPath> Unavailable;
};
