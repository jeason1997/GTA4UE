#include "Gta4GameViewport.h"

#if PLATFORM_IOS
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformFileManager.h"
#include "IPlatformFilePak.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSafeZone.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

FString GetGta4IOSDocumentsDirectory();

#define LOCTEXT_NAMESPACE "Gta4Mobile"

namespace
{
constexpr TCHAR MapPackage[] = TEXT("/Game/Maps/JerseyStreamingPilot");
constexpr TCHAR MapPack[] = TEXT("GTA4-Map-v2/gta4-map-v2");
}

void UGta4GameViewport::CreateMobileControls()
{
    const auto ButtonHeight = [this]() -> FOptionalSize
    {
        const FVector2D Size = MobileControls ? MobileControls->GetCachedGeometry().GetLocalSize() : FVector2D::ZeroVector;
        return FMath::Max(58.0, FMath::Min(Size.X, Size.Y) * 0.16);
    };
    const auto ButtonWidth = [ButtonHeight]() -> FOptionalSize
    {
        return ButtonHeight().Get() * 1.45f;
    };
    const auto ButtonFont = [ButtonHeight]()
    {
        return FCoreStyle::GetDefaultFontStyle("Bold", FMath::RoundToInt(ButtonHeight().Get() * 0.35f));
    };
    ImportStatus = LOCTEXT("ImportInstructions",
        "在「文件 → 我的 iPhone → GTA4UE」中复制整个 GTA4-Map-v2 文件夹，复制完成后会自动加载。");
    MobileControls = SNew(SSafeZone)
        .HAlign(HAlign_Fill).VAlign(VAlign_Fill)
        [
            SNew(SOverlay)
            + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(18)
            [
                SNew(STextBlock).Font_Lambda(ButtonFont)
                .Visibility_Lambda([this]
                {
                    return bShowFrameRate && AverageFrameSeconds > 0.0f && !GraphicsMenu
                        ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
                })
                .Text_Lambda([this]
                {
                    return AverageFrameSeconds > 0.0f
                        ? FText::Format(LOCTEXT("FPS", "{0} FPS"), FMath::RoundToInt(1.0f / AverageFrameSeconds))
                        : FText::GetEmpty();
                })
                .ShadowOffset(FVector2D(1, 1)).ShadowColorAndOpacity(FLinearColor::Black)
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                SNew(SBox).WidthOverride(370.f)
                .Visibility_Lambda([this]
                {
                    return !GraphicsMenu && !bMobileMapMounted ? EVisibility::Visible : EVisibility::Collapsed;
                })
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 16)
                    [
                        SNew(STextBlock).AutoWrapText(true).Justification(ETextJustify::Center)
                        .Text_Lambda([this] { return ImportStatus; })
                    ]
                    + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
                    [
                        SNew(SButton).ContentPadding(FMargin(24, 12)).Text(LOCTEXT("RetryMap", "重试加载"))
                        .Visibility_Lambda([this] { return bMobileMapMountAttempted ? EVisibility::Visible : EVisibility::Collapsed; })
                        .OnClicked_Lambda([this]
                        {
                            bMobileMapMountAttempted = false;
                            NextMobileMapCheck = 0.0;
                            return FReply::Handled();
                        })
                    ]
                ]
            ]
            + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(18)
            [
                SNew(SBox).WidthOverride_Lambda(ButtonWidth).HeightOverride_Lambda(ButtonHeight)
                .Visibility_Lambda([this] { return GraphicsMenu ? EVisibility::Collapsed : EVisibility::Visible; })
                [
                    SNew(SButton).HAlign(HAlign_Center).VAlign(VAlign_Center)
                    .TouchMethod(EButtonTouchMethod::DownAndUp)
                    .OnClicked_Lambda([this]
                    {
                        MoveTouch.Reset();
                        LookTouch.Reset();
                        MoveInput = FVector2D::ZeroVector;
                        bAscending = bDescending = false;
                        ToggleGraphicsMenu();
                        return FReply::Handled();
                    })
                    [SNew(STextBlock).Font_Lambda(ButtonFont).Text(LOCTEXT("Settings", "设置"))]
                ]
            ]
            + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(18)
            [
                SNew(SVerticalBox)
                .Visibility_Lambda([this]
                {
                    return bMobileMapMounted && !GraphicsMenu ? EVisibility::Visible : EVisibility::Collapsed;
                })
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 12)
                [
                    SNew(SBox).WidthOverride_Lambda(ButtonWidth).HeightOverride_Lambda(ButtonHeight)
                    [
                        SNew(SButton).HAlign(HAlign_Center).VAlign(VAlign_Center)
                        .TouchMethod(EButtonTouchMethod::DownAndUp)
                        .OnPressed_Lambda([this] { bAscending = true; })
                        .OnReleased_Lambda([this] { bAscending = false; })
                        [SNew(STextBlock).Font_Lambda(ButtonFont).Text(LOCTEXT("Ascend", "上升"))]
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SBox).WidthOverride_Lambda(ButtonWidth).HeightOverride_Lambda(ButtonHeight)
                    [
                        SNew(SButton).HAlign(HAlign_Center).VAlign(VAlign_Center)
                        .TouchMethod(EButtonTouchMethod::DownAndUp)
                        .OnPressed_Lambda([this] { bDescending = true; })
                        .OnReleased_Lambda([this] { bDescending = false; })
                        [SNew(STextBlock).Font_Lambda(ButtonFont).Text(LOCTEXT("Descend", "下降"))]
                    ]
                ]
            ]
        ];
    AddViewportWidgetContent(MobileControls.ToSharedRef(), 50);
}

void UGta4GameViewport::TryOpenMobileMap()
{
    FPlatformFileManager& Files = FPlatformFileManager::Get();
    const FString Stem = FPaths::Combine(GetGta4IOSDocumentsDirectory(), MapPack);
    const FString PakPath = Stem + TEXT(".pak");
    FString SizeManifest;
    TArray<FString> Sizes;
    if (FFileHelper::LoadFileToString(SizeManifest, *(Stem + TEXT(".sizes"))))
    {
        SizeManifest.ParseIntoArrayLines(Sizes);
    }
    const TCHAR* Extensions[] = { TEXT(".pak"), TEXT(".utoc"), TEXT(".ucas") };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Extensions); ++Index)
    {
        int64 ExpectedSize = 0;
        if (!Sizes.IsValidIndex(Index) || !LexTryParseString(ExpectedSize, *Sizes[Index]) ||
            ExpectedSize <= 0 || Files.GetPlatformFile().FileSize(*(Stem + Extensions[Index])) != ExpectedSize)
        {
            ImportStatus = LOCTEXT("IncompleteMap",
                "等待地图包。请在「文件 → 我的 iPhone → GTA4UE」中复制整个 GTA4-Map-v2 文件夹。");
            return;
        }
    }
    bMobileMapMountAttempted = true;
    auto* Pak = static_cast<FPakPlatformFile*>(Files.FindPlatformFile(TEXT("PakFile")));
    FIoStatus IoStatus;
    FPakMountArgs Args;
    Args.PakFilename = *PakPath;
    const bool bMounted = Pak && Pak->Mount(Args, &IoStatus);
    if (!bMounted || !IoStatus.IsOk() || !FPackageName::DoesPackageExist(MapPackage))
    {
        if (bMounted)
        {
            Pak->Unmount(*PakPath);
        }
        ImportStatus = LOCTEXT("InvalidMap", "地图包无法读取。请重新复制与此版本配套的地图包。");
        return;
    }
    bMobileMapMounted = true;
    UGameplayStatics::OpenLevel(this, FName(MapPackage));
}

bool UGta4GameViewport::InputTouch(FViewport* InViewport, const FTouchId TouchId,
    ETouchType::Type Type, const FVector2D& TouchLocation, float Force, uint64 Timestamp)
{
    if (GraphicsMenu || !bMobileMapMounted || !InViewport)
    {
        return Super::InputTouch(InViewport, TouchId, Type, TouchLocation, Force, Timestamp);
    }
    const FIntPoint Size = InViewport->GetSizeXY();
    if (Type == ETouchType::Began)
    {
        if (TouchLocation.X < Size.X * 0.5 && !MoveTouch.IsSet())
        {
            MoveTouch = TouchId;
            MoveOrigin = TouchLocation;
        }
        else if (TouchLocation.X >= Size.X * 0.5 && !LookTouch.IsSet())
        {
            LookTouch = TouchId;
            LookPrevious = TouchLocation;
        }
    }
    else if (MoveTouch.IsSet() && MoveTouch.GetValue() == TouchId)
    {
        if (Type == ETouchType::Ended)
        {
            MoveTouch.Reset();
            MoveInput = FVector2D::ZeroVector;
        }
        else
        {
            MoveInput = ((TouchLocation - MoveOrigin) / FMath::Max(1.0, Size.Y * 0.13)).GetClampedToMaxSize(1.0);
        }
    }
    else if (LookTouch.IsSet() && LookTouch.GetValue() == TouchId)
    {
        if (Type == ETouchType::Ended)
        {
            LookTouch.Reset();
        }
        else if (APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
        {
            const FVector2D Delta = (TouchLocation - LookPrevious) * (110.0 / FMath::Max(1, Size.Y));
            FRotator Rotation = Controller->GetControlRotation();
            Rotation.Yaw += Delta.X;
            Rotation.Pitch = FMath::Clamp(FRotator::NormalizeAxis(Rotation.Pitch) - Delta.Y, -89.0, 89.0);
            Controller->SetControlRotation(Rotation);
            LookPrevious = TouchLocation;
        }
    }
    return true;
}

void UGta4GameViewport::TickMobileMovement()
{
    UWorld* World = GetWorld();
    APlayerController* Controller = World && !GraphicsMenu ? World->GetFirstPlayerController() : nullptr;
    APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
    if (Pawn && bMobileMapMounted)
    {
        const FRotator Heading(0, Controller->GetControlRotation().Yaw, 0);
        Pawn->AddMovementInput(Heading.Vector(), -MoveInput.Y);
        Pawn->AddMovementInput(Heading.RotateVector(FVector::RightVector), MoveInput.X);
        Pawn->AddMovementInput(FVector::UpVector, int32(bAscending) - int32(bDescending));
    }
}

#undef LOCTEXT_NAMESPACE
#endif
