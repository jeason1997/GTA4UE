#pragma once

#include "CoreMinimal.h"

namespace Gta4NvidiaGraphics
{
    bool SupportsSuperResolutionMode(int32 Mode);
    bool SupportsRayReconstruction();
    bool SetRayReconstruction(bool bEnabled);
    bool SupportsFrameGenerationMode(int32 Mode);
    bool SetSuperResolution(int32 Mode, FIntPoint OutputSize, float& ScreenPercentage);
    bool SetFrameGeneration(int32 Mode);
    bool SupportsFrameGenerationVSync();
    FString FrameGenerationUnavailableReason();
#if WITH_DEV_AUTOMATION_TESTS
    int32 GetPresentedFrames();
#endif
}
