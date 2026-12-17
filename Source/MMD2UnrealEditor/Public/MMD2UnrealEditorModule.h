#pragma once

#include "Modules/ModuleManager.h"

class FMMD2UnrealEditorModule final : public IModuleInterface
{
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;
};
