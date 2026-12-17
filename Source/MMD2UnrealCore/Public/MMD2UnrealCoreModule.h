#pragma once

#include "Modules/ModuleManager.h"

MMD2UNREALCORE_API DECLARE_LOG_CATEGORY_EXTERN(LogMMD2Unreal, Log, All);

class FMMD2UnrealCoreModule final : public IModuleInterface
{
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;
};
