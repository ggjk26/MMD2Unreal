#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"

class FMMDFaceControlPanelVisualizer
{
public:
    static void Startup();
    static void Shutdown();

private:
    static bool Tick(float DeltaTime);
    static FTSTicker::FDelegateHandle TickerHandle;
};
