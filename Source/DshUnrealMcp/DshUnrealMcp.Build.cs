using UnrealBuildTool;

public class DshUnrealMcp : ModuleRules
{
	public DshUnrealMcp(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"UnrealEd",
			"Json",
			"JsonUtilities",
			"ModelContextProtocol",
			"ModelContextProtocolEngine",
			"AssetRegistry",
			"BlueprintGraph",
			"MaterialEditor",
			"AssetTools"
		});
	}
}
