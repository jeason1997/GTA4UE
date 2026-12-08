#include "CoreMinimal.h"

#if PLATFORM_IOS
#import <Foundation/Foundation.h>
#include <os/proc.h>

uint64 GetGta4IOSAvailableMemory()
{
    return os_proc_available_memory();
}

FString GetGta4IOSDocumentsDirectory()
{
    return FString([NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) firstObject]);
}
#endif
