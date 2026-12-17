#pragma once

class FToolBarBuilder;
struct FSlateIcon;

class FMMDVmdCameraExportTool
{
public:
    static FMMDVmdCameraExportTool& Get();

    void Startup();
    void Shutdown();
    void OpenExportDialog();
    void RegisterStyle();
    void UnregisterStyle();
    FSlateIcon GetToolbarIcon() const;

private:
    void ExtendSequencerToolbar(FToolBarBuilder& ToolbarBuilder);
};
