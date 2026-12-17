#pragma once

#include "CoreMinimal.h"
#include "Framework/MultiBox/MultiBoxExtender.h"

class FToolBarBuilder;
class SWidget;
struct FToolMenuContext;
class UAnimSequence;
class ULevelSequence;

class FMMDVmdExportTool
{
public:
    static FMMDVmdExportTool& Get();

    void Startup();
    void Shutdown();

private:
    void ExtendSequencerToolbar(FToolBarBuilder& ToolbarBuilder);
    TSharedRef<SWidget> BuildSequencerExportMenu();
    void OpenCharacterSequencerDialog();
    void OpenAnimationSequenceDialog(UAnimSequence& Sequence);
    void RegisterContentBrowserMenus();
    void ExecuteAnimationSequenceExport(const FToolMenuContext& Context);

    TSharedPtr<FExtender> SequencerToolbarExtender;
};
