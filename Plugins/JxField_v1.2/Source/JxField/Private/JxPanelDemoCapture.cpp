// Editor-only utility for recording the actual runtime panel in a separate PIE window.
#if WITH_EDITOR
#include "Editor.h"
#include "PlayInEditorDataTypes.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "HAL/IConsoleManager.h"
static FAutoConsoleCommand JxPanelDemoStart(
    TEXT("Jx.Demo.StartPanelPIE"),
    TEXT("Start a separate PIE window for runtime panel demonstration."),
    FConsoleCommandDelegate::CreateLambda([]()
    {
        if (!GEditor || GEditor->PlayWorld) return;
        ULevelEditorPlaySettings* Settings = DuplicateObject<ULevelEditorPlaySettings>(
            GetDefault<ULevelEditorPlaySettings>(), GetTransientPackage());
        Settings->NewWindowWidth = 1600;
        Settings->NewWindowHeight = 1000;
        FRequestPlaySessionParams Params;
        Params.EditorPlaySettings = Settings;
        Params.bAllowOnlineSubsystem = false;
        GEditor->RequestPlaySession(Params);
    }));
#endif
