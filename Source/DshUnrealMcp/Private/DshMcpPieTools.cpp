#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/StringOutputDevice.h"
#include "PlayInEditorDataTypes.h"

namespace
{
	TSharedPtr<FJsonObject> DescribePieState()
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		const bool bActive = GEditor && GEditor->PlayWorld != nullptr;
		const bool bQueued = GEditor && GEditor->IsPlaySessionRequestQueued();
		const bool bEnding = GEditor && GEditor->ShouldEndPlayMap();
		const bool bPaused = bActive
			&& (GEditor->PlayWorld->bDebugPauseExecution || GEditor->PlayWorld->IsPaused());

		int32 PieWorldCount = 0;
		if (GEngine)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::PIE && Context.World() != nullptr) ++PieWorldCount;
			}
		}

		Obj->SetBoolField(TEXT("pieActive"), bActive);
		Obj->SetBoolField(TEXT("playSessionInProgress"), GEditor && GEditor->IsPlaySessionInProgress());
		Obj->SetBoolField(TEXT("requestQueued"), bQueued);
		Obj->SetBoolField(TEXT("simulate"), GEditor && GEditor->IsSimulateInEditorInProgress());
		Obj->SetBoolField(TEXT("paused"), bPaused);
		Obj->SetBoolField(TEXT("stopQueued"), bEnding);
		Obj->SetNumberField(TEXT("pieWorldCount"), PieWorldCount);
		Obj->SetStringField(TEXT("playWorld"), bActive ? GEditor->PlayWorld->GetPathName() : FString());
		Obj->SetNumberField(TEXT("worldTimeSeconds"), bActive ? GEditor->PlayWorld->GetTimeSeconds() : 0.0);

		const TCHAR* Status = TEXT("idle");
		if (bEnding) Status = TEXT("stopping");
		else if (bActive) Status = bPaused ? TEXT("paused") : TEXT("running");
		else if (bQueued) Status = TEXT("starting");
		Obj->SetStringField(TEXT("status"), Status);
		return Obj;
	}
}

// ---------------------------------------------------------------------------
// Tool: ue_start_pie
// ---------------------------------------------------------------------------

class FDshStartPieTool final : public FDshMcpToolBase
{
public:
	FDshStartPieTool() : FDshMcpToolBase(
		TEXT("ue_start_pie"),
		TEXT("Request a Play In Editor (PIE) or Simulate In Editor (SIE) session for the current editor level. Starting is asynchronous: poll ue_get_pie_state until status is running/paused. Refuses to start when a PIE/SIE session is already active or queued."),
		LR"JSON({
  "type": "object",
  "properties": {
    "simulate": { "type": "boolean", "description": "If true, start Simulate In Editor (no PlayerController); default false starts normal Play In Editor." }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));
		if (GEditor->IsPlaySessionInProgress() || GEditor->PlayWorld != nullptr)
		{
			return MakeErrorJson(TEXT("A PIE/SIE session is already active or pending; stop it first with ue_stop_pie."));
		}

		const bool bSimulate = GetBoolParam(Params, TEXT("simulate"), false);
		FRequestPlaySessionParams Request;
		Request.SessionDestination = EPlaySessionDestinationType::InProcess;
		Request.WorldType = bSimulate ? EPlaySessionWorldType::SimulateInEditor : EPlaySessionWorldType::PlayInEditor;
		Request.bAllowOnlineSubsystem = false;
		GEditor->RequestPlaySession(Request);

		TSharedPtr<FJsonObject> Obj = DescribePieState();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetBoolField(TEXT("requested"), true);
		Obj->SetBoolField(TEXT("requestedSimulate"), bSimulate);
		Obj->SetStringField(TEXT("note"), TEXT("PIE start is asynchronous; poll ue_get_pie_state until status is running (or paused), then use ue_pie_console_command if needed."));
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_stop_pie
// ---------------------------------------------------------------------------

class FDshStopPieTool final : public FDshMcpToolBase
{
public:
	FDshStopPieTool() : FDshMcpToolBase(
		TEXT("ue_stop_pie"),
		TEXT("Request ending the active PIE/SIE session and cancel any queued start request. Safe to call when nothing is running. Stopping is asynchronous: poll ue_get_pie_state until pieActive is false."),
		LR"JSON({
  "type": "object",
  "properties": {},
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>&) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));
		const bool bWasActive = GEditor->PlayWorld != nullptr || GEditor->IsPlayingSessionInEditor();
		const bool bWasQueued = GEditor->IsPlaySessionRequestQueued();

		if (bWasQueued) GEditor->CancelRequestPlaySession();
		if (bWasActive) GEditor->RequestEndPlayMap();

		TSharedPtr<FJsonObject> Obj = DescribePieState();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetBoolField(TEXT("wasActive"), bWasActive);
		Obj->SetBoolField(TEXT("wasQueued"), bWasQueued);
		Obj->SetBoolField(TEXT("cancelRequested"), bWasQueued);
		Obj->SetBoolField(TEXT("stopRequested"), bWasActive);
		Obj->SetStringField(TEXT("note"), (bWasActive || bWasQueued)
			? TEXT("Stop/cancel was requested asynchronously; poll ue_get_pie_state until pieActive and requestQueued are false.")
			: TEXT("No PIE/SIE session was active or queued."));
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_get_pie_state
// ---------------------------------------------------------------------------

class FDshGetPieStateTool final : public FDshMcpToolBase
{
public:
	FDshGetPieStateTool() : FDshMcpToolBase(
		TEXT("ue_get_pie_state"),
		TEXT("Read the PIE/SIE session state: active, queued start, simulate mode, paused, stop queued, play world path, world time and number of PIE worlds. Read-only."),
		LR"JSON({
  "type": "object",
  "properties": {},
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>&) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));
		TSharedPtr<FJsonObject> Obj = DescribePieState();
		Obj->SetBoolField(TEXT("ok"), true);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_set_pie_paused
// ---------------------------------------------------------------------------

class FDshSetPiePausedTool final : public FDshMcpToolBase
{
public:
	FDshSetPiePausedTool() : FDshMcpToolBase(
		TEXT("ue_set_pie_paused"),
		TEXT("Pause or resume all PIE/SIE worlds in the active session. Use ue_get_pie_state to inspect the paused flag."),
		LR"JSON({
  "type": "object",
  "properties": {
    "paused": { "type": "boolean", "description": "true to pause PIE, false to resume." }
  },
  "required": ["paused"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));
		bool bPaused = false;
		if (!Params.IsValid() || !Params->TryGetBoolField(TEXT("paused"), bPaused))
		{
			return MakeErrorJson(TEXT("paused boolean is required"));
		}
		if (!GEditor->PlayWorld)
		{
			return MakeErrorJson(TEXT("No active PIE/SIE play world; call ue_start_pie and wait for ue_get_pie_state to report pieActive before pausing."));
		}
		const bool bSuccess = GEditor->SetPIEWorldsPaused(bPaused);
		if (!bSuccess)
		{
			return MakeErrorJson(TEXT("SetPIEWorldsPaused returned false"));
		}
		TSharedPtr<FJsonObject> Obj = DescribePieState();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetBoolField(TEXT("pauseRequested"), bPaused);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_pie_console_command
// ---------------------------------------------------------------------------

class FDshPieConsoleCommandTool final : public FDshMcpToolBase
{
public:
	FDshPieConsoleCommandTool() : FDshMcpToolBase(
		TEXT("ue_pie_console_command"),
		TEXT("Execute a console command in the active PIE/SIE play world and return its captured text output. Useful for runtime debugging (for example stat fps, showflag, slomo or game-specific commands). PIE must already be active."),
		LR"JSON({
  "type": "object",
  "properties": {
    "command": { "type": "string", "description": "Console command text to run in the PIE play world." }
  },
  "required": ["command"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));
		if (!GEditor->PlayWorld) return MakeErrorJson(TEXT("No active PIE/SIE play world; call ue_start_pie and poll ue_get_pie_state first."));
		const FString Command = GetStringParam(Params, TEXT("command")).TrimStartAndEnd();
		if (Command.IsEmpty()) return MakeErrorJson(TEXT("command is required"));
		if (!GEngine) return MakeErrorJson(TEXT("GEngine is not available"));

		FStringOutputDevice Output;
		Output.SetAutoEmitLineTerminator(false);
		const bool bExecuted = GEngine->Exec(GEditor->PlayWorld, *Command, Output);
		FString Text = Output;
		const int32 OutputLimit = 8000;
		const bool bTruncated = Text.Len() > OutputLimit;
		if (bTruncated) Text = Text.Left(OutputLimit);

		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("command"), Command);
		Obj->SetBoolField(TEXT("executed"), bExecuted);
		Obj->SetStringField(TEXT("output"), Text);
		Obj->SetBoolField(TEXT("outputTruncated"), bTruncated);
		Obj->SetStringField(TEXT("playWorld"), GEditor->PlayWorld->GetPathName());
		return MakeJsonResult(Obj);
	}
};

void AddDshPieTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshStartPieTool>());
	OutTools.Add(MakeShared<FDshStopPieTool>());
	OutTools.Add(MakeShared<FDshGetPieStateTool>());
	OutTools.Add(MakeShared<FDshSetPiePausedTool>());
	OutTools.Add(MakeShared<FDshPieConsoleCommandTool>());
}
