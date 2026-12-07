#include "Gta4GameViewport.h"
#include "Gta4Environment.h"
#include "EngineUtils.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "InputKeyEventArgs.h"
#include "RenderUtils.h"
#include "Widgets/SCompoundWidget.h"
#include "Styling/CoreStyle.h"
#include "GameFramework/GameUserSettings.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Misc/ConfigCacheIni.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif
#include "Modules/ModuleManager.h"
#include "RHI.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, Gta4RuntimeViewer)

namespace
{
struct FOption
{
    const TCHAR* Key;
    const TCHAR* Label;
    TArray<int32> Values;
    int32 Default;
    TArray<FString> Labels;
};

const TArray<FOption> Options = {
    {TEXT("Mode"), TEXT("Rendering"), {0, 1, 2, 3}, 1, {TEXT("Raster"), TEXT("Software Lumen"), TEXT("Hardware Lumen"), TEXT("Path tracing")}},
    {TEXT("Shadows"), TEXT("Shadows"), {0, 1, 2}, 1, {TEXT("Off"), TEXT("Raster"), TEXT("Ray traced")}},
    {TEXT("Window"), TEXT("Window mode"), {0, 1, 2}, 1, {TEXT("Fullscreen"), TEXT("Borderless"), TEXT("Windowed")}},
    {TEXT("Resolution"), TEXT("Resolution"), {720, 900, 1080, 1440, 2160}, 1080, {TEXT("1280 x 720"), TEXT("1600 x 900"), TEXT("1920 x 1080"), TEXT("2560 x 1440"), TEXT("3840 x 2160")}},
    {TEXT("Scale"), TEXT("Render scale (%)"), {50, 67, 75, 85, 100}, 100},
    {TEXT("VSync"), TEXT("VSync"), {0, 1}, 0, {TEXT("Off"), TEXT("On")}},
    {TEXT("FPS"), TEXT("Frame-rate limit"), {0, 30, 60, 90, 120, 144, 165, 240}, 0, {TEXT("Unlimited")}},
    {TEXT("AA"), TEXT("Anti-aliasing"), {0, 1, 2, 4}, 4, {TEXT("Off"), TEXT("FXAA"), TEXT("TAA"), TEXT("TSR")}},
    {TEXT("ViewDistance"), TEXT("View distance quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("ShadowQuality"), TEXT("Shadow quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("TextureQuality"), TEXT("Texture quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("EffectsQuality"), TEXT("Effects quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("GIQuality"), TEXT("Global illumination quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("ReflectionQuality"), TEXT("Reflection quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("PostQuality"), TEXT("Post-processing quality"), {0, 1, 2, 3, 4}, 2},
    {TEXT("AO"), TEXT("Ambient occlusion"), {0, 1}, 1, {TEXT("Off"), TEXT("On")}},
    {TEXT("Reflections"), TEXT("Reflections"), {0, 1}, 1, {TEXT("Off"), TEXT("On")}},
    {TEXT("Bloom"), TEXT("Bloom quality"), {0, 1, 3, 5}, 3},
    {TEXT("LensFlare"), TEXT("Lens flare"), {0, 1, 2, 3}, 0},
    {TEXT("MotionBlur"), TEXT("Motion blur"), {0, 1, 2, 3, 4}, 0},
    {TEXT("DOF"), TEXT("Depth of field"), {0, 1, 2, 3, 4}, 2},
    {TEXT("Fog"), TEXT("Volumetric fog"), {0, 1}, 1, {TEXT("Off"), TEXT("On")}},
    {TEXT("Samples"), TEXT("Path-tracing samples"), {32, 96, 256, 512, 1024}, 96},
    {TEXT("Denoise"), TEXT("Path-tracing denoising"), {0, 1}, 1, {TEXT("Off"), TEXT("On")}},
    {TEXT("Weather"), TEXT("Weather lighting"), {0, 1, 2, 3, 4, 5, 6, 7, 8}, 0,
        {TEXT("Fixed daylight"), TEXT("Extra sunny"), TEXT("Sunny"), TEXT("Sunny / windy"),
         TEXT("Cloudy"), TEXT("Rain"), TEXT("Drizzle"), TEXT("Foggy"), TEXT("Thunderstorm")}},
    {TEXT("Hour"), TEXT("Time of day"), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23}, 12},
};

constexpr const TCHAR* Section = TEXT("GTAIV.Graphics");

FString GraphicsSettingsFilename()
{
#if WITH_DEV_AUTOMATION_TESTS
    FString IsolatedSettings;
    if (FParse::Value(FCommandLine::Get(), TEXT("Gta4GraphicsTestIni="), IsolatedSettings) &&
        IsolatedSettings.EndsWith(TEXT("Gta4GraphicsTest.ini")))
    {
        return IsolatedSettings;
    }
#endif
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"), TEXT("Gta4RuntimeGraphics.ini"));
}

void SetCVar(const TCHAR* Name, int32 Value)
{
    if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
    {
        Variable->Set(Value, ECVF_SetByGameOverride);
    }
}
}

class FGta4GraphicsState
{
public:
    TMap<FString, int32> Draft;
    FText Status;

    void Load()
    {
        FConfigFile LocalSettings;
        LocalSettings.Read(GraphicsSettingsFilename());
        for (const FOption& Option : Options)
        {
            int32 Value = Option.Default;
            LocalSettings.GetInt(Section, Option.Key, Value);
            Draft.Add(Option.Key, Option.Values.Contains(Value) ? Value : Option.Default);
        }
        Status = FText::GetEmpty();
    }

    void Reset()
    {
        for (const FOption& Option : Options)
        {
            Draft.Add(Option.Key, Option.Default);
        }
    }

    int32 Get(const TCHAR* Key) const { return Draft.FindChecked(Key); }

    bool IsPreviewingVideo() const { return VideoDeadline > 0; }

    FIntPoint RequestedResolution() const
    {
        const int32 Height = Get(TEXT("Resolution"));
        return FIntPoint(FMath::RoundToInt(Height * (16.0 / 9.0)), Height);
    }

    void RequestApply(UGta4GameViewport& Viewport)
    {
        UGameUserSettings* Settings = GEngine->GetGameUserSettings();
        const bool bCanPreview = Settings && Viewport.GetWorld() &&
            Viewport.GetWorld()->WorldType != EWorldType::PIE;
        const EWindowMode::Type Mode = static_cast<EWindowMode::Type>(Get(TEXT("Window")));
        if (bCanPreview && (RequestedResolution() != Settings->GetScreenResolution() ||
            Mode != Settings->GetFullscreenMode()))
        {
            PreviousResolution = Settings->GetScreenResolution();
            PreviousWindowMode = Settings->GetFullscreenMode();
            Settings->SetScreenResolution(RequestedResolution());
            Settings->SetFullscreenMode(Mode);
            Settings->ApplyResolutionSettings(false);
            VideoDeadline = FPlatformTime::Seconds() + 15.0;
            return;
        }
        Apply(Viewport, true);
    }

    void EndVideoPreview(UGta4GameViewport& Viewport, bool bKeep)
    {
        if (!IsPreviewingVideo())
        {
            return;
        }
        VideoDeadline = 0;
        if (bKeep)
        {
            Apply(Viewport, true);
            return;
        }

        if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
        {
            Settings->SetScreenResolution(PreviousResolution);
            Settings->SetFullscreenMode(PreviousWindowMode);
            Settings->ApplyResolutionSettings(false);
        }
        Status = FText::FromString(TEXT("Display change reverted."));
    }

    void UpdateVideoPreview(UGta4GameViewport& Viewport, double Now)
    {
        if (IsPreviewingVideo() && Now >= VideoDeadline)
        {
            EndVideoPreview(Viewport, false);
        }
    }

    FText CurrentStatus() const
    {
        if (IsPreviewingVideo())
        {
            return FText::Format(NSLOCTEXT("GTA4Graphics", "VideoCountdown",
                "Keep the new display settings? Reverting in {0} s."),
                FMath::Max(0, FMath::CeilToInt(VideoDeadline - FPlatformTime::Seconds())));
        }
        return Status;
    }

    void Apply(UGta4GameViewport& Viewport, bool Save)
    {
        const bool InEditor = Viewport.GetWorld() && Viewport.GetWorld()->WorldType == EWorldType::PIE;
        if (UGameUserSettings* Settings = GEngine->GetGameUserSettings())
        {
            Settings->SetVSyncEnabled(Get(TEXT("VSync")) != 0);
            Settings->SetFrameRateLimit(Get(TEXT("FPS")));
            Settings->SetResolutionScaleValueEx(Get(TEXT("Scale")));
            Settings->SetViewDistanceQuality(Get(TEXT("ViewDistance")));
            Settings->SetShadowQuality(Get(TEXT("ShadowQuality")));
            Settings->SetTextureQuality(Get(TEXT("TextureQuality")));
            Settings->SetVisualEffectQuality(Get(TEXT("EffectsQuality")));
            Settings->SetGlobalIlluminationQuality(Get(TEXT("GIQuality")));
            Settings->SetReflectionQuality(Get(TEXT("ReflectionQuality")));
            Settings->SetPostProcessingQuality(Get(TEXT("PostQuality")));
            if (!InEditor && Save)
            {
                Settings->SetScreenResolution(RequestedResolution());
                Settings->SetFullscreenMode(static_cast<EWindowMode::Type>(Get(TEXT("Window"))));
                Settings->ApplyResolutionSettings(false);
                Settings->ConfirmVideoMode();
            }
            Settings->ApplyNonResolutionSettings();
            if (Save && !GraphicsSettingsFilename().EndsWith(TEXT("Gta4GraphicsTest.ini")))
            {
                Settings->SaveSettings();
            }
        }

        Viewport.SetEnvironment(Get(TEXT("Weather")), Get(TEXT("Hour")));
        int32 Mode = Get(TEXT("Mode"));
        int32 Shadows = Get(TEXT("Shadows"));
        const IConsoleVariable* PathTracing = IConsoleManager::Get().FindConsoleVariable(TEXT("r.PathTracing"));
        const bool bRayTracing = GRHISupportsRayTracing && IsRayTracingEnabled();
        const bool bMissingSupport = ((Mode >= 2 || Shadows == 2) && !bRayTracing)
            || (Mode == 3 && (!PathTracing || PathTracing->GetInt() == 0));
        if (bMissingSupport)
        {
            Mode = Mode >= 2 ? 1 : Mode;
            Shadows = Shadows == 2 ? 1 : Shadows;
        }
        Viewport.GetEngineShowFlags()->SetPathTracing(Mode == 3);
        Viewport.GetEngineShowFlags()->SetDynamicShadows(Shadows != 0);
        SetCVar(TEXT("r.DynamicGlobalIlluminationMethod"), Mode == 0 ? 0 : 1);
        SetCVar(TEXT("r.ReflectionMethod"), Get(TEXT("Reflections")) ? (Mode == 0 ? 2 : 1) : 0);
        SetCVar(TEXT("r.Lumen.HardwareRayTracing"), Mode == 2);
        SetCVar(TEXT("r.RayTracing.Shadows"), Shadows == 2);
        SetCVar(TEXT("r.Lumen.ScreenProbeGather.ShortRangeAO"), Get(TEXT("AO")));
        SetCVar(TEXT("r.AmbientOcclusionLevels"), Get(TEXT("AO")) ? -1 : 0);
        SetCVar(TEXT("r.AntiAliasingMethod"), Get(TEXT("AA")));
        SetCVar(TEXT("r.BloomQuality"), Get(TEXT("Bloom")));
        SetCVar(TEXT("r.LensFlareQuality"), Get(TEXT("LensFlare")));
        SetCVar(TEXT("r.MotionBlurQuality"), Get(TEXT("MotionBlur")));
        SetCVar(TEXT("r.DepthOfFieldQuality"), Get(TEXT("DOF")));
        SetCVar(TEXT("r.VolumetricFog"), Get(TEXT("Fog")));
        SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), Get(TEXT("Samples")));
        SetCVar(TEXT("r.PathTracing.Denoiser"), Get(TEXT("Denoise")));
        if (Save)
        {
            const FString Filename = GraphicsSettingsFilename();
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
            FString Contents = FString::Printf(TEXT("[%s]\n"), Section);
            for (const FOption& Option : Options)
            {
                Contents += FString::Printf(TEXT("%s=%d\n"), Option.Key, Get(Option.Key));
            }
            const FString Temporary = Filename + TEXT(".tmp");
            if (!FFileHelper::SaveStringToFile(Contents, *Temporary) ||
                !IFileManager::Get().Move(*Filename, *Temporary))
            {
                Status = FText::FromString(TEXT("Applied for this session. Could not save settings."));
                return;
            }
        }

        Status = bMissingSupport
            ? FText::FromString(TEXT("Ray tracing needs a supported GPU and an engine restart with ray tracing enabled. Using a compatible mode for this session."))
            : InEditor
                ? FText::FromString(TEXT("Applied. Window mode and resolution are saved for a standalone session."))
                : FText::FromString(TEXT("Applied and saved locally."));
    }

private:
    FIntPoint PreviousResolution = FIntPoint::ZeroValue;
    EWindowMode::Type PreviousWindowMode = EWindowMode::Windowed;
    double VideoDeadline = 0;
};

class SGta4GraphicsMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SGta4GraphicsMenu) {}
        SLATE_ARGUMENT(TSharedPtr<FGta4GraphicsState>, State)
        SLATE_ARGUMENT(TWeakObjectPtr<UGta4GameViewport>, Viewport)
        SLATE_EVENT(FSimpleDelegate, OnClose)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        State = Args._State;
        Viewport = Args._Viewport;
        OnClose = Args._OnClose;
        TSharedRef<SHorizontalBox> Tabs = SNew(SHorizontalBox);
        TSharedRef<SWidgetSwitcher> Pages = SNew(SWidgetSwitcher)
            .IsEnabled_Lambda([this] { return !State->IsPreviewingVideo(); });
        Tabs->SetEnabled(TAttribute<bool>::CreateLambda([this] { return !State->IsPreviewingVideo(); }));
        const TCHAR* Titles[] = {TEXT("Display"), TEXT("Quality"), TEXT("Rendering"), TEXT("Effects"), TEXT("Environment")};
        const TArray<TArray<int32>> Sections = {
            {2, 3, 4, 5, 6, 7}, {8, 9, 10, 11, 12, 13, 14},
            {0, 1, 15, 16, 22, 23}, {17, 18, 19, 20, 21}, {24, 25}
        };
        for (int32 Page = 0; Page < UE_ARRAY_COUNT(Titles); ++Page)
        {
            Tabs->AddSlot().FillWidth(1).Padding(0, 0, 6, 0)
            [
                SNew(SButton)
                .ContentPadding(FMargin(12, 8))
                .ButtonColorAndOpacity_Lambda([this, Page]
                {
                    return ActiveTab == Page
                        ? FLinearColor(0.12f, 0.48f, 0.78f)
                        : FLinearColor(0.11f, 0.17f, 0.25f);
                })
                .Text(FText::FromString(Titles[Page]))
                .OnClicked_Lambda([this, Page, Pages]
                {
                    ActiveTab = Page;
                    Pages->SetActiveWidgetIndex(Page);
                    return FReply::Handled();
                })
            ];

            TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
            for (int32 Index : Sections[Page])
            {
                Rows->AddSlot().AutoHeight().Padding(0, 3)[BuildRow(Options[Index])];
            }
            Pages->AddSlot()[SNew(SScrollBox) + SScrollBox::Slot()[Rows]];
        }
        ChildSlot
        [
            SNew(SBorder).Padding(24)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(0.008f, 0.012f, 0.02f, 0.63f))
            .HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                SNew(SBorder).Padding(24)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.025f, 0.038f, 0.065f, 1.0f))
                [
                  SNew(SBox).WidthOverride(700).HeightOverride(534)
                  [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 12)
                    [ SNew(STextBlock).Text(FText::FromString(TEXT("Graphics Settings")))
                        .Font(FCoreStyle::GetDefaultFontStyle("Bold", 26)) ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 14)
                    [ Tabs ]
                    + SVerticalBox::Slot().FillHeight(1)
                    [ Pages ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0, 12)
                    [ SNew(STextBlock).AutoWrapText(true).Text_Lambda([this] { return State->CurrentStatus(); }) ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().FillWidth(1)
                        [ SNew(SButton).Text(FText::FromString(TEXT("Defaults")))
                            .IsEnabled_Lambda([this] { return !State->IsPreviewingVideo(); }).OnClicked_Lambda([this]
                            { State->Reset(); State->Status = FText::FromString(TEXT("Defaults ready to apply")); return FReply::Handled(); }) ]
                        + SHorizontalBox::Slot().FillWidth(1).Padding(8, 0)
                        [ SNew(SButton).ButtonColorAndOpacity(FLinearColor(0.12f, 0.48f, 0.78f))
                            .Text_Lambda([this] { return FText::FromString(State->IsPreviewingVideo() ? TEXT("Keep") : TEXT("Apply")); })
                            .OnClicked_Lambda([this]
                            {
                                if (auto* Client = Viewport.Get())
                                {
                                    if (State->IsPreviewingVideo())
                                    {
                                        State->EndVideoPreview(*Client, true);
                                    }
                                    else
                                    {
                                        State->RequestApply(*Client);
                                    }
                                }
                                return FReply::Handled();
                            }) ]
                        + SHorizontalBox::Slot().FillWidth(1)
                        [ SNew(SButton)
                            .Text_Lambda([this] { return FText::FromString(State->IsPreviewingVideo() ? TEXT("Revert") : TEXT("Back")); })
                            .OnClicked_Lambda([this] { CloseOrRevert(); return FReply::Handled(); }) ]
                    ]
                  ]
                ]
            ]
        ];
    }

    void Tick(const FGeometry& Geometry, const double Now, const float DeltaTime) override
    {
        SCompoundWidget::Tick(Geometry, Now, DeltaTime);
        if (auto* Client = Viewport.Get())
        {
            State->UpdateVideoPreview(*Client, FPlatformTime::Seconds());
        }
    }

    bool SupportsKeyboardFocus() const override { return true; }
    FReply OnPreviewKeyDown(const FGeometry&, const FKeyEvent& Event) override
    {
        if (Event.GetKey() == EKeys::Escape)
        {
            CloseOrRevert();
            return FReply::Handled();
        }
        return FReply::Unhandled();
    }

private:
    void CloseOrRevert()
    {
        if (State->IsPreviewingVideo())
        {
            if (auto* Client = Viewport.Get())
            {
                State->EndVideoPreview(*Client, false);
            }
            return;
        }
        OnClose.ExecuteIfBound();
    }

    FText ValueLabel(const FOption& Option, int32 Value) const
    {
        const int32 Index = Option.Values.IndexOfByKey(Value);
        if (Option.Labels.IsValidIndex(Index))
        {
            return FText::FromString(Option.Labels[Index]);
        }
        if (FCString::Strstr(Option.Key, TEXT("Quality")) || FCString::Strcmp(Option.Key, TEXT("ViewDistance")) == 0)
        {
            const TCHAR* QualityNames[] = {TEXT("Low"), TEXT("Medium"), TEXT("High"), TEXT("Epic"), TEXT("Cinematic")};
            return FText::FromString(QualityNames[Value]);
        }
        if (FCString::Strcmp(Option.Key, TEXT("Hour")) == 0)
        {
            return FText::FromString(FString::Printf(TEXT("%02d:00"), Value));
        }
        return FText::AsNumber(Value);
    }

    TSharedRef<SWidget> BuildRow(const FOption& Option)
    {
        using FChoice = TSharedPtr<int32>;
        const FOption* Item = &Option;
        const auto Values = MakeShared<TArray<FChoice>>();
        for (const int32 Value : Option.Values)
        {
            Values->Add(MakeShared<int32>(Value));
        }
        return SNew(SBorder)
            .Padding(FMargin(12, 5))
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(0.045f, 0.062f, 0.09f))
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(1.35f).VAlign(VAlign_Center)
                [
                    SNew(STextBlock)
                    .Text(FText::FromString(Option.Label))
                    .ColorAndOpacity(FSlateColor(FLinearColor(0.88f, 0.91f, 0.96f)))
                    .Font(FCoreStyle::GetDefaultFontStyle("Regular", 14))
                ]
                + SHorizontalBox::Slot().FillWidth(1)
                [
                    SNew(SComboBox<FChoice>)
                    .IsEnabled_Lambda([this, Item] { return FCString::Strcmp(Item->Key, TEXT("Hour")) != 0 || State->Get(TEXT("Weather")) != 0; })
                    .OptionsSource(&*Values)
                    .OnGenerateWidget_Lambda([this, Item, Values](FChoice Value)
                    {
                        return SNew(STextBlock).Text(ValueLabel(*Item, *Value));
                    })
                    .OnSelectionChanged_Lambda([this, Item](FChoice Value, ESelectInfo::Type)
                    {
                        if (Value)
                        {
                            State->Draft[Item->Key] = *Value;
                            State->Status = FText::FromString(TEXT("Unapplied changes"));
                        }
                    })
                    [
                        SNew(STextBlock).Text_Lambda([this, Item] { return ValueLabel(*Item, State->Get(Item->Key)); })
                    ]
                ]
            ];
    }

    int32 ActiveTab = 0;
    TSharedPtr<FGta4GraphicsState> State;
    TWeakObjectPtr<UGta4GameViewport> Viewport;
    FSimpleDelegate OnClose;
};

void UGta4GameViewport::Init(FWorldContext& Context, UGameInstance* OwningGameInstance, bool bCreateNewAudioDevice)
{
    Super::Init(Context, OwningGameInstance, bCreateNewAudioDevice);
    Graphics = MakeShared<FGta4GraphicsState>();
    Graphics->Load();
    Graphics->Apply(*this, false);
}

void UGta4GameViewport::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if (UWorld* CurrentWorld = GetWorld(); CurrentWorld && CurrentWorld->HasBegunPlay() &&
        CurrentWorld->GetTimeSeconds() >= 0.35f && CurrentWorld != EnvironmentWorld.Get())
    {
        for (TActorIterator<AGta4Environment> It(CurrentWorld); It; ++It)
        {
            It->ApplyTimecycle(EnvironmentWeather, EnvironmentHour);
        }
        EnvironmentWorld = CurrentWorld;
    }
}

void UGta4GameViewport::SetEnvironment(int32 Weather, int32 Hour)
{
    if (EnvironmentWeather != Weather || EnvironmentHour != Hour)
    {
        EnvironmentWeather = Weather;
        EnvironmentHour = Hour;
        EnvironmentWorld.Reset();
    }
}

bool UGta4GameViewport::InputKey(const FInputKeyEventArgs& Event)
{
    if (Event.Key == EKeys::Escape && Event.Event == IE_Pressed)
    {
        ToggleGraphicsMenu();
        return true;
    }
    return Super::InputKey(Event);
}

void UGta4GameViewport::Gta4Graphics()
{
    if (!GraphicsMenu)
    {
        ToggleGraphicsMenu();
    }
}

void UGta4GameViewport::ToggleGraphicsMenu()
{
    APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
    if (GraphicsMenu)
    {
        if (Graphics->IsPreviewingVideo())
        {
            Graphics->EndVideoPreview(*this, false);
            return;
        }
        RemoveViewportWidgetContent(GraphicsMenu.ToSharedRef());
        GraphicsMenu.Reset();
        if (Controller)
        {
            Controller->SetInputMode(FInputModeGameOnly());
            Controller->bShowMouseCursor = false;
        }
        return;
    }

    Graphics->Load();
    GraphicsMenu = SNew(SGta4GraphicsMenu).State(Graphics).Viewport(this)
        .OnClose(FSimpleDelegate::CreateUObject(this, &UGta4GameViewport::ToggleGraphicsMenu));
    AddViewportWidgetContent(GraphicsMenu.ToSharedRef(), 100);
    UE_LOG(LogTemp, Display, TEXT("GTA4 runtime graphics menu opened"));
    if (Controller)
    {
        FInputModeGameAndUI Input;
        Input.SetWidgetToFocus(GraphicsMenu);
        Input.SetHideCursorDuringCapture(false);
        Controller->SetInputMode(Input);
        Controller->bShowMouseCursor = true;
    }
}

void UGta4GameViewport::DetachViewportClient()
{
    if (Graphics && Graphics->IsPreviewingVideo())
    {
        Graphics->EndVideoPreview(*this, false);
    }
    if (GraphicsMenu)
    {
        RemoveViewportWidgetContent(GraphicsMenu.ToSharedRef());
        GraphicsMenu.Reset();
    }
    Super::DetachViewportClient();
}


#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGta4RuntimeGraphicsTest, "GTA4.Runtime.Graphics",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FGta4RuntimeGraphicsTest::RunTest(const FString&)
{
    auto* Client = GEngine ? Cast<UGta4GameViewport>(GEngine->GameViewport) : nullptr;
    if (!TestNotNull(TEXT("GTA IV game viewport"), Client))
    {
        return false;
    }
    if (!TestTrue(TEXT("Isolated user settings file"), GraphicsSettingsFilename().EndsWith(TEXT("Gta4GraphicsTest.ini"))))
    {
        return false;
    }

    const bool bReload = FParse::Param(FCommandLine::Get(), TEXT("Gta4VerifyGraphicsReload"));
    if (!bReload)
    {
        FInputKeyEventArgs Escape;
        Escape.Key = EKeys::Escape;
        Escape.Event = IE_Pressed;
        TestTrue(TEXT("Escape handled by the game viewport"), Client->InputKey(Escape));
        TestTrue(TEXT("Graphics menu opened"), Client->GraphicsMenu.IsValid());

        UGameUserSettings* Settings = GEngine->GetGameUserSettings();
        const FIntPoint PreviousResolution = Settings->GetScreenResolution();
        Client->Graphics->Draft.Add(TEXT("Resolution"), PreviousResolution.Y == 720 ? 900 : 720);
        Client->Graphics->RequestApply(*Client);
        TestTrue(TEXT("Display change requires confirmation"), Client->Graphics->IsPreviewingVideo());
        Client->Graphics->UpdateVideoPreview(*Client, FPlatformTime::Seconds() + 16.0);
        TestFalse(TEXT("Display confirmation expired"), Client->Graphics->IsPreviewingVideo());
        TestEqual(TEXT("Display resolution restored"), Settings->GetScreenResolution(), PreviousResolution);
        Client->Graphics->Load();

        Client->Graphics->Draft.Add(TEXT("Mode"), 0);
        Client->Graphics->Draft.Add(TEXT("FPS"), 60);
        Client->Graphics->Draft.Add(TEXT("Bloom"), 1);
        Client->Graphics->Apply(*Client, true);
        TestTrue(TEXT("Settings file written"), IFileManager::Get().FileExists(*GraphicsSettingsFilename()));

        TestTrue(TEXT("Second Escape handled"), Client->InputKey(Escape));
        TestFalse(TEXT("Graphics menu closed"), Client->GraphicsMenu.IsValid());
    }
    else
    {
        TestEqual(TEXT("Saved raster mode restored at startup"), Client->Graphics->Get(TEXT("Mode")), 0);
        TestEqual(TEXT("Saved frame rate restored at startup"), Client->Graphics->Get(TEXT("FPS")), 60);
        TestEqual(TEXT("Saved bloom restored at startup"), Client->Graphics->Get(TEXT("Bloom")), 1);
    }
    TestEqual(TEXT("Raster GI override applied"),
        IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"))->GetInt(), 0);
    TestEqual(TEXT("Bloom override applied"),
        IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"))->GetInt(), 1);
    return true;
}
#endif
