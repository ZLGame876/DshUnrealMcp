#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Variable.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstance.h"
#include "Misc/App.h"
#include "Misc/EngineVersion.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Subsystems/EditorActorSubsystem.h"
#include "Subsystems/EditorAssetSubsystem.h"
#include "UObject/Class.h"
#include "UObject/UObjectGlobals.h"

// ---------------------------------------------------------------------------
// Small JSON / type helpers
// ---------------------------------------------------------------------------

static TSharedPtr<FJsonObject> TerminalTypeToJson(const FEdGraphTerminalType& Type)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("category"), Type.TerminalCategory.ToString());
	if (!Type.TerminalSubCategory.IsNone()) Obj->SetStringField(TEXT("subCategory"), Type.TerminalSubCategory.ToString());
	if (const UObject* Sub = Type.TerminalSubCategoryObject.Get()) Obj->SetStringField(TEXT("subObject"), Sub->GetPathName());
	return Obj;
}

static TSharedPtr<FJsonObject> PinTypeToJson(const FEdGraphPinType& Type)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("category"), Type.PinCategory.ToString());
	if (!Type.PinSubCategory.IsNone()) Obj->SetStringField(TEXT("subCategory"), Type.PinSubCategory.ToString());
	if (const UObject* Sub = Type.PinSubCategoryObject.Get()) Obj->SetStringField(TEXT("subObject"), Sub->GetPathName());
	switch (Type.ContainerType)
	{
	case EPinContainerType::Array: Obj->SetStringField(TEXT("container"), TEXT("array")); break;
	case EPinContainerType::Set: Obj->SetStringField(TEXT("container"), TEXT("set")); break;
	case EPinContainerType::Map:
		Obj->SetStringField(TEXT("container"), TEXT("map"));
		Obj->SetObjectField(TEXT("valueType"), TerminalTypeToJson(Type.PinValueType));
		break;
	default: Obj->SetStringField(TEXT("container"), TEXT("none")); break;
	}
	if (Type.bIsReference) Obj->SetBoolField(TEXT("isReference"), true);
	if (Type.bIsConst) Obj->SetBoolField(TEXT("isConst"), true);
	if (Type.bIsWeakPointer) Obj->SetBoolField(TEXT("isWeakPointer"), true);
	if (Type.bIsUObjectWrapper) Obj->SetBoolField(TEXT("isUObjectWrapper"), true);
	return Obj;
}

static FString BlueprintStatusName(EBlueprintStatus Status)
{
	switch (Status)
	{
	case BS_Unknown: return TEXT("Unknown");
	case BS_Dirty: return TEXT("Dirty");
	case BS_Error: return TEXT("Error");
	case BS_UpToDate: return TEXT("UpToDate");
	case BS_BeingCreated: return TEXT("BeingCreated");
	case BS_UpToDateWithWarnings: return TEXT("UpToDateWithWarnings");
	default: return FString::Printf(TEXT("Status_%d"), static_cast<int32>(Status));
	}
}

static TSharedPtr<FJsonObject> PinToJson(UEdGraphPin* Pin)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("pinId"), Pin->PinId.ToString());
	Obj->SetStringField(TEXT("name"), Pin->PinName.ToString());
	Obj->SetStringField(TEXT("direction"), Pin->Direction == EGPD_Input ? TEXT("input") : (Pin->Direction == EGPD_Output ? TEXT("output") : TEXT("other")));
	Obj->SetObjectField(TEXT("type"), PinTypeToJson(Pin->PinType));
	if (!Pin->DefaultValue.IsEmpty()) Obj->SetStringField(TEXT("defaultValue"), Pin->DefaultValue);
	if (Pin->DefaultObject) Obj->SetStringField(TEXT("defaultObject"), Pin->DefaultObject->GetPathName());
	TArray<TSharedPtr<FJsonValue>> Links;
	for (UEdGraphPin* Linked : Pin->LinkedTo)
	{
		if (!Linked) continue;
		UEdGraphNode* Owner = Linked->GetOwningNode();
		TSharedPtr<FJsonObject> Link = MakeShared<FJsonObject>();
		Link->SetStringField(TEXT("nodeId"), Owner ? Owner->NodeGuid.ToString() : FString());
		Link->SetStringField(TEXT("pinId"), Linked->PinId.ToString());
		Link->SetStringField(TEXT("pinName"), Linked->PinName.ToString());
		Links.Add(MakeShared<FJsonValueObject>(Link));
	}
	Obj->SetArrayField(TEXT("linkedTo"), Links);
	return Obj;
}

static TSharedPtr<FJsonObject> GraphToJson(UEdGraph* Graph, int32 MaxNodes, bool& bOutTruncated)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("name"), Graph->GetName());
	Obj->SetStringField(TEXT("path"), Graph->GetPathName());
	TArray<TSharedPtr<FJsonValue>> Nodes;
	int32 Total = 0;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node) continue;
		Total++;
		if (Nodes.Num() >= MaxNodes) { bOutTruncated = true; continue; }
		TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
		N->SetStringField(TEXT("nodeId"), Node->NodeGuid.ToString());
		N->SetStringField(TEXT("nodeClass"), Node->GetClass()->GetPathName());
		N->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString());
		if (!Node->NodeComment.IsEmpty()) N->SetStringField(TEXT("comment"), Node->NodeComment);
		N->SetNumberField(TEXT("x"), Node->GetNodePosX());
		N->SetNumberField(TEXT("y"), Node->GetNodePosY());
		if (UK2Node_Variable* VarNode = Cast<UK2Node_Variable>(Node)) N->SetStringField(TEXT("variable"), VarNode->GetVarName().ToString());
		if (UK2Node_CallFunction* CallNode = Cast<UK2Node_CallFunction>(Node)) N->SetStringField(TEXT("function"), CallNode->GetFunctionName().ToString());
		TArray<TSharedPtr<FJsonValue>> Pins;
		for (UEdGraphPin* Pin : Node->Pins) if (Pin) Pins.Add(MakeShared<FJsonValueObject>(PinToJson(Pin)));
		N->SetArrayField(TEXT("pins"), Pins);
		Nodes.Add(MakeShared<FJsonValueObject>(N));
	}
	Obj->SetNumberField(TEXT("nodeCount"), Total);
	Obj->SetBoolField(TEXT("truncated"), Nodes.Num() < Total);
	Obj->SetArrayField(TEXT("nodes"), Nodes);
	return Obj;
}

static bool GraphNameOrPathMatches(UEdGraph* Graph, const FString& Filter)
{
	FString Wanted = Filter;
	if (Wanted.StartsWith(TEXT(":"))) Wanted = Wanted.Mid(1);
	return Graph->GetName().Equals(Wanted, ESearchCase::IgnoreCase)
		|| Graph->GetPathName().Equals(Wanted, ESearchCase::IgnoreCase)
		|| Graph->GetPathName().EndsWith(FString::Printf(TEXT(":%s"), *Wanted), ESearchCase::IgnoreCase);
}

static TSharedPtr<FJsonObject> BlueprintToJson(UBlueprint* BP, int32 MaxNodesPerGraph, const FString& GraphFilter = FString(), const FString& FunctionFilter = FString())
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetBoolField(TEXT("ok"), true);
	Obj->SetStringField(TEXT("assetPath"), BP->GetPathName());
	Obj->SetStringField(TEXT("name"), BP->GetName());
	Obj->SetStringField(TEXT("class"), BP->GetClass()->GetPathName());
	Obj->SetStringField(TEXT("parentClass"), BP->ParentClass ? BP->ParentClass->GetPathName() : FString());
	Obj->SetStringField(TEXT("generatedClass"), BP->GeneratedClass ? BP->GeneratedClass->GetPathName() : FString());
	Obj->SetNumberField(TEXT("blueprintType"), static_cast<int32>(BP->BlueprintType));
	Obj->SetStringField(TEXT("status"), BlueprintStatusName(static_cast<EBlueprintStatus>(BP->Status)));

	TArray<TSharedPtr<FJsonValue>> Variables;
	for (const FBPVariableDescription& Var : BP->NewVariables)
	{
		TSharedPtr<FJsonObject> V = MakeShared<FJsonObject>();
		V->SetStringField(TEXT("name"), Var.VarName.ToString());
		V->SetObjectField(TEXT("type"), PinTypeToJson(Var.VarType));
		if (!Var.Category.IsEmpty()) V->SetStringField(TEXT("category"), Var.Category.ToString());
		if (!Var.FriendlyName.IsEmpty()) V->SetStringField(TEXT("friendlyName"), Var.FriendlyName);
		if (!Var.DefaultValue.IsEmpty()) V->SetStringField(TEXT("defaultValue"), Var.DefaultValue);
		V->SetNumberField(TEXT("propertyFlags"), static_cast<double>(Var.PropertyFlags));
		if (!Var.RepNotifyFunc.IsNone()) V->SetStringField(TEXT("repNotifyFunc"), Var.RepNotifyFunc.ToString());
		Variables.Add(MakeShared<FJsonValueObject>(V));
	}
	Obj->SetArrayField(TEXT("variables"), Variables);

	TArray<TSharedPtr<FJsonValue>> Components;
	if (BP->SimpleConstructionScript)
	{
		for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
		{
			if (!Node) continue;
			TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
			C->SetStringField(TEXT("variableName"), Node->GetVariableName().ToString());
			C->SetStringField(TEXT("componentClass"), Node->ComponentClass ? Node->ComponentClass->GetPathName() : FString());
			C->SetStringField(TEXT("templateName"), Node->ComponentTemplate ? Node->ComponentTemplate->GetName() : FString());
			if (!Node->ParentComponentOrVariableName.IsNone()) C->SetStringField(TEXT("parent"), Node->ParentComponentOrVariableName.ToString());
			Components.Add(MakeShared<FJsonValueObject>(C));
		}
	}
	Obj->SetArrayField(TEXT("components"), Components);

	const FString GraphFilterTrimmed = GraphFilter.TrimStartAndEnd();
	const FString FunctionFilterTrimmed = FunctionFilter.TrimStartAndEnd();
	TArray<TSharedPtr<FJsonValue>> Graphs;
	TArray<TSharedPtr<FJsonValue>> AvailableGraphs;
	TArray<TSharedPtr<FJsonValue>> TruncatedGraphs;
	TSet<UEdGraph*> SeenGraphs;
	int32 TotalGraphCount = 0;
	bool bAnyNodesTruncated = false;
	auto AddGraph = [&](UEdGraph* Graph, const TCHAR* Kind, const UClass* InterfaceClass)
	{
		if (!Graph || SeenGraphs.Contains(Graph)) return;
		SeenGraphs.Add(Graph);
		TotalGraphCount++;

		// Always expose the complete graph index so callers can discover filters.
		TSharedPtr<FJsonObject> Summary = MakeShared<FJsonObject>();
		Summary->SetStringField(TEXT("name"), Graph->GetName());
		Summary->SetStringField(TEXT("kind"), Kind);
		if (InterfaceClass) Summary->SetStringField(TEXT("interface"), InterfaceClass->GetPathName());
		AvailableGraphs.Add(MakeShared<FJsonValueObject>(Summary));

		if (!GraphFilterTrimmed.IsEmpty() && !GraphNameOrPathMatches(Graph, GraphFilterTrimmed)) return;
		if (!FunctionFilterTrimmed.IsEmpty())
		{
			// functionName addresses function and interface-override graphs only.
			const FString KindString(Kind);
			if (!KindString.Equals(TEXT("function"), ESearchCase::IgnoreCase) && !KindString.Equals(TEXT("interface"), ESearchCase::IgnoreCase)) return;
			if (!GraphNameOrPathMatches(Graph, FunctionFilterTrimmed)) return;
		}

		bool bThisTruncated = false;
		TSharedPtr<FJsonObject> G = GraphToJson(Graph, MaxNodesPerGraph, bThisTruncated);
		G->SetStringField(TEXT("kind"), Kind);
		if (InterfaceClass) G->SetStringField(TEXT("interface"), InterfaceClass->GetPathName());
		Graphs.Add(MakeShared<FJsonValueObject>(G));
		if (bThisTruncated)
		{
			bAnyNodesTruncated = true;
			TruncatedGraphs.Add(MakeShared<FJsonValueString>(Graph->GetName()));
		}
	};
	for (UEdGraph* Graph : BP->UbergraphPages) AddGraph(Graph, TEXT("ubergraph"), nullptr);
	for (UEdGraph* Graph : BP->FunctionGraphs) AddGraph(Graph, TEXT("function"), nullptr);
	for (UEdGraph* Graph : BP->DelegateSignatureGraphs) AddGraph(Graph, TEXT("delegateSignature"), nullptr);
	for (UEdGraph* Graph : BP->MacroGraphs) AddGraph(Graph, TEXT("macro"), nullptr);
	for (const FBPInterfaceDescription& InterfaceDescription : BP->ImplementedInterfaces)
	{
		for (UEdGraph* Graph : InterfaceDescription.Graphs) AddGraph(Graph, TEXT("interface"), InterfaceDescription.Interface.Get());
	}
	Obj->SetArrayField(TEXT("graphs"), Graphs);
	Obj->SetArrayField(TEXT("availableGraphs"), AvailableGraphs);
	Obj->SetNumberField(TEXT("graphCount"), Graphs.Num());
	Obj->SetNumberField(TEXT("totalGraphCount"), TotalGraphCount);
	// The graph list itself is never capped; per-graph node caps are reported separately.
	Obj->SetBoolField(TEXT("graphsTruncated"), false);
	Obj->SetBoolField(TEXT("nodesTruncated"), bAnyNodesTruncated);
	Obj->SetArrayField(TEXT("truncatedGraphs"), TruncatedGraphs);
	if (!GraphFilterTrimmed.IsEmpty()) Obj->SetStringField(TEXT("graphFilter"), GraphFilterTrimmed);
	if (!FunctionFilterTrimmed.IsEmpty()) Obj->SetStringField(TEXT("functionNameFilter"), FunctionFilterTrimmed);
	return Obj;
}

bool BuildPinTypeFromSpec(const FString& TypeNameRaw, const FString& TargetClass, const FString& StructName, const FString& EnumName, FEdGraphPinType& Out, FString& OutError)
{
	Out = FEdGraphPinType();
	FString TypeName = TypeNameRaw.ToLower();
	TypeName.ReplaceInline(TEXT(" "), TEXT(""));
	TypeName.ReplaceInline(TEXT("_"), TEXT(""));

	if (TypeName == TEXT("bool") || TypeName == TEXT("boolean")) { Out.PinCategory = UEdGraphSchema_K2::PC_Boolean; return true; }
	if (TypeName == TEXT("byte") || TypeName == TEXT("uint8")) { Out.PinCategory = UEdGraphSchema_K2::PC_Byte; return true; }
	if (TypeName == TEXT("int") || TypeName == TEXT("int32") || TypeName == TEXT("integer")) { Out.PinCategory = UEdGraphSchema_K2::PC_Int; return true; }
	if (TypeName == TEXT("int64")) { Out.PinCategory = UEdGraphSchema_K2::PC_Int64; return true; }
	if (TypeName == TEXT("float") || TypeName == TEXT("double") || TypeName == TEXT("real"))
	{
		Out.PinCategory = UEdGraphSchema_K2::PC_Real;
		Out.PinSubCategory = UEdGraphSchema_K2::PC_Double;
		return true;
	}
	if (TypeName == TEXT("float32") || TypeName == TEXT("single"))
	{
		Out.PinCategory = UEdGraphSchema_K2::PC_Real;
		Out.PinSubCategory = UEdGraphSchema_K2::PC_Float;
		return true;
	}
	if (TypeName == TEXT("string") || TypeName == TEXT("str")) { Out.PinCategory = UEdGraphSchema_K2::PC_String; return true; }
	if (TypeName == TEXT("name")) { Out.PinCategory = UEdGraphSchema_K2::PC_Name; return true; }
	if (TypeName == TEXT("text")) { Out.PinCategory = UEdGraphSchema_K2::PC_Text; return true; }

	if (TypeName == TEXT("object") || TypeName == TEXT("objectref") || TypeName == TEXT("objectreference") || TypeName == TEXT("actor") || TypeName == TEXT("actorref") || TypeName == TEXT("actorreference"))
	{
		if (TargetClass.IsEmpty()) { OutError = TEXT("object reference variable needs targetClass (e.g. /Script/Engine.Actor or /Game/.../BP_Thing) "); return false; }
		UClass* Target = ResolveClass(TargetClass, &OutError);
		if (!Target) return false;
		Out.PinCategory = UEdGraphSchema_K2::PC_Object;
		Out.PinSubCategoryObject = Target;
		return true;
	}
	if (TypeName == TEXT("class") || TypeName == TEXT("classref") || TypeName == TEXT("classreference"))
	{
		if (TargetClass.IsEmpty()) { OutError = TEXT("class reference variable needs targetClass (the allowed class or blueprint class)"); return false; }
		UClass* Target = ResolveClass(TargetClass, &OutError);
		if (!Target) return false;
		Out.PinCategory = UEdGraphSchema_K2::PC_Class;
		Out.PinSubCategoryObject = Target;
		return true;
	}
	if (TypeName == TEXT("softobject") || TypeName == TEXT("softobjectref") || TypeName == TEXT("softobjectreference"))
	{
		if (TargetClass.IsEmpty()) { OutError = TEXT("soft object reference needs targetClass"); return false; }
		UClass* Target = ResolveClass(TargetClass, &OutError);
		if (!Target) return false;
		Out.PinCategory = UEdGraphSchema_K2::PC_SoftObject;
		Out.PinSubCategoryObject = Target;
		return true;
	}
	if (TypeName == TEXT("softclass") || TypeName == TEXT("softclassref") || TypeName == TEXT("softclassreference"))
	{
		if (TargetClass.IsEmpty()) { OutError = TEXT("soft class reference needs targetClass"); return false; }
		UClass* Target = ResolveClass(TargetClass, &OutError);
		if (!Target) return false;
		Out.PinCategory = UEdGraphSchema_K2::PC_SoftClass;
		Out.PinSubCategoryObject = Target;
		return true;
	}
	if (TypeName == TEXT("struct"))
	{
		FString Path = StructName.IsEmpty() ? TargetClass : StructName;
		if (Path.IsEmpty()) { OutError = TEXT("struct variable needs struct (e.g. Vector, Rotator, Transform, or /Script/CoreUObject.Vector)"); return false; }
		const FString Lower = Path.ToLower();
		if (Lower == TEXT("vector")) Path = TEXT("/Script/CoreUObject.Vector");
		else if (Lower == TEXT("rotator")) Path = TEXT("/Script/CoreUObject.Rotator");
		else if (Lower == TEXT("transform")) Path = TEXT("/Script/CoreUObject.Transform");
		else if (Lower == TEXT("linearcolor") || Lower == TEXT("color")) Path = TEXT("/Script/CoreUObject.LinearColor");
		UScriptStruct* Struct = LoadObject<UScriptStruct>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Struct && !Path.StartsWith(TEXT("/"))) Struct = LoadObject<UScriptStruct>(nullptr, *FString::Printf(TEXT("/Script/CoreUObject.%s"), *Path), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Struct) { OutError = FString::Printf(TEXT("struct not found: %s"), *Path); return false; }
		Out.PinCategory = UEdGraphSchema_K2::PC_Struct;
		Out.PinSubCategoryObject = Struct;
		return true;
	}
	if (TypeName == TEXT("enum"))
	{
		FString Path = EnumName.IsEmpty() ? TargetClass : EnumName;
		if (Path.IsEmpty()) { OutError = TEXT("enum variable needs enum (e.g. /Script/Engine.EBlendMode)"); return false; }
		UEnum* Enum = LoadObject<UEnum>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Enum) { OutError = FString::Printf(TEXT("enum not found: %s"), *Path); return false; }
		Out.PinCategory = UEdGraphSchema_K2::PC_Enum;
		Out.PinSubCategoryObject = Enum;
		return true;
	}

	OutError = FString::Printf(TEXT("unsupported type '%s'; supported: bool, byte, int, int64, float, double, string, name, text, vector/rotator/transform/struct, enum, object, class, softObject, softClass"), *TypeNameRaw);
	return false;
}

bool ApplyContainerAndValueType(const TSharedPtr<FJsonObject>& Params, FEdGraphPinType& Out, FString& OutError)
{
	const FString Container = GetStringParam(Params, TEXT("container"), TEXT("none")).ToLower();
	if (Container.IsEmpty() || Container == TEXT("none") || Container == TEXT("single")) return true;
	if (Container == TEXT("array")) { Out.ContainerType = EPinContainerType::Array; return true; }
	if (Container == TEXT("set")) { Out.ContainerType = EPinContainerType::Set; return true; }
	if (Container == TEXT("map"))
	{
		Out.ContainerType = EPinContainerType::Map;
		const FString ValueType = GetStringParam(Params, TEXT("valueType"), TEXT(""));
		if (ValueType.IsEmpty()) { OutError = TEXT("map container needs valueType (and optional valueTargetClass / valueStruct / valueEnum)"); return false; }
		FEdGraphPinType ValuePin;
		if (!BuildPinTypeFromSpec(ValueType, GetStringParam(Params, TEXT("valueTargetClass"), TEXT("")), GetStringParam(Params, TEXT("valueStruct"), TEXT("")), GetStringParam(Params, TEXT("valueEnum"), TEXT("")), ValuePin, OutError)) return false;
		ValuePin.ContainerType = EPinContainerType::None;
		Out.PinValueType.TerminalCategory = ValuePin.PinCategory;
		Out.PinValueType.TerminalSubCategory = ValuePin.PinSubCategory;
		Out.PinValueType.TerminalSubCategoryObject = ValuePin.PinSubCategoryObject;
		return true;
	}
	OutError = FString::Printf(TEXT("unsupported container '%s'; use none, array, set, or map"), *Container);
	return false;
}

// ---------------------------------------------------------------------------
// Tool: ue_get_editor_state
// ---------------------------------------------------------------------------

class FDshGetEditorStateTool final : public FDshMcpToolBase
{
public:
	FDshGetEditorStateTool() : FDshMcpToolBase(
		TEXT("ue_get_editor_state"),
		TEXT("Read the current Unreal Editor state: project/engine info, current level, PIE status and selected actors. Use this to confirm the MCP connection and to see what the user is looking at."),
		LR"JSON({
  "type": "object",
  "properties": {},
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is not available (editor is not running)"));

		UWorld* World = GEditor->GetEditorWorldContext().World();
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("server"), TEXT("DshUnrealMcp"));
		Obj->SetStringField(TEXT("serverVersion"), TEXT("0.4.0"));
		Obj->SetStringField(TEXT("projectName"), FApp::GetProjectName());
		Obj->SetStringField(TEXT("projectDir"), FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
		Obj->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString());
		Obj->SetStringField(TEXT("editorWorld"), World ? World->GetPathName() : FString());
		Obj->SetBoolField(TEXT("pieActive"), GEditor->PlayWorld != nullptr);

		TArray<TSharedPtr<FJsonValue>> Selected;
		if (UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>())
		{
			for (AActor* Actor : Actors->GetSelectedLevelActors())
			{
				if (Actor) Selected.Add(MakeShared<FJsonValueString>(Actor->GetPathName()));
			}
		}
		Obj->SetArrayField(TEXT("selectedActors"), Selected);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_list_assets
// ---------------------------------------------------------------------------

class FDshListAssetsTool final : public FDshMcpToolBase
{
public:
	FDshListAssetsTool() : FDshMcpToolBase(
		TEXT("ue_list_assets"),
		TEXT("List project assets under a content path via the Asset Registry. Filter by asset class (e.g. Blueprint, Material, MaterialInstanceConstant, StaticMesh, DataTable) and/or asset name substring. Read-only."),
		LR"JSON({
  "type": "object",
  "properties": {
    "path": { "type": "string", "description": "Content path to search recursively. Default /Game." },
    "classFilter": { "type": "string", "description": "Optional asset class name substring, e.g. Blueprint, Material, MaterialInstanceConstant, StaticMesh, DataTable, World." },
    "nameContains": { "type": "string", "description": "Optional asset name substring (case-insensitive)." },
    "limit": { "type": "integer", "description": "Maximum returned assets (default 100, max 1000)." }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Path = GetStringParam(Params, TEXT("path"), TEXT("/Game"));
		Path.ReplaceInline(TEXT("\\"), TEXT("/"));
		if (Path.IsEmpty()) Path = TEXT("/Game");
		const FString ClassFilter = GetStringParam(Params, TEXT("classFilter"));
		const FString NameContains = GetStringParam(Params, TEXT("nameContains"));
		const int32 Limit = FMath::Clamp(GetIntParam(Params, TEXT("limit"), 100), 1, 1000);

		FAssetRegistryModule& Module = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		IAssetRegistry& Registry = Module.Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByPath(FName(*Path), Assets, true);

		TArray<FAssetData> Matched;
		for (const FAssetData& Data : Assets)
		{
			const FString AssetClass = Data.AssetClassPath.GetAssetName().ToString();
			if (!ClassFilter.IsEmpty() && !AssetClass.Contains(ClassFilter, ESearchCase::IgnoreCase)) continue;
			if (!NameContains.IsEmpty() && !Data.AssetName.ToString().Contains(NameContains, ESearchCase::IgnoreCase)) continue;
			Matched.Add(Data);
		}
		Matched.Sort([](const FAssetData& A, const FAssetData& B) { return A.GetObjectPathString() < B.GetObjectPathString(); });

		TArray<TSharedPtr<FJsonValue>> Rows;
		for (int32 Index = 0; Index < Matched.Num() && Index < Limit; ++Index)
		{
			const FAssetData& Data = Matched[Index];
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("assetPath"), Data.GetObjectPathString());
			Row->SetStringField(TEXT("packagePath"), Data.PackagePath.ToString());
			Row->SetStringField(TEXT("assetName"), Data.AssetName.ToString());
			Row->SetStringField(TEXT("class"), Data.AssetClassPath.GetAssetName().ToString());
			Rows.Add(MakeShared<FJsonValueObject>(Row));
		}

		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("path"), Path);
		Obj->SetNumberField(TEXT("total"), Matched.Num());
		Obj->SetNumberField(TEXT("returned"), Rows.Num());
		Obj->SetBoolField(TEXT("truncated"), Matched.Num() > Rows.Num());
		Obj->SetArrayField(TEXT("assets"), Rows);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_read_blueprint
// ---------------------------------------------------------------------------

class FDshReadBlueprintTool final : public FDshMcpToolBase
{
public:
	FDshReadBlueprintTool() : FDshMcpToolBase(
		TEXT("ue_read_blueprint"),
		TEXT("Read a Blueprint asset deeply: parent class, every variable with its full pin type, SCS components, and ALL graphs (ubergraph pages, function graphs, delegate signature graphs, macro graphs, and interface-override graphs) with nodes, pins, default values and links. Optional graph/functionName filters fetch one graph without loading the rest. Top-level graphCount/totalGraphCount/availableGraphs and nodesTruncated/truncatedGraphs make completeness explicit. Returns stable node and pin IDs."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "Blueprint asset path like /Game/Blueprints/BP_House.BP_House, package path /Game/Blueprints/BP_House, or asset name BP_House." },
    "maxNodesPerGraph": { "type": "integer", "description": "Optional cap per graph (default 500, max 5000). If any graph is capped, nodesTruncated is true and truncatedGraphs lists its name." },
    "graph": { "type": "string", "description": "Optional exact graph name or path filter (case-insensitive). Example: EventGraph or GetOrAddNode. Use availableGraphs from an unfiltered read to see all names." },
    "functionName": { "type": "string", "description": "Optional exact function/interface-override graph name or path filter (case-insensitive). Matches only graphs of kind function or interface (for example GetCellState)." }
  },
  "required": ["assetPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString AssetPath = GetStringParam(Params, TEXT("assetPath"));
		if (AssetPath.IsEmpty()) return MakeErrorJson(TEXT("assetPath is required"));
		FString Error;
		FAssetData Data;
		UObject* Asset = ResolveAsset(AssetPath, &Data, &Error);
		if (!Asset) return MakeErrorJson(Error);
		UBlueprint* BP = Cast<UBlueprint>(Asset);
		if (!BP) return MakeErrorJson(FString::Printf(TEXT("asset is not a Blueprint: %s (class %s)"), *Asset->GetPathName(), *Asset->GetClass()->GetPathName()));
		const int32 MaxNodes = FMath::Clamp(GetIntParam(Params, TEXT("maxNodesPerGraph"), 500), 1, 5000);
		return MakeJsonResult(BlueprintToJson(BP, MaxNodes, GetStringParam(Params, TEXT("graph")), GetStringParam(Params, TEXT("functionName"))));
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_add_blueprint_variable
// ---------------------------------------------------------------------------

class FDshAddBlueprintVariableTool final : public FDshMcpToolBase
{
public:
	FDshAddBlueprintVariableTool() : FDshMcpToolBase(
		TEXT("ue_add_blueprint_variable"),
		TEXT("Add a new variable to a Blueprint with full type support: bool, byte, int, int64, float/double, string, name, text; structs (Vector, Rotator, Transform, arbitrary UScriptStruct); enums; object references to any class/Blueprint (Actor, Component, another Blueprint's generated class); class references; soft object/class references; and array/set/map containers (map value type via valueType/valueTargetClass/valueStruct/valueEnum). Compiles the Blueprint; optionally saves."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "Target Blueprint asset path or asset name." },
    "name": { "type": "string", "description": "New variable name, e.g. TargetActor or HouseMaterial." },
    "type": { "type": "string", "description": "bool | byte | int | int64 | float | double | string | name | text | object | actor | class | softObject | softClass | struct | enum" },
    "targetClass": { "type": "string", "description": "For object/actor/class/softObject/softClass: class path (e.g. /Script/Engine.Actor, /Script/Engine.StaticMeshActor), a Blueprint asset path (/Game/.../BP_Thing.BP_Thing) or Blueprint asset name; for struct: optional struct name/path instead of struct; for enum: optional enum path instead of enum." },
    "struct": { "type": "string", "description": "Struct name or UScriptStruct path for type=struct, e.g. Vector, Rotator, Transform, or /Script/CoreUObject.Vector." },
    "enum": { "type": "string", "description": "UEnum path for type=enum, e.g. /Script/Engine.EBlendMode." },
    "container": { "type": "string", "enum": ["none", "array", "set", "map"], "description": "Container type (default none)." },
    "valueType": { "type": "string", "description": "Map value type when container=map; same names as type." },
    "valueTargetClass": { "type": "string", "description": "Map value class for object/class/soft reference value types." },
    "valueStruct": { "type": "string", "description": "Map value struct for valueType=struct." },
    "valueEnum": { "type": "string", "description": "Map value enum for valueType=enum." },
    "save": { "type": "boolean", "description": "If true, save the Blueprint asset after compiling (default false)." }
  },
  "required": ["assetPath", "name", "type"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString AssetPath = GetStringParam(Params, TEXT("assetPath"));
		const FString VarName = GetStringParam(Params, TEXT("name"));
		const FString TypeName = GetStringParam(Params, TEXT("type"));
		if (AssetPath.IsEmpty() || VarName.IsEmpty() || TypeName.IsEmpty()) return MakeErrorJson(TEXT("assetPath, name and type are required"));
		if (FChar::IsDigit(VarName[0])) return MakeErrorJson(FString::Printf(TEXT("invalid variable name (must not start with a digit): %s"), *VarName));
		for (const TCHAR Ch : VarName)
		{
			if (!(FChar::IsAlnum(Ch) || Ch == TEXT('_')))
			{
				return MakeErrorJson(FString::Printf(TEXT("invalid variable name (use letters, digits and underscore only): %s"), *VarName));
			}
		}

		FString Error;
		UObject* Asset = ResolveAsset(AssetPath, nullptr, &Error);
		if (!Asset) return MakeErrorJson(Error);
		UBlueprint* BP = Cast<UBlueprint>(Asset);
		if (!BP) return MakeErrorJson(FString::Printf(TEXT("asset is not a Blueprint: %s"), *Asset->GetPathName()));

		for (const FBPVariableDescription& Existing : BP->NewVariables)
		{
			if (Existing.VarName.ToString().Equals(VarName, ESearchCase::IgnoreCase)) return MakeErrorJson(FString::Printf(TEXT("variable already exists: %s"), *VarName));
		}

		FEdGraphPinType PinType;
		if (!BuildPinTypeFromSpec(TypeName, GetStringParam(Params, TEXT("targetClass")), GetStringParam(Params, TEXT("struct")), GetStringParam(Params, TEXT("enum")), PinType, Error)) return MakeErrorJson(Error);
		if (!ApplyContainerAndValueType(Params, PinType, Error)) return MakeErrorJson(Error);

		if (!FBlueprintEditorUtils::AddMemberVariable(BP, FName(*VarName), PinType))
		{
			return MakeErrorJson(FString::Printf(TEXT("UE refused to add variable '%s' (type %s). The Blueprint may be a special type or the type is invalid for variables."), *VarName, *TypeName));
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection);

		bool bSaved = false;
		if (GetBoolParam(Params, TEXT("save"), false))
		{
			if (UEditorAssetSubsystem* Assets = GEditor ? GEditor->GetEditorSubsystem<UEditorAssetSubsystem>() : nullptr)
			{
				bSaved = Assets->SaveLoadedAsset(BP, false);
			}
		}

		TSharedPtr<FJsonObject> Result = BlueprintToJson(BP, 1);
		Result->SetBoolField(TEXT("saved"), bSaved);
		Result->SetStringField(TEXT("addedVariable"), VarName);
		for (const FBPVariableDescription& Var : BP->NewVariables)
		{
			if (Var.VarName.ToString().Equals(VarName, ESearchCase::IgnoreCase))
			{
				TSharedPtr<FJsonObject> V = MakeShared<FJsonObject>();
				V->SetStringField(TEXT("name"), Var.VarName.ToString());
				V->SetObjectField(TEXT("type"), PinTypeToJson(Var.VarType));
				Result->SetObjectField(TEXT("variable"), V);
				break;
			}
		}
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_compile_blueprint
// ---------------------------------------------------------------------------

class FDshCompileBlueprintTool final : public FDshMcpToolBase
{
public:
	FDshCompileBlueprintTool() : FDshMcpToolBase(
		TEXT("ue_compile_blueprint"),
		TEXT("Compile a Blueprint and report its resulting Blueprint status (UpToDate / UpToDateWithWarnings / Error / Dirty etc.). Does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "Blueprint asset path or name." }
  },
  "required": ["assetPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString AssetPath = GetStringParam(Params, TEXT("assetPath"));
		if (AssetPath.IsEmpty()) return MakeErrorJson(TEXT("assetPath is required"));
		FString Error;
		UObject* Asset = ResolveAsset(AssetPath, nullptr, &Error);
		if (!Asset) return MakeErrorJson(Error);
		UBlueprint* BP = Cast<UBlueprint>(Asset);
		if (!BP) return MakeErrorJson(TEXT("asset is not a Blueprint"));
		FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection);
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), BP->Status != BS_Error);
		Obj->SetStringField(TEXT("assetPath"), BP->GetPathName());
		Obj->SetStringField(TEXT("status"), BlueprintStatusName(static_cast<EBlueprintStatus>(BP->Status)));
		Obj->SetStringField(TEXT("generatedClass"), BP->GeneratedClass ? BP->GeneratedClass->GetPathName() : FString());
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_read_material
// ---------------------------------------------------------------------------

class FDshReadMaterialTool final : public FDshMcpToolBase
{
public:
	FDshReadMaterialTool() : FDshMcpToolBase(
		TEXT("ue_read_material"),
		TEXT("Read a Material, Material Function or Material Instance asset. For UMaterial returns material domain/blend/two-sided info, every expression node with class/caption/parameter values and input-output connections, and material property (BaseColor/Metallic/Roughness/Emissive/Opacity/Normal...) connections. For MaterialInstanceConstant returns parent, scalar/vector/texture parameter overrides."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "Material / MaterialInstanceConstant asset path or name." }
  },
  "required": ["assetPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString AssetPath = GetStringParam(Params, TEXT("assetPath"));
		if (AssetPath.IsEmpty()) return MakeErrorJson(TEXT("assetPath is required"));
		FString Error;
		UObject* Asset = ResolveAsset(AssetPath, nullptr, &Error);
		if (!Asset) return MakeErrorJson(Error);

		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("assetPath"), Asset->GetPathName());
		Obj->SetStringField(TEXT("class"), Asset->GetClass()->GetPathName());

		if (UMaterial* Mat = Cast<UMaterial>(Asset))
		{
			Obj->SetStringField(TEXT("kind"), TEXT("Material"));
			Obj->SetNumberField(TEXT("materialDomain"), static_cast<int32>(Mat->MaterialDomain));
			Obj->SetNumberField(TEXT("blendMode"), static_cast<int32>(Mat->BlendMode));
			Obj->SetBoolField(TEXT("twoSided"), Mat->IsTwoSided());
			Obj->SetNumberField(TEXT("opacityMaskClipValue"), Mat->OpacityMaskClipValue);

			UMaterialEditingLibrary* Library = nullptr; // functions are static; no instance needed
			(void)Library;
			TArray<UMaterialExpression*> Expressions = UMaterialEditingLibrary::GetMaterialExpressions(Mat);
			TMap<UMaterialExpression*, FString> Ids;
			for (int32 Index = 0; Index < Expressions.Num(); ++Index)
			{
				if (Expressions[Index]) Ids.Add(Expressions[Index], FString::Printf(TEXT("expr_%d"), Index));
			}

			TArray<TSharedPtr<FJsonValue>> ExprRows;
			for (int32 Index = 0; Index < Expressions.Num(); ++Index)
			{
				UMaterialExpression* Expr = Expressions[Index];
				if (!Expr) continue;
				TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
				E->SetStringField(TEXT("id"), Ids.FindRef(Expr));
				E->SetStringField(TEXT("name"), Expr->GetName());
				E->SetStringField(TEXT("class"), Expr->GetClass()->GetPathName());
				E->SetStringField(TEXT("description"), Expr->GetDescription());
				E->SetNumberField(TEXT("x"), Expr->MaterialExpressionEditorX);
				E->SetNumberField(TEXT("y"), Expr->MaterialExpressionEditorY);
				if (UMaterialExpressionParameter* Param = Cast<UMaterialExpressionParameter>(Expr))
				{
					E->SetStringField(TEXT("parameterName"), Param->GetParameterName().ToString());
					if (UMaterialExpressionScalarParameter* Scalar = Cast<UMaterialExpressionScalarParameter>(Expr))
					{
						E->SetStringField(TEXT("parameterKind"), TEXT("scalar"));
						E->SetNumberField(TEXT("defaultValue"), Scalar->DefaultValue);
					}
					else if (UMaterialExpressionVectorParameter* Vector = Cast<UMaterialExpressionVectorParameter>(Expr))
					{
						E->SetStringField(TEXT("parameterKind"), TEXT("vector"));
						TSharedPtr<FJsonObject> Color = MakeShared<FJsonObject>();
						Color->SetNumberField(TEXT("r"), Vector->DefaultValue.R);
						Color->SetNumberField(TEXT("g"), Vector->DefaultValue.G);
						Color->SetNumberField(TEXT("b"), Vector->DefaultValue.B);
						Color->SetNumberField(TEXT("a"), Vector->DefaultValue.A);
						E->SetObjectField(TEXT("defaultValue"), Color);
					}
				}

				TArray<TSharedPtr<FJsonValue>> Inputs;
				for (FExpressionInputIterator It{ Expr }; It; ++It)
				{
					FExpressionInput* In = It.Input;
					if (!In || !In->Expression) continue;
					TSharedPtr<FJsonObject> InObj = MakeShared<FJsonObject>();
					InObj->SetNumberField(TEXT("index"), It.Index);
					if (!In->InputName.IsNone()) InObj->SetStringField(TEXT("name"), In->InputName.ToString());
					InObj->SetStringField(TEXT("expressionId"), Ids.FindRef(In->Expression));
					InObj->SetStringField(TEXT("expressionClass"), In->Expression->GetClass()->GetPathName());
					InObj->SetNumberField(TEXT("outputIndex"), In->OutputIndex);
					Inputs.Add(MakeShared<FJsonValueObject>(InObj));
				}
				E->SetArrayField(TEXT("inputs"), Inputs);
				ExprRows.Add(MakeShared<FJsonValueObject>(E));
			}
			Obj->SetNumberField(TEXT("expressionCount"), Expressions.Num());
			Obj->SetArrayField(TEXT("expressions"), ExprRows);

			struct FPropEntry { EMaterialProperty Property; const TCHAR* Name; };
			static const FPropEntry Props[] = {
				{ MP_BaseColor, TEXT("BaseColor") },
				{ MP_Metallic, TEXT("Metallic") },
				{ MP_Specular, TEXT("Specular") },
				{ MP_Roughness, TEXT("Roughness") },
				{ MP_EmissiveColor, TEXT("EmissiveColor") },
				{ MP_Opacity, TEXT("Opacity") },
				{ MP_OpacityMask, TEXT("OpacityMask") },
				{ MP_Normal, TEXT("Normal") },
				{ MP_AmbientOcclusion, TEXT("AmbientOcclusion") },
				{ MP_WorldPositionOffset, TEXT("WorldPositionOffset") },
				{ MP_SubsurfaceColor, TEXT("SubsurfaceColor") },
				{ MP_Refraction, TEXT("Refraction") },
			};
			TArray<TSharedPtr<FJsonValue>> PropRows;
			for (const FPropEntry& Entry : Props)
			{
				if (UMaterialExpression* InExpr = UMaterialEditingLibrary::GetMaterialPropertyInputNode(Mat, Entry.Property))
				{
					TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("property"), Entry.Name);
					P->SetStringField(TEXT("expressionId"), Ids.FindRef(InExpr));
					P->SetStringField(TEXT("outputName"), UMaterialEditingLibrary::GetMaterialPropertyInputNodeOutputName(Mat, Entry.Property));
					PropRows.Add(MakeShared<FJsonValueObject>(P));
				}
			}
			Obj->SetArrayField(TEXT("propertyConnections"), PropRows);
			return MakeJsonResult(Obj);
		}

		if (UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(Asset))
		{
			Obj->SetStringField(TEXT("kind"), TEXT("MaterialInstanceConstant"));
			Obj->SetStringField(TEXT("parent"), MIC->Parent ? MIC->Parent->GetPathName() : FString());
			TArray<TSharedPtr<FJsonValue>> Scalars;
			for (const FScalarParameterValue& Value : MIC->ScalarParameterValues)
			{
				TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
				P->SetStringField(TEXT("name"), Value.ParameterInfo.Name.ToString());
				P->SetNumberField(TEXT("value"), Value.ParameterValue);
				Scalars.Add(MakeShared<FJsonValueObject>(P));
			}
			Obj->SetArrayField(TEXT("scalarParameters"), Scalars);
			TArray<TSharedPtr<FJsonValue>> Vectors;
			for (const FVectorParameterValue& Value : MIC->VectorParameterValues)
			{
				TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
				P->SetStringField(TEXT("name"), Value.ParameterInfo.Name.ToString());
				TSharedPtr<FJsonObject> Color = MakeShared<FJsonObject>();
				Color->SetNumberField(TEXT("r"), Value.ParameterValue.R);
				Color->SetNumberField(TEXT("g"), Value.ParameterValue.G);
				Color->SetNumberField(TEXT("b"), Value.ParameterValue.B);
				Color->SetNumberField(TEXT("a"), Value.ParameterValue.A);
				P->SetObjectField(TEXT("value"), Color);
				Vectors.Add(MakeShared<FJsonValueObject>(P));
			}
			Obj->SetArrayField(TEXT("vectorParameters"), Vectors);
			TArray<TSharedPtr<FJsonValue>> Textures;
			for (const FTextureParameterValue& Value : MIC->TextureParameterValues)
			{
				TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
				P->SetStringField(TEXT("name"), Value.ParameterInfo.Name.ToString());
				P->SetStringField(TEXT("value"), Value.ParameterValue ? Value.ParameterValue->GetPathName() : FString());
				Textures.Add(MakeShared<FJsonValueObject>(P));
			}
			Obj->SetArrayField(TEXT("textureParameters"), Textures);
			return MakeJsonResult(Obj);
		}

		if (UMaterialInterface* Interface = Cast<UMaterialInterface>(Asset))
		{
			Obj->SetStringField(TEXT("kind"), TEXT("MaterialInterface"));
			if (UMaterialInterface* Base = Interface->GetBaseMaterial()) Obj->SetStringField(TEXT("baseMaterial"), Base->GetPathName());
			return MakeJsonResult(Obj);
		}

		return MakeErrorJson(FString::Printf(TEXT("asset is not a material-family object: %s (class %s)"), *Asset->GetPathName(), *Asset->GetClass()->GetPathName()));
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_save_asset
// ---------------------------------------------------------------------------

class FDshSaveAssetTool final : public FDshMcpToolBase
{
public:
	FDshSaveAssetTool() : FDshMcpToolBase(
		TEXT("ue_save_asset"),
		TEXT("Save one loaded asset to disk (e.g. after compiling a Blueprint or editing a Material). Returns whether the save succeeded."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "Asset path to save." }
  },
  "required": ["assetPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString AssetPath = GetStringParam(Params, TEXT("assetPath"));
		if (AssetPath.IsEmpty()) return MakeErrorJson(TEXT("assetPath is required"));
		FString Error;
		UObject* Asset = ResolveAsset(AssetPath, nullptr, &Error);
		if (!Asset) return MakeErrorJson(Error);
		UEditorAssetSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UEditorAssetSubsystem>() : nullptr;
		if (!Sub) return MakeErrorJson(TEXT("EditorAssetSubsystem unavailable"));
		const bool bSaved = Sub->SaveLoadedAsset(Asset, false);
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), bSaved);
		Obj->SetStringField(TEXT("assetPath"), Asset->GetPathName());
		Obj->SetBoolField(TEXT("saved"), bSaved);
		if (!bSaved) Obj->SetStringField(TEXT("error"), TEXT("SaveLoadedAsset returned false"));
		return MakeJsonResult(Obj);
	}
};

void AddDshEditorTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshGetEditorStateTool>());
	OutTools.Add(MakeShared<FDshListAssetsTool>());
	OutTools.Add(MakeShared<FDshReadBlueprintTool>());
	OutTools.Add(MakeShared<FDshAddBlueprintVariableTool>());
	OutTools.Add(MakeShared<FDshCompileBlueprintTool>());
	OutTools.Add(MakeShared<FDshReadMaterialTool>());
	OutTools.Add(MakeShared<FDshSaveAssetTool>());
}
