#include "Gta4WorldStream.h"
#include "Gta4Environment.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/GameUserSettings.h"
#include "Materials/MaterialInterface.h"
#include "NaniteSceneProxy.h"

#if PLATFORM_IOS
uint64 GetGta4IOSAvailableMemory();
#endif

namespace
{
UStaticMesh* GetReadyMesh(const FSoftObjectPath& Path)
{
    UStaticMesh* Mesh = Cast<UStaticMesh>(Path.ResolveObject());
#if WITH_EDITOR
    if (Mesh && Mesh->IsCompiling())
    {
        return nullptr;
    }
#endif
    return Mesh;
}
}

AGta4WorldStream::AGta4WorldStream()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = 0.15f;
}

void AGta4WorldStream::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if (Catalog && GetWorld())
    {
        if (APlayerController* Controller = GetWorld()->GetFirstPlayerController())
        {
            FVector Camera;
            FRotator Rotation;
            Controller->GetPlayerViewPoint(Camera, Rotation);
            UpdateTiles(Camera);
        }
    }
}

float AGta4WorldStream::GetVisibleRadius() const
{
    const UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
    const int32 Quality = Settings ? FMath::Clamp(Settings->GetViewDistanceQuality(), 0, 4) : 2;
    return Catalog->CellSize * VisibleCellRadius * (0.85f + 0.075f * Quality);
}

void AGta4WorldStream::UpdateTiles(const FVector& Camera)
{
    TMap<FIntPoint, FTile> Desired;
    const float Radius = GetVisibleRadius();
#if PLATFORM_IOS
    const uint64 AvailableBytes = GetGta4IOSAvailableMemory();
    const FGta4StreamCell* DetailCell = nullptr;
    double NearestDetail = Catalog->CellSize * 1.5;
    for (const FGta4StreamCell& Cell : Catalog->Cells)
    {
        const double Distance = FVector::Dist2D(Camera, Cell.Origin);
        if (Distance < NearestDetail && !Cell.Detail.IsNull() && !Unavailable.Contains(Cell.Detail))
        {
            NearestDetail = Distance;
            DetailCell = &Cell;
        }
    }
    TSet<FIntPoint> DetailCells;
    if (DetailCell)
    {
        DetailCells.Add(DetailCell->Cell);
        // Opposite ends of a road can require each other to change LOD together.
        const double LinkRangeSquared = FMath::Square(Catalog->CellSize * 0.65);
        int32 PreviousCount;
        do
        {
            PreviousCount = DetailCells.Num();
            for (const FGta4SurfaceLink& Link : Catalog->SurfaceLinks)
            {
                if (DetailCells.Contains(Link.Parent) &&
                    FVector::DistSquared2D(Camera, Link.Anchor) < LinkRangeSquared)
                {
                    DetailCells.Add(Link.Child);
                }
            }
        } while (DetailCells.Num() != PreviousCount);
    }
#endif
    for (const FGta4StreamCell& Cell : Catalog->Cells)
    {
        const double Distance = FVector::Dist2D(Camera, Cell.Origin);
        if (Distance > Radius)
        {
            continue;
        }
        const FTile* Live = LiveTiles.Find(Cell.Cell);
#if PLATFORM_IOS
        const bool bCanShowDetail = DetailCells.Contains(Cell.Cell) &&
            (AvailableBytes >= 640ull * 1024 * 1024 || Pending.Contains(Cell.Detail) || GetReadyMesh(Cell.Detail));
#else
        // Request nearby detail immediately. Requiring a live overview first adds
        // a whole package load before the street meshes can start compiling.
        constexpr bool bCanShowDetail = true;
#endif
        const bool bDetail = bCanShowDetail && !Cell.Detail.IsNull() && !Unavailable.Contains(Cell.Detail) &&
            Distance < Catalog->CellSize * (Live && Live->bDetail ? 1.9 : 1.5);
        const FSoftObjectPath& Path = bDetail ? Cell.Detail : Cell.Overview;
        if (!Path.IsNull() && !Unavailable.Contains(Path))
        {
            Desired.Add(Cell.Cell, FTile{Path, Cell.Origin, bDetail});
        }
    }

    GuardSurfaceLinks(Camera, Desired);
    TSet<FSoftObjectPath> Needed;
    int32 Outstanding = 0;
    for (const auto& Pair : Desired)
    {
        Needed.Add(Pair.Value.Path);
    }
    for (auto It = Pending.CreateIterator(); It; ++It)
    {
        if (!Needed.Contains(It.Key()))
        {
            It.Value()->CancelHandle();
            It.RemoveCurrent();
        }
        else if (It.Value()->HasLoadCompleted())
        {
            if (!Cast<UStaticMesh>(It.Key().ResolveObject()))
            {
                UE_LOG(LogTemp, Error, TEXT("GTA4 could not load tile: %s"), *It.Key().ToString());
                Unavailable.Add(It.Key());
                It.RemoveCurrent();
                return;
            }
        }
        else
        {
            ++Outstanding;
        }
    }

    TArray<const FTile*> Loads;
    for (const auto& Pair : Desired)
    {
        if (!Pair.Value.Path.ResolveObject() && !Pending.Contains(Pair.Value.Path))
        {
            Loads.Add(&Pair.Value);
        }
    }
    Loads.Sort([&Camera](const FTile& A, const FTile& B)
    {
        return FVector::DistSquared2D(A.Origin, Camera) < FVector::DistSquared2D(B.Origin, Camera);
    });
#if PLATFORM_IOS
    const int32 LoadSlots = AvailableBytes >= 512ull * 1024 * 1024 ? 1 : 0;
#else
    constexpr int32 LoadSlots = 3;
#endif
    const int32 Count = FMath::Min(Loads.Num(), FMath::Max(0, LoadSlots - Outstanding));
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FSoftObjectPath& Path = Loads[Index]->Path;
        auto Handle = UAssetManager::GetStreamableManager().RequestAsyncLoad(Path);
        if (Handle)
        {
            Pending.Add(Path, MoveTemp(Handle));
        }
        else
        {
            Unavailable.Add(Path);
        }
    }

    CommitReadyGroups(Camera, Desired);
    for (const auto& Pair : LiveTiles)
    {
        Pending.Remove(Pair.Value.Path);
    }
}

void AGta4WorldStream::GuardSurfaceLinks(const FVector& Camera, TMap<FIntPoint, FTile>& Desired) const
{
    const double RangeSquared = FMath::Square(Catalog->CellSize * 0.65);
    bool bChanged;
    do
    {
        bChanged = false;
        for (const FGta4SurfaceLink& Link : Catalog->SurfaceLinks)
        {
            if (FVector::DistSquared2D(Camera, Link.Anchor) >= RangeSquared)
            {
                continue;
            }
            FTile* Parent = Desired.Find(Link.Parent);
            const FTile* Child = Desired.Find(Link.Child);
            if (!Parent || !Parent->bDetail || (Child && Child->bDetail))
            {
                continue;
            }
            const FGta4StreamCell* Cell = Catalog->Cells.FindByPredicate(
                [&Link](const FGta4StreamCell& Entry) { return Entry.Cell == Link.Parent; });
            if (Cell && !Cell->Overview.IsNull() && !Unavailable.Contains(Cell->Overview))
            {
                *Parent = FTile{Cell->Overview, Cell->Origin, false};
                bChanged = true;
            }
        }
    } while (bChanged);
}

void AGta4WorldStream::CommitReadyGroups(const FVector& Camera, const TMap<FIntPoint, FTile>& Desired)
{
    TSet<FIntPoint> Changed;
    for (const auto& Pair : Desired)
    {
        const FTile* Old = LiveTiles.Find(Pair.Key);
        if (!Old || Old->Path != Pair.Value.Path)
        {
            Changed.Add(Pair.Key);
        }
    }
    for (const auto& Pair : LiveTiles)
    {
        if (!Desired.Contains(Pair.Key))
        {
            Changed.Add(Pair.Key);
        }
    }
    if (Changed.IsEmpty())
    {
        return;
    }

    TMap<FIntPoint, TArray<FIntPoint>> Neighbors;
    const double RangeSquared = FMath::Square(Catalog->CellSize * 0.65);
    for (const FGta4SurfaceLink& Link : Catalog->SurfaceLinks)
    {
        if (Changed.Contains(Link.Parent) && Changed.Contains(Link.Child) &&
            FVector::DistSquared2D(Camera, Link.Anchor) < RangeSquared)
        {
            Neighbors.FindOrAdd(Link.Parent).AddUnique(Link.Child);
            Neighbors.FindOrAdd(Link.Child).AddUnique(Link.Parent);
        }
    }

    TMap<FIntPoint, FTile> Ready = LiveTiles;
    bool bAnyReady = false;
    while (!Changed.IsEmpty())
    {
        const FIntPoint First = *Changed.CreateConstIterator();
        Changed.Remove(First);
        TArray<FIntPoint> Group{First};
        bool bGroupReady = true;
        for (int32 Index = 0; Index < Group.Num(); ++Index)
        {
            const FIntPoint Cell = Group[Index];
            const FTile* Next = Desired.Find(Cell);
            bGroupReady &= !Next || GetReadyMesh(Next->Path) != nullptr;
            if (const auto* Adjacent = Neighbors.Find(Cell))
            {
                for (const FIntPoint& Neighbor : *Adjacent)
                {
                    if (Changed.Remove(Neighbor) > 0)
                    {
                        Group.Add(Neighbor);
                    }
                }
            }
        }
        if (!bGroupReady)
        {
            continue;
        }
        bAnyReady = true;
        for (const FIntPoint& Cell : Group)
        {
            if (const FTile* Next = Desired.Find(Cell))
            {
                Ready.Add(Cell, *Next);
            }
            else
            {
                Ready.Remove(Cell);
            }
        }
    }

    if (bAnyReady)
    {
        TryCommit(Ready);
    }
}

bool AGta4WorldStream::TryCommit(const TMap<FIntPoint, FTile>& Desired)
{
    for (const auto& Pair : Desired)
    {
        if (!GetReadyMesh(Pair.Value.Path))
        {
            return false;
        }
    }

    TMap<FIntPoint, AStaticMeshActor*> Replacements;
    for (const auto& Pair : Desired)
    {
        const FTile* Live = LiveTiles.Find(Pair.Key);
        if (Live && Live->Path == Pair.Value.Path)
        {
            continue;
        }

        AStaticMeshActor* Actor = GetWorld()->SpawnActor<AStaticMeshActor>(Pair.Value.Origin, FRotator::ZeroRotator);
        if (!Actor)
        {
            for (const auto& Spawned : Replacements)
            {
                Spawned.Value->Destroy();
            }
            return false;
        }
        UStaticMeshComponent* Component = Actor->GetStaticMeshComponent();
        Component->SetMobility(EComponentMobility::Movable);
        Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        UStaticMesh* Mesh = GetReadyMesh(Pair.Value.Path);
        if (Mesh->HasValidNaniteData() && Mesh->GetStaticMaterials().ContainsByPredicate([](const FStaticMaterial& Slot)
        {
            return Slot.MaterialInterface && !Nanite::IsSupportedBlendMode(*Slot.MaterialInterface);
        }))
        {
            Component->SetForceDisableNanite(true);
            UE_LOG(LogTemp, Display, TEXT("GTA4 tile %s uses standard mesh rendering for translucent materials"),
                *Mesh->GetName());
        }
        Component->SetStaticMesh(Mesh);
        Replacements.Add(Pair.Key, Actor);
    }

    bool bChanged = !Replacements.IsEmpty();
    for (auto It = LiveActors.CreateIterator(); It; ++It)
    {
        if (!Desired.Contains(It.Key()) || Replacements.Contains(It.Key()))
        {
            It.Value()->Destroy();
            It.RemoveCurrent();
            bChanged = true;
        }
    }
    for (const auto& Pair : Replacements)
    {
        LiveActors.Add(Pair.Key, Pair.Value);
        const FTile& Tile = Desired.FindChecked(Pair.Key);
        UE_LOG(LogTemp, Verbose, TEXT("GTA4 tile %d,%d visible: %s"), Pair.Key.X, Pair.Key.Y,
            Tile.bDetail ? TEXT("detail") : TEXT("overview"));
    }
    if (bChanged)
    {
        int32 DetailCount = 0;
        for (const auto& Pair : Desired)
        {
            DetailCount += Pair.Value.bDetail ? 1 : 0;
        }
        UE_LOG(LogTemp, Display, TEXT("GTA4 runtime tiles: %d visible, %d detail"), Desired.Num(), DetailCount);
    }
    LiveTiles = Desired;
    return true;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/SphereComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Gta4FlyCameraPawn.h"
#include "InputKeyEventArgs.h"
#include "Gta4GameViewport.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UnrealClient.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "UObject/GarbageCollection.h"

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FGta4StreamingFlightStep, TFunction<bool()>, Advance);
bool FGta4StreamingFlightStep::Update()
{
    return Advance();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4FlyCameraInputTest, "GTA4.Runtime.FlyCamera",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4FlyCameraInputTest::RunTest(const FString&)
{
    UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
    APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
    auto* Camera = Controller ? Cast<AGta4FlyCameraPawn>(Controller->GetPawn()) : nullptr;
    if (!TestNotNull(TEXT("Free-flight camera pawn"), Camera))
    {
        return false;
    }
    TestFalse(TEXT("Camera actor collision is disabled"), Camera->GetActorEnableCollision());
    TestEqual(TEXT("Camera movement root does not collide"), Camera->GetCollisionComponent()->GetCollisionEnabled(),
        ECollisionEnabled::NoCollision);
    TestNull(TEXT("Camera does not create the default sphere mesh"), Camera->GetMeshComponent());

    const auto SendKey = [](APlayerController* Player, const FKey& Key, EInputEvent Event)
    {
        Player->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, Key, Event, 0u));
    };
    SendKey(Controller, EKeys::E, IE_Pressed);
    TFunction<bool()> Advance = [
        this, View = TWeakObjectPtr(Camera), Player = TWeakObjectPtr(Controller),
        Start = Camera->GetActorLocation(), LastHeight = Camera->GetActorLocation().Z,
        SendKey, Phase = 0, At = FPlatformTime::Seconds()
    ]() mutable
    {
        if (!View.IsValid() || !Player.IsValid())
        {
            AddError(TEXT("Free-flight input test lost its camera"));
            return true;
        }
        const double Now = FPlatformTime::Seconds();
        if (Now - At < (Phase == 0 ? 0.8 : Phase == 1 ? 1.2 : 3.5))
        {
            return false;
        }
        const FVector Position = View->GetActorLocation();
        TestTrue(TEXT("Vertical flight leaves X and Y unchanged"), FVector::DistSquared2D(Start, Position) < 1.0);
        if (Phase == 0)
        {
            SendKey(Player.Get(), EKeys::E, IE_Released);
            TestTrue(TEXT("E raises the camera"), Position.Z > LastHeight + 100.0);
            SendKey(Player.Get(), EKeys::Q, IE_Pressed);
        }
        else if (Phase == 1)
        {
            SendKey(Player.Get(), EKeys::Q, IE_Released);
            TestTrue(TEXT("Q lowers the camera"), Position.Z < LastHeight - 100.0);
            View->GetMovementComponent()->StopMovementImmediately();
            View->SetActorLocation(FVector(Start.X, Start.Y, Start.Z - 1800.0), false, nullptr, ETeleportType::TeleportPhysics);
            SendKey(Player.Get(), EKeys::E, IE_Pressed);
        }
        else
        {
            SendKey(Player.Get(), EKeys::E, IE_Released);
            TestTrue(TEXT("E climbs past street level after starting underground"), Position.Z > Start.Z);
            UE_LOG(LogTemp, Display, TEXT("GTA4 free camera recovery: underground=%.0f street=%.0f after E=%.0f"),
                Start.Z - 1800.0, Start.Z, Position.Z);
            return true;
        }
        LastHeight = Position.Z;
        ++Phase;
        At = Now;
        return false;
    };
    ADD_LATENT_AUTOMATION_COMMAND(FGta4StreamingFlightStep(MoveTemp(Advance)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4StreamingFlightTest, "GTA4.Runtime.StreamingFlight",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4StreamingFlightTest::RunTest(const FString&)
{
    UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
    if (!TestNotNull(TEXT("Runtime world"), World))
    {
        return false;
    }
    AGta4WorldStream* Streamer = nullptr;
    for (TActorIterator<AGta4WorldStream> It(World); It; ++It)
    {
        Streamer = *It;
        break;
    }
    APawn* Pawn = World->GetFirstPlayerController() ? World->GetFirstPlayerController()->GetPawn() : nullptr;
    if (!TestNotNull(TEXT("Runtime streamer"), Streamer) || !TestNotNull(TEXT("Viewer pawn"), Pawn))
    {
        return false;
    }

    if (FParse::Param(FCommandLine::Get(), TEXT("Gta4TestRealtimePathTracing")))
    {
        const auto& Console = IConsoleManager::Get();
        const auto* Direct = Console.FindConsoleVariable(TEXT("r.SampledLighting.Direct"));
        const auto* Indirect = Console.FindConsoleVariable(TEXT("r.SampledLighting.Indirect"));
        const auto* Mode = Console.FindConsoleVariable(TEXT("r.SampledLighting.Indirect.Mode"));
        const auto* Accumulation = Console.FindConsoleVariable(TEXT("r.SampledLighting.AccumulationMode"));
        if (!TestTrue(TEXT("NvRTX ReSTIR PT and its realtime denoiser are active"),
            Direct && Direct->GetBool() && Indirect && Indirect->GetBool() && Mode && Mode->GetInt() == 2 &&
            Accumulation && !Accumulation->GetBool() && FModuleManager::Get().IsModuleLoaded(TEXT("NRD"))))
        {
            return false;
        }

        const auto* Bounces = Console.FindConsoleVariable(TEXT("r.SampledLighting.Indirect.MaxBounces"));
        const auto* Roulette = Console.FindConsoleVariable(TEXT("r.SampledLighting.Indirect.AggressiveRussianRoulette"));
        const auto* Candidates = Console.FindConsoleVariable(TEXT("r.SampledLighting.Indirect.ReSTIRPT.InitialCandidates"));
        if (!TestTrue(TEXT("ReSTIR PT retains first-bounce paths with the intended sampling budget"),
            Bounces && Bounces->GetInt() == 4 && Roulette && !Roulette->GetBool() &&
            Candidates && Candidates->GetInt() == 1))
        {
            return false;
        }

        FString Screenshot;
        if (!FParse::Param(FCommandLine::Get(), TEXT("Gta4NoMotionCapture")))
        {
            Screenshot = FPaths::ConvertRelativePathToFull(
                FPaths::ProjectSavedDir() / TEXT("Screenshots/RealtimePathTracingMotion.png"));
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(Screenshot), true);
            IFileManager::Get().Delete(*Screenshot, false, false, true);
        }
        APlayerController* Controller = World->GetFirstPlayerController();
        TFunction<bool()> Advance = [
            this, Stream = TWeakObjectPtr(Streamer), Viewer = TWeakObjectPtr(Pawn),
            CameraController = TWeakObjectPtr(Controller), Start = Pawn->GetActorLocation(),
            Travel = Pawn->GetActorForwardVector() * 6000.f, Look = Controller->GetControlRotation(),
            Deadline = FPlatformTime::Seconds() + 45.0, FlightStart = 0.0, Frames = 0, bCaptured = false, Screenshot
        ]() mutable
        {
            const double Now = FPlatformTime::Seconds();
            if (!Stream.IsValid() || !Viewer.IsValid() || !CameraController.IsValid() || Now > Deadline)
            {
                AddError(TEXT("Realtime path tracing flight did not finish in the loaded world"));
                return true;
            }
            if (Stream->LiveTiles.IsEmpty())
            {
                return false;
            }
            if (FlightStart == 0.0)
            {
                FlightStart = Now;
            }
            const double Elapsed = Now - FlightStart;
            const double Progress = FMath::Min(Elapsed / 7.0, 1.0);
            Viewer->SetActorLocation(Start + Travel * Progress, false, nullptr, ETeleportType::TeleportPhysics);
            CameraController->SetControlRotation(Look + FRotator(0, 40 * Progress, 0));
            ++Frames;
            if (Elapsed >= 3.0 && !bCaptured && !Screenshot.IsEmpty())
            {
                FScreenshotRequest::RequestScreenshot(Screenshot, false, false);
                bCaptured = true;
            }
            if (Progress < 1.0)
            {
                return false;
            }
            Viewer->SetActorLocation(Start, false, nullptr, ETeleportType::TeleportPhysics);
            CameraController->SetControlRotation(Look);
            TestTrue(TEXT("Realtime path tracing rendered multiple moving-camera frames"), Frames >= 20);
            if (!Screenshot.IsEmpty())
            {
                TestTrue(TEXT("Captured a frame during realtime path tracing motion"), IFileManager::Get().FileExists(*Screenshot));
            }
            UE_LOG(LogTemp, Display, TEXT("GTA4 ReSTIR PT flight: %d frames in %.2f s (%.1f FPS)"),
                Frames, Elapsed, Frames / Elapsed);
            return true;
        };
        ADD_LATENT_AUTOMATION_COMMAND(FGta4StreamingFlightStep(MoveTemp(Advance)));
        return true;
    }

    if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
    {
        const int32 OriginalQuality = Settings->GetViewDistanceQuality();
        Settings->SetViewDistanceQuality(0);
        const float LowRadius = Streamer->GetVisibleRadius();
        Settings->SetViewDistanceQuality(4);
        const float HighRadius = Streamer->GetVisibleRadius();
        Settings->SetViewDistanceQuality(OriginalQuality);
        TestTrue(TEXT("View distance quality expands native streaming radius"), HighRadius > LowRadius);
        UE_LOG(LogTemp, Display, TEXT("GTA4 view distance: low radius %.0fm, cinematic radius %.0fm"),
            LowRadius / 100.f, HighRadius / 100.f);
    }

    TFunction<bool()> Advance = [
        this, Stream = TWeakObjectPtr(Streamer), Viewer = TWeakObjectPtr(Pawn),
        Start = Pawn->GetActorLocation(), Phase = 0, PhaseStart = FPlatformTime::Seconds(),
        NearAsset = TWeakObjectPtr<UStaticMesh>(), FlySamples = 0
    ]() mutable
    {
        if (!Stream.IsValid() || !Viewer.IsValid())
        {
            AddError(TEXT("Streaming test lost its game world"));
            return true;
        }
        const double Elapsed = FPlatformTime::Seconds() - PhaseStart;
        const FIntPoint Focus(-3, 1);
        const AGta4WorldStream::FTile* FocusTile = Stream->LiveTiles.Find(Focus);
        const FVector Away(-240640, -76800, 18000);
        if (Elapsed > 65.0)
        {
            AddError(FString::Printf(TEXT("Streaming test timed out in phase %d"), Phase));
            return true;
        }

        if (Phase == 0 && FocusTile && FocusTile->bDetail)
        {
            NearAsset = GetReadyMesh(FocusTile->Path);
            TestTrue(TEXT("Near detail mesh loaded"), NearAsset.IsValid());
        }
        else if (Phase == 1)
        {
            ++FlySamples;
            const double Progress = FMath::Min(Elapsed / 7.0, 1.0);
            Viewer->SetActorLocation(FMath::Lerp(Start, Away, Progress), false, nullptr, ETeleportType::TeleportPhysics);
            if (Progress < 1.0)
            {
                return false;
            }
            TestTrue(TEXT("Continuous flight drove camera over multiple frames"), FlySamples >= 20);
            UE_LOG(LogTemp, Display, TEXT("GTA4 flight drove %d movement samples"), FlySamples);
        }
        else if (Phase == 2 && FocusTile && !FocusTile->bDetail)
        {
            UE_LOG(LogTemp, Display, TEXT("GTA4 flight verified detail to overview transition"));
            Viewer->SetActorLocation(FVector(420000, 420000, 30000), false, nullptr, ETeleportType::TeleportPhysics);
        }
        else if (Phase == 3 && Stream->LiveActors.IsEmpty() && Stream->Pending.IsEmpty())
        {
            CollectGarbage(RF_NoFlags, true);
            TestFalse(TEXT("Retired near detail mesh released after garbage collection"), NearAsset.IsValid());
            UE_LOG(LogTemp, Display, TEXT("GTA4 flight verified unload: no live tiles, no queued loads"));
            return true;
        }
        else
        {
            return false;
        }

        ++Phase;
        PhaseStart = FPlatformTime::Seconds();
        return false;
    };
    ADD_LATENT_AUTOMATION_COMMAND(FGta4StreamingFlightStep(MoveTemp(Advance)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4WeatherCaptureTest, "GTA4.Runtime.DetailedWeather",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4WeatherCaptureTest::RunTest(const FString&)
{
    auto* Client = GEngine ? Cast<UGta4GameViewport>(GEngine->GameViewport) : nullptr;
    if (!TestNotNull(TEXT("Runtime viewport"), Client) || !Client->GetWorld())
    {
        return false;
    }
    TActorIterator<AGta4WorldStream> It(Client->GetWorld());
    if (!It)
    {
        AddError(TEXT("Weather test requires the Jersey streaming world"));
        return false;
    }
    TActorIterator<AGta4Environment> Environment(Client->GetWorld());
    if (!Environment || !TestNotNull(TEXT("Weather surface parameters"), Environment->SurfaceParameters.Get()))
    {
        AddError(TEXT("Weather test requires a bound asphalt parameter collection"));
        return false;
    }

    const FSoftObjectPath Asphalt(TEXT("/Game/Gta4World/detail_n3_1_neutral_decal_material_pilot/Textures/T_7d6031597fd5ed6b70ed.T_7d6031597fd5ed6b70ed"));
    const FString Directory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Gta4JerseyMaterialPilot"));
    TFunction<bool()> Advance = [
        this, Stream = TWeakObjectPtr<AGta4WorldStream>(*It), Viewport = TWeakObjectPtr(Client),
        SurfaceParameters = TWeakObjectPtr(Environment->SurfaceParameters.Get()),
        Cloud = TWeakObjectPtr(Environment->RainCloud.Get()),
        Asphalt, Directory, Phase = 0, At = FPlatformTime::Seconds(), File = FString(),
        bPrimedAsphalt = false
    ]() mutable
    {
        if (!Stream.IsValid() || !Viewport.IsValid())
        {
            AddError(TEXT("Weather test lost its game world"));
            return true;
        }
        const double Now = FPlatformTime::Seconds();
        if (Now - At > 100.0)
        {
            AddError(FString::Printf(TEXT("Timed out in weather capture phase %d"), Phase));
            return true;
        }
        if (Phase == 0)
        {
            const AGta4WorldStream::FTile* Tile = Stream->LiveTiles.Find(FIntPoint(-3, 1));
            UTexture2D* Texture = Cast<UTexture2D>(Asphalt.ResolveObject());
            if (Texture && !bPrimedAsphalt)
            {
                Texture->SetForceMipLevelsToBeResident(120.f);
                bPrimedAsphalt = true;
                UE_LOG(LogTemp, Display, TEXT("GTA4 weather capture prewarming asphalt: %d/%d mips"),
                    Texture->GetNumResidentMips(), Texture->GetNumMips());
            }
            if (!Tile || !Tile->bDetail || !Texture || Texture->GetNumResidentMips() < Texture->GetNumMips())
            {
                return false;
            }
            UE_LOG(LogTemp, Display, TEXT("GTA4 weather capture ready: detail present, asphalt resident mips=%d/%d"),
                Texture->GetNumResidentMips(), Texture->GetNumMips());
            Viewport->SetEnvironment(1, 12);
        }
        else if (Phase == 1 || Phase == 3 || Phase == 5 || Phase == 7)
        {
            if (Now - At < 4.0)
            {
                return false;
            }
            const AGta4WorldStream::FTile* Tile = Stream->LiveTiles.Find(FIntPoint(-3, 1));
            UTexture2D* Texture = Cast<UTexture2D>(Asphalt.ResolveObject());
            if (!Tile || !Tile->bDetail || !Texture || Texture->GetNumResidentMips() < Texture->GetNumMips())
            {
                return false;
            }
            float Wetness = -1.0f;
            if (auto* Parameters = SurfaceParameters.Get())
            {
                Viewport->GetWorld()->GetParameterCollectionInstance(Parameters)->GetScalarParameterValue(TEXT("Wetness"), Wetness);
            }
            TestEqual(TEXT("Asphalt wetness follows weather"), Wetness, Phase == 5 ? 0.85f : 0.0f);
            if (TestNotNull(TEXT("Rain cloud layer"), Cloud.Get()))
            {
                TestEqual(TEXT("Rain cloud visibility follows weather"), Cloud->IsVisible(), Phase == 5);
            }
            UE_LOG(LogTemp, Display, TEXT("GTA4 asphalt wetness phase %d: %.2f"), Phase, Wetness);
            const TCHAR* Label = Phase == 1 ? TEXT("ExtraSunnyNoon") : Phase == 3 ? TEXT("FoggyMorning") :
                Phase == 5 ? TEXT("RainMorning") : TEXT("SunnyRestored");
            File = Directory / FString::Printf(TEXT("JerseyDetailedWeather-%s-%s.png"),
                Label, *FGuid::NewGuid().ToString(EGuidFormats::Digits));
            FScreenshotRequest::RequestScreenshot(File, false, false);
        }
        else if (!IFileManager::Get().FileExists(*File))
        {
            return false;
        }
        else
        {
            UE_LOG(LogTemp, Display, TEXT("GTA4 detailed weather screenshot: %s"), *File);
            if (Phase == 8)
            {
                return true;
            }
            Viewport->SetEnvironment(Phase == 2 ? 7 : Phase == 4 ? 5 : 1, Phase == 6 ? 12 : 8);
        }
        ++Phase;
        At = Now;
        return false;
    };
    ADD_LATENT_AUTOMATION_COMMAND(FGta4StreamingFlightStep(MoveTemp(Advance)));
    return true;
}
#endif
