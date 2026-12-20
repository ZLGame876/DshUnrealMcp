#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "AssetToolsModule.h"
#include "EdGraph/EdGraphPin.h"
#include "Engine/DataTable.h"
#include "Engine/UserDefinedEnum.h"
#include "Factories/DataTableFactory.h"
#include "Factories/EnumFactory.h"
#include "Factories/StructureFactory.h"
#include "IAssetTools.h"
#include "JsonObjectConverter.h"
#include "Kismet2/EnumEditorUtils.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

static FString GetFieldString(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
{
	FString Value;
	if (Obj.IsValid()) Obj->TryGetStringField(Key, Value);
	return Value;
}

static bool ValidateAssetNameAndFolder(const FString& FolderPath, const FString& AssetName, FString& OutError)
{
	if (AssetName.IsEmpty()) { OutError = TEXT("assetName is required"); return false; }
	if (AssetName.Contains(TEXT("/")) || AssetName.Contains(TEXT("\\")) || AssetName.Contains(TEXT(".")))
	{
		OutError = TEXT("assetName must be a plain name without slashes or dots");
		return false;
	}
	if (FolderPath.IsEmpty() || !FolderPath.StartsWith(TEXT("/")))
	{
		OutError = TEXT("folderPath must be a long package path starting with / (e.g. /Game/Data)");
		return false;
	}
	FString CleanFolder = FolderPath;
	while (CleanFolder.EndsWith(TEXT("/"))) CleanFolder.LeftChopInline(1);
	if (!FPackageName::IsValidLongPackageName(CleanFolder + TEXT("/") + AssetName))
	{
		OutError = FString::Printf(TEXT("invalid asset package path: %s/%s"), *CleanFolder, *AssetName);
		return false;
	}
	return true;
}

static TSharedPtr<FJsonObject> PinTypeToSummaryJson(const FEdGraphPinType& Pin)
{
	TSharedPtr<FJsonObject> Type = MakeShared<FJsonObject>();
	Type->SetStringField(TEXT("category"), Pin.PinCategory.ToString());
	if (!Pin.PinSubCategory.IsNone()) Type->SetStringField(TEXT("subCategory"), Pin.PinSubCategory.ToString());
	if (Pin.PinSubCategoryObject.IsValid()) Type->SetStringField(TEXT("subObject"), Pin.PinSubCategoryObject->GetPathName());
	FString Container = TEXT("none");
	switch (Pin.ContainerType)
	{
	case EPinContainerType::Array: Container = TEXT("array"); break;
	case EPinContainerType::Set: Container = TEXT("set"); break;
	case EPinContainerType::Map:
		Container = TEXT("map");
		Type->SetStringField(TEXT("valueCategory"), Pin.PinValueType.TerminalCategory.ToString());
		if (Pin.PinValueType.TerminalSubCategoryObject.IsValid()) Type->SetStringField(TEXT("valueSubObject"), Pin.PinValueType.TerminalSubCategoryObject->GetPathName());
		break;
	default: break;
	}
	Type->SetStringField(TEXT("container"), Container);
	return Type;
}

static UScriptStruct* ResolveRowStructAsset(const FString& Input, FString& OutError)
{
	FString Path = Input.TrimStartAndEnd();
	if (Path.IsEmpty()) { OutError = TEXT("rowStruct is required (e.g. /Game/Data/S_Item.S_Item)"); return nullptr; }
	UScriptStruct* Struct = LoadObject<UScriptStruct>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Struct)
	{
		UObject* Asset = ResolveAsset(Path, nullptr, &OutError);
		Struct = Cast<UScriptStruct>(Asset);
	}
	if (!Struct && !Path.Contains(TEXT("/")))
	{
		Struct = LoadObject<UScriptStruct>(nullptr, *FString::Printf(TEXT("/Script/CoreUObject.%s"), *Path), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Struct) Struct = LoadObject<UScriptStruct>(nullptr, *FString::Printf(TEXT("/Script/Engine.%s"), *Path), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Struct)
	{
		OutError = FString::Printf(TEXT("row struct not found: %s (create a User Defined Struct first and pass its asset path)"), *Input);
		return nullptr;
	}
	return Struct;
}

// ---------------------------------------------------------------------------
// Tool: ue_create_user_defined_struct
// ---------------------------------------------------------------------------

class FDshCreateUserDefinedStructTool final : public FDshMcpToolBase
{
public:
	FDshCreateUserDefinedStructTool() : FDshMcpToolBase(
		TEXT("ue_create_user_defined_struct"),
		TEXT("Create a new User Defined Struct asset in the project. Optional fields adds members immediately; each field object accepts the same type spec as ue_add_blueprint_variable: name, type (bool, byte, int, int64, float, double/float32, string, name, text, Vector, Rotator, Transform, struct, enum, object/actor, class, softObject, softClass), targetClass (for object/actor/class/soft refs), struct (path for type=struct), enum (path for type=enum), container (none/array/set/map; map uses valueType/valueTargetClass/valueStruct/valueEnum), defaultValue (UE import text, optional). Compiles the struct and marks it dirty; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "folderPath": { "type": "string", "description": "Long package folder path, e.g. /Game/Data." },
    "assetName": { "type": "string", "description": "New struct asset name, e.g. S_ItemRow." },
    "fields": {
      "type": "array",
      "description": "Optional member fields to add.",
      "items": {
        "type": "object",
        "properties": {
          "name": { "type": "string" },
          "type": { "type": "string", "description": "Type name, e.g. int, float, string, Vector, actor, object, class, struct, enum, softObject, softClass." },
          "targetClass": { "type": "string", "description": "For object/actor/class/soft reference types: allowed class or blueprint class path/name." },
          "struct": { "type": "string", "description": "Struct path for type=struct." },
          "enum": { "type": "string", "description": "Enum path for type=enum." },
          "container": { "type": "string", "enum": ["none", "array", "set", "map"] },
          "valueType": { "type": "string", "description": "Map value type when container=map." },
          "valueTargetClass": { "type": "string" },
          "valueStruct": { "type": "string" },
          "valueEnum": { "type": "string" },
          "defaultValue": { "type": "string", "description": "Optional UE import-text default value, e.g. 10 or X=1.0 Y=2.0 Z=3.0." }
        },
        "required": ["name", "type"]
      }
    }
  },
  "required": ["folderPath", "assetName"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString FolderPath = GetStringParam(Params, TEXT("folderPath"));
		const FString AssetName = GetStringParam(Params, TEXT("assetName"));
		FString Error;
		if (!ValidateAssetNameAndFolder(FolderPath, AssetName, Error)) return MakeErrorJson(Error);

		struct FFieldSpec { FString FieldName; FEdGraphPinType PinType; FString DefaultValue; };
		TArray<FFieldSpec> Specs;
		const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
		if (Params.IsValid() && Params->TryGetArrayField(TEXT("fields"), Fields) && Fields)
		{
			for (int32 Index = 0; Index < Fields->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject> FieldObj = (*Fields)[Index].IsValid() ? (*Fields)[Index]->AsObject() : nullptr;
				if (!FieldObj.IsValid()) { return MakeErrorJson(FString::Printf(TEXT("fields[%d] must be an object"), Index)); }
				const FString FieldName = GetFieldString(FieldObj, TEXT("name")).TrimStartAndEnd();
				if (FieldName.IsEmpty()) return MakeErrorJson(FString::Printf(TEXT("fields[%d].name is required"), Index));
				for (const FFieldSpec& Existing : Specs)
				{
					if (Existing.FieldName.Equals(FieldName, ESearchCase::IgnoreCase)) return MakeErrorJson(FString::Printf(TEXT("duplicate field name: %s"), *FieldName));
				}
				FFieldSpec Spec;
				Spec.FieldName = FieldName;
				if (!BuildPinTypeFromSpec(GetFieldString(FieldObj, TEXT("type")), GetFieldString(FieldObj, TEXT("targetClass")), GetFieldString(FieldObj, TEXT("struct")), GetFieldString(FieldObj, TEXT("enum")), Spec.PinType, Error))
				{
					return MakeErrorJson(FString::Printf(TEXT("fields[%d] (%s): %s"), Index, *FieldName, *Error));
				}
				if (!ApplyContainerAndValueType(FieldObj, Spec.PinType, Error))
				{
					return MakeErrorJson(FString::Printf(TEXT("fields[%d] (%s): %s"), Index, *FieldName, *Error));
				}
				Spec.DefaultValue = GetFieldString(FieldObj, TEXT("defaultValue"));
				Specs.Add(MoveTemp(Spec));
			}
		}

		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
		UStructureFactory* Factory = NewObject<UStructureFactory>();
		UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(AssetTools.CreateAsset(AssetName, FolderPath, UUserDefinedStruct::StaticClass(), Factory));
		if (!Struct) return MakeErrorJson(FString::Printf(TEXT("CreateAsset returned null for %s/%s (asset may already exist)"), *FolderPath, *AssetName));

		// The engine gives a brand-new User Defined Struct a default bool 'MemberVar_0'.
		// It cannot be removed while it is the only member, so remember its guid, add the
		// requested fields, then remove the auto default field so only requested fields remain.
		TArray<FGuid> AutoDefaultGuids;
		if (Specs.Num() > 0)
		{
			for (const FStructVariableDescription& AutoVariable : FStructureEditorUtils::GetVarDesc(Struct))
			{
				AutoDefaultGuids.Add(AutoVariable.VarGuid);
			}
		}

		TArray<FString> AddedNames;
		for (const FFieldSpec& Spec : Specs)
		{
			if (!FStructureEditorUtils::AddVariable(Struct, Spec.PinType))
			{
				return MakeErrorJson(FString::Printf(TEXT("created struct %s but AddVariable failed for field %s"), *Struct->GetPathName(), *Spec.FieldName));
			}
			TArray<FStructVariableDescription>& Descriptions = FStructureEditorUtils::GetVarDesc(Struct);
			if (Descriptions.Num() == 0) return MakeErrorJson(FString::Printf(TEXT("AddVariable for %s did not append a variable description"), *Spec.FieldName));
			const FGuid NewGuid = Descriptions.Last().VarGuid;
			if (!FStructureEditorUtils::RenameVariable(Struct, NewGuid, Spec.FieldName))
			{
				return MakeErrorJson(FString::Printf(TEXT("created struct %s but RenameVariable failed for field %s"), *Struct->GetPathName(), *Spec.FieldName));
			}
			if (!Spec.DefaultValue.IsEmpty())
			{
				if (!FStructureEditorUtils::ChangeVariableDefaultValue(Struct, NewGuid, Spec.DefaultValue))
				{
					return MakeErrorJson(FString::Printf(TEXT("field %s was added but setting defaultValue failed"), *Spec.FieldName));
				}
			}
			AddedNames.Add(Spec.FieldName);
		}
		for (const FGuid& AutoGuid : AutoDefaultGuids)
		{
			FStructureEditorUtils::RemoveVariable(Struct, AutoGuid);
		}
		FStructureEditorUtils::CompileStructure(Struct);
		Struct->MarkPackageDirty();

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("assetPath"), Struct->GetPathName());
		Result->SetStringField(TEXT("class"), Struct->GetClass()->GetPathName());
		TArray<TSharedPtr<FJsonValue>> FieldRows;
		for (const FStructVariableDescription& FieldDescription : FStructureEditorUtils::GetVarDesc(Struct))
		{
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("name"), FieldDescription.FriendlyName);
			Row->SetStringField(TEXT("varName"), FieldDescription.VarName.ToString());
			Row->SetStringField(TEXT("guid"), FieldDescription.VarGuid.ToString());
			Row->SetObjectField(TEXT("type"), PinTypeToSummaryJson(FieldDescription.ToPinType()));
			Row->SetStringField(TEXT("defaultValue"), FieldDescription.CurrentDefaultValue.IsEmpty() ? FieldDescription.DefaultValue : FieldDescription.CurrentDefaultValue);
			FieldRows.Add(MakeShared<FJsonValueObject>(Row));
		}
		Result->SetArrayField(TEXT("fields"), FieldRows);
		Result->SetNumberField(TEXT("fieldCount"), FieldRows.Num());
		Result->SetNumberField(TEXT("addedFieldCount"), AddedNames.Num());
		Result->SetStringField(TEXT("note"), TEXT("Struct created/compiled in memory; call ue_save_asset with assetPath to persist."));
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_create_user_defined_enum
// ---------------------------------------------------------------------------

class FDshCreateUserDefinedEnumTool final : public FDshMcpToolBase
{
public:
	FDshCreateUserDefinedEnumTool() : FDshMcpToolBase(
		TEXT("ue_create_user_defined_enum"),
		TEXT("Create a new User Defined Enum asset in the project. Optional enumerators is an array of names or {name, displayName} objects; each creates an entry (0-based, in order). Optional bitflags=true marks the enum as bitflags. The engine stores internal names like NewEnumerator0 while display names are the strings you pass. Marks the asset dirty; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "folderPath": { "type": "string", "description": "Long package folder path, e.g. /Game/Data." },
    "assetName": { "type": "string", "description": "New enum asset name, e.g. E_ItemRarity." },
    "enumerators": {
      "type": "array",
      "description": "Optional enum entries in order: strings or {name, displayName} objects.",
      "items": {
        "oneOf": [
          { "type": "string" },
          { "type": "object", "properties": { "name": { "type": "string" }, "displayName": { "type": "string" } }, "required": ["name"] }
        ]
      }
    },
    "bitflags": { "type": "boolean", "description": "Mark the enum as bitflags (default false)." }
  },
  "required": ["folderPath", "assetName"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString FolderPath = GetStringParam(Params, TEXT("folderPath"));
		const FString AssetName = GetStringParam(Params, TEXT("assetName"));
		FString Error;
		if (!ValidateAssetNameAndFolder(FolderPath, AssetName, Error)) return MakeErrorJson(Error);

		struct FEntrySpec { FString InternalName; FString DisplayName; };
		TArray<FEntrySpec> Entries;
		const TArray<TSharedPtr<FJsonValue>>* EnumeratorValues = nullptr;
		if (Params.IsValid() && Params->TryGetArrayField(TEXT("enumerators"), EnumeratorValues) && EnumeratorValues)
		{
			for (int32 Index = 0; Index < EnumeratorValues->Num(); ++Index)
			{
				const TSharedPtr<FJsonValue>& Value = (*EnumeratorValues)[Index];
				FEntrySpec Entry;
				if (Value.IsValid() && Value->Type == EJson::String)
				{
					Entry.InternalName = Value->AsString().TrimStartAndEnd();
					Entry.DisplayName = Entry.InternalName;
				}
				else if (Value.IsValid() && Value->Type == EJson::Object)
				{
					const TSharedPtr<FJsonObject> EntryObj = Value->AsObject();
					Entry.InternalName = GetFieldString(EntryObj, TEXT("name")).TrimStartAndEnd();
					Entry.DisplayName = GetFieldString(EntryObj, TEXT("displayName")).TrimStartAndEnd();
					if (Entry.DisplayName.IsEmpty()) Entry.DisplayName = Entry.InternalName;
				}
				if (Entry.InternalName.IsEmpty()) return MakeErrorJson(FString::Printf(TEXT("enumerators[%d] has an empty name"), Index));
				for (const FEntrySpec& Existing : Entries)
				{
					if (Existing.InternalName.Equals(Entry.InternalName, ESearchCase::IgnoreCase)) return MakeErrorJson(FString::Printf(TEXT("duplicate enumerator name: %s"), *Entry.InternalName));
				}
				Entries.Add(MoveTemp(Entry));
			}
		}

		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
		UEnumFactory* Factory = NewObject<UEnumFactory>();
		UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(AssetTools.CreateAsset(AssetName, FolderPath, UUserDefinedEnum::StaticClass(), Factory));
		if (!Enum) return MakeErrorJson(FString::Printf(TEXT("CreateAsset returned null for %s/%s (asset may already exist)"), *FolderPath, *AssetName));

		for (const FEntrySpec& Entry : Entries)
		{
			FEnumEditorUtils::AddNewEnumeratorForUserDefinedEnum(Enum);
			const int32 NewIndex = Enum->NumEnums() - 2; // NumEnums includes the trailing _MAX entry
			if (NewIndex < 0) return MakeErrorJson(FString::Printf(TEXT("created enum %s but adding enumerator %s failed"), *Enum->GetPathName(), *Entry.InternalName));
			if (!FEnumEditorUtils::SetEnumeratorDisplayName(Enum, NewIndex, FText::FromString(Entry.DisplayName)))
			{
				return MakeErrorJson(FString::Printf(TEXT("created enum %s but setting display name for %s failed"), *Enum->GetPathName(), *Entry.InternalName));
			}
		}
		if (GetBoolParam(Params, TEXT("bitflags"), false))
		{
			FEnumEditorUtils::SetEnumeratorBitflagsTypeState(Enum, true);
		}
		FEnumEditorUtils::EnsureAllDisplayNamesExist(Enum);
		Enum->MarkPackageDirty();

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("assetPath"), Enum->GetPathName());
		Result->SetStringField(TEXT("class"), Enum->GetClass()->GetPathName());
		TArray<TSharedPtr<FJsonValue>> EntryRows;
		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const FString ShortName = Enum->GetNameStringByIndex(Index);
			if (ShortName.EndsWith(TEXT("_MAX")) || ShortName == TEXT("MAX")) continue;
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetNumberField(TEXT("index"), Index);
			Row->SetStringField(TEXT("internalName"), ShortName);
			Row->SetStringField(TEXT("displayName"), Enum->GetDisplayNameTextByIndex(Index).ToString());
			Row->SetNumberField(TEXT("value"), static_cast<double>(Enum->GetValueByIndex(Index)));
			EntryRows.Add(MakeShared<FJsonValueObject>(Row));
		}
		Result->SetArrayField(TEXT("enumerators"), EntryRows);
		Result->SetNumberField(TEXT("enumeratorCount"), EntryRows.Num());
		Result->SetStringField(TEXT("note"), TEXT("Enum created in memory; call ue_save_asset with assetPath to persist."));
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_create_data_table
// ---------------------------------------------------------------------------

class FDshCreateDataTableTool final : public FDshMcpToolBase
{
public:
	FDshCreateDataTableTool() : FDshMcpToolBase(
		TEXT("ue_create_data_table"),
		TEXT("Create a new DataTable asset using a row struct (User Defined Struct or any UScriptStruct asset path). Optional rows: array of {rowName, values} objects where values maps the row struct's member fields to JSON values; an object map {rowName: values} is also accepted. Missing fields keep the struct defaults. Creates the asset and adds rows in memory; call ue_save_asset to persist."),
		LR"JSON({
  "type": "object",
  "properties": {
    "folderPath": { "type": "string", "description": "Long package folder path, e.g. /Game/Data." },
    "assetName": { "type": "string", "description": "New DataTable asset name, e.g. DT_Items." },
    "rowStruct": { "type": "string", "description": "UScriptStruct asset path/name for the row type, e.g. /Game/Data/S_ItemRow.S_ItemRow." },
    "rows": {
      "description": "Optional initial rows: array of {rowName, values} objects, or an object map of rowName -> values object.",
      "oneOf": [
        {
          "type": "array",
          "items": {
            "type": "object",
            "properties": {
              "rowName": { "type": "string" },
              "values": { "type": "object", "additionalProperties": true }
            },
            "required": ["rowName", "values"]
          }
        },
        { "type": "object", "additionalProperties": { "type": "object" } }
      ]
    }
  },
  "required": ["folderPath", "assetName", "rowStruct"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString FolderPath = GetStringParam(Params, TEXT("folderPath"));
		const FString AssetName = GetStringParam(Params, TEXT("assetName"));
		const FString RowStructInput = GetStringParam(Params, TEXT("rowStruct"));
		FString Error;
		if (!ValidateAssetNameAndFolder(FolderPath, AssetName, Error)) return MakeErrorJson(Error);
		UScriptStruct* RowStruct = ResolveRowStructAsset(RowStructInput, Error);
		if (!RowStruct) return MakeErrorJson(Error);

		struct FRowSpec { FName RowName; TSharedPtr<FJsonObject> Values; };
		TArray<FRowSpec> RowSpecs;
		const TArray<TSharedPtr<FJsonValue>>* RowsArray = nullptr;
		const TSharedPtr<FJsonObject>* RowsMap = nullptr;
		if (Params.IsValid() && Params->TryGetArrayField(TEXT("rows"), RowsArray) && RowsArray)
		{
			for (int32 Index = 0; Index < RowsArray->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject> RowObj = (*RowsArray)[Index].IsValid() ? (*RowsArray)[Index]->AsObject() : nullptr;
				if (!RowObj.IsValid()) return MakeErrorJson(FString::Printf(TEXT("rows[%d] must be an object {rowName, values}"), Index));
				const FString RowName = GetFieldString(RowObj, TEXT("rowName")).TrimStartAndEnd();
				if (RowName.IsEmpty()) return MakeErrorJson(FString::Printf(TEXT("rows[%d].rowName is required"), Index));
				const TSharedPtr<FJsonObject>* ValuesPtr = nullptr;
				if (!RowObj->TryGetObjectField(TEXT("values"), ValuesPtr) || !ValuesPtr || !ValuesPtr->IsValid()) return MakeErrorJson(FString::Printf(TEXT("rows[%d] (%s) needs a values object"), Index, *RowName));
				RowSpecs.Add({FName(*RowName), *ValuesPtr});
			}
		}
		else if (Params.IsValid() && Params->TryGetObjectField(TEXT("rows"), RowsMap) && RowsMap && RowsMap->IsValid())
		{
			for (const auto& Pair : (*RowsMap)->Values)
			{
				const FString RowName = FString(*Pair.Key).TrimStartAndEnd();
				if (RowName.IsEmpty()) return MakeErrorJson(TEXT("rows map has an empty row name"));
				const TSharedPtr<FJsonObject> RowObj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
				if (!RowObj.IsValid()) return MakeErrorJson(FString::Printf(TEXT("rows['%s'] must be an object of values"), *RowName));
				RowSpecs.Add({FName(*RowName), RowObj});
			}
		}

		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
		UDataTableFactory* Factory = NewObject<UDataTableFactory>();
		Factory->Struct = RowStruct;
		UDataTable* Table = Cast<UDataTable>(AssetTools.CreateAsset(AssetName, FolderPath, UDataTable::StaticClass(), Factory));
		if (!Table) return MakeErrorJson(FString::Printf(TEXT("CreateAsset returned null for %s/%s (asset may already exist)"), *FolderPath, *AssetName));
		if (!Table->RowStruct) Table->RowStruct = RowStruct;

		for (const FRowSpec& Spec : RowSpecs)
		{
			if (Table->GetRowMap().Contains(Spec.RowName))
			{
				return MakeErrorJson(FString::Printf(TEXT("duplicate rowName: %s"), *Spec.RowName.ToString()));
			}
			uint8* RowData = static_cast<uint8*>(FMemory::Malloc(RowStruct->GetStructureSize()));
			RowStruct->InitializeStruct(RowData);
			FText FailReason;
			if (!FJsonObjectConverter::JsonObjectToUStruct(Spec.Values.ToSharedRef(), RowStruct, RowData, 0, 0, false, &FailReason))
			{
				RowStruct->DestroyStruct(RowData);
				FMemory::Free(RowData);
				return MakeErrorJson(FString::Printf(TEXT("failed to parse row %s values into %s: %s"), *Spec.RowName.ToString(), *RowStruct->GetName(), *FailReason.ToString()));
			}
			Table->AddRow(Spec.RowName, RowData, RowStruct);
			RowStruct->DestroyStruct(RowData);
			FMemory::Free(RowData);
		}
		Table->MarkPackageDirty();

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("assetPath"), Table->GetPathName());
		Result->SetStringField(TEXT("class"), Table->GetClass()->GetPathName());
		Result->SetStringField(TEXT("rowStruct"), RowStruct->GetPathName());
		TArray<TSharedPtr<FJsonValue>> RowNames;
		for (const FName& RowName : Table->GetRowNames()) RowNames.Add(MakeShared<FJsonValueString>(RowName.ToString()));
		Result->SetArrayField(TEXT("rowNames"), RowNames);
		Result->SetNumberField(TEXT("rowCount"), RowNames.Num());
		Result->SetStringField(TEXT("note"), TEXT("DataTable created in memory; call ue_save_asset with assetPath to persist."));
		return MakeJsonResult(Result);
	}
};

void AddDshAssetTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshCreateUserDefinedStructTool>());
	OutTools.Add(MakeShared<FDshCreateUserDefinedEnumTool>());
	OutTools.Add(MakeShared<FDshCreateDataTableTool>());
}
