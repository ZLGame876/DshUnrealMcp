#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "IModelContextProtocolModule.h"
#include "ModelContextProtocolSettings.h"
#include "Modules/ModuleManager.h"

class FDshUnrealMcpModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		if (IsRunningCommandlet())
		{
			return;
		}

		IModelContextProtocolModule* Mcp = IModelContextProtocolModule::Get();
		if (!Mcp)
		{
			Mcp = FModuleManager::LoadModulePtr<IModelContextProtocolModule>(TEXT("ModelContextProtocol"));
		}
		if (!Mcp)
		{
			UE_LOG(LogDshUnrealMcp, Error, TEXT("ModelContextProtocol module is unavailable; DSH tools were not registered."));
			return;
		}

		Tools.Reset();
		AddDshEditorTools(Tools);
		AddDshPieTools(Tools);
		AddDshSceneTools(Tools);
		AddDshObjectTools(Tools);
		AddDshMaterialEditTools(Tools);
		AddDshAssetTools(Tools);

		RefreshHandle = Mcp->OnRefreshTools().AddLambda([this]()
		{
			RegisterAll();
		});
		RegisterAll();

		// ModelContextProtocolEditor auto-starts the HTTP server when bAutoStartServer is set.
		// If it is disabled, start the same official server ourselves so the tools are reachable.
		if (Mcp->GetServer() == nullptr && !UE::ModelContextProtocol::ShouldAutoStartServer())
		{
			Mcp->StartServer(UE::ModelContextProtocol::GetServerPortNumber(), UE::ModelContextProtocol::GetServerUrlPath());
		}

		UE_LOG(LogDshUnrealMcp, Display, TEXT("DshUnrealMcp registered %d tools on the Unreal MCP server."), Tools.Num());
	}

	virtual void ShutdownModule() override
	{
		if (IModelContextProtocolModule* Mcp = IModelContextProtocolModule::Get())
		{
			Mcp->OnRefreshTools().Remove(RefreshHandle);
			for (const TSharedRef<IModelContextProtocolTool>& Tool : Tools)
			{
				Mcp->RemoveTool(Tool);
			}
		}
		RefreshHandle.Reset();
		Tools.Reset();
	}

private:
	void RegisterAll()
	{
		IModelContextProtocolModule* Mcp = IModelContextProtocolModule::Get();
		if (!Mcp) return;
		for (const TSharedRef<IModelContextProtocolTool>& Tool : Tools)
		{
			if (Mcp->FindTool(Tool->GetName()).IsValid()) continue;
			if (!Mcp->AddTool(Tool))
			{
				UE_LOG(LogDshUnrealMcp, Warning, TEXT("Failed to register DSH MCP tool: %s"), *Tool->GetName());
			}
		}
	}

	TArray<TSharedRef<IModelContextProtocolTool>> Tools;
	FDelegateHandle RefreshHandle;
};

IMPLEMENT_MODULE(FDshUnrealMcpModule, DshUnrealMcp)
