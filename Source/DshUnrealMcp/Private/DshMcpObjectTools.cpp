#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "Components/ActorComponent.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "JsonObjectConverter.h"
#include "Subsystems/EditorActorSubsystem.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

static UActorComponent* FindActorComponentByName(AActor* Actor, const FString& ComponentName)
{
	if (!Actor || ComponentName.IsEmpty()) return nullptr;
	for (UActorComponent* Component : Actor->GetComponents())
	{
		if (!Component) continue;
		if (Component->GetName().Equals(ComponentName, ESearchCase::IgnoreCase)
			|| Component->GetFName().ToString().Equals(ComponentName, ESearchCase::IgnoreCase))
		{
			return Component;
		}
	}
	return nullptr;
}

UObject* ResolveObjectReference(const FString& ObjectPath, const FString& ComponentName, FString& OutError)
{
	const FString Wanted = ObjectPath.TrimStartAndEnd();
	if (Wanted.IsEmpty()) { OutError = TEXT("objectPath is required"); return nullptr; }

	UObject* Found = nullptr;
	UEditorActorSubsystem* Actors = GEditor ? GEditor->GetEditorSubsystem<UEditorActorSubsystem>() : nullptr;
	if (Wanted.Contains(TEXT(":")) && Actors)
	{
		Found = Actors->GetActorReference(Wanted);
	}
	if (!Found && GEditor)
	{
		if (UWorld* World = GEditor->GetEditorWorldContext().World())
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!Actor) continue;
				if (Actor->GetPathName().Equals(Wanted, ESearchCase::IgnoreCase)
					|| Actor->GetName().Equals(Wanted, ESearchCase::IgnoreCase)
#if WITH_EDITOR
					|| Actor->GetActorLabel().Equals(Wanted, ESearchCase::IgnoreCase)
#endif
					)
				{
					Found = Actor;
					break;
				}
			}
		}
	}
	if (!Found) Found = StaticLoadObject(UObject::StaticClass(), nullptr, *Wanted, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Found) Found = FindObject<UObject>(nullptr, *Wanted);
	if (!Found)
	{
		OutError = FString::Printf(TEXT("object not found: %s"), *Wanted);
		return nullptr;
	}

	if (!ComponentName.TrimStartAndEnd().IsEmpty())
	{
		AActor* Actor = Cast<AActor>(Found);
		if (!Actor)
		{
			OutError = TEXT("componentName can only be used when objectPath resolves to an Actor");
			return nullptr;
		}
		UActorComponent* Component = FindActorComponentByName(Actor, ComponentName);
		if (!Component)
		{
			OutError = FString::Printf(TEXT("component not found on actor %s: %s"), *Actor->GetName(), *ComponentName);
			return nullptr;
		}
		return Component;
	}
	return Found;
}

TSharedPtr<FJsonObject> GetObjectPropertiesAsJson(UObject* Target, const TArray<FString>& RequestedNames, int32 MaxProps, TArray<FString>* OutNotFound)
{
	TArray<FString> Names = RequestedNames;
	const int32 Limit = FMath::Clamp(MaxProps, 1, 1000);
	if (Names.Num() == 0)
	{
		for (TFieldIterator<FProperty> It(Target->GetClass()); It; ++It)
		{
			FProperty* Prop = *It;
			if (!Prop) continue;
			if (!Prop->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible)) continue;
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated)) continue;
			if (Prop->IsA<FDelegateProperty>() || Prop->IsA<FMulticastDelegateProperty>()) continue;
			if (Names.Num() >= Limit) break;
			Names.Add(Prop->GetName());
		}
	}

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Rows;
	for (const FString& Name : Names)
	{
		FProperty* Prop = FindFProperty<FProperty>(Target->GetClass(), FName(*Name));
		if (!Prop)
		{
			if (OutNotFound) OutNotFound->Add(Name);
			continue;
		}
		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("name"), Prop->GetName());
		Row->SetStringField(TEXT("type"), Prop->GetCPPType());
		TSharedPtr<FJsonValue> Value;
		try
		{
			Value = FJsonObjectConverter::UPropertyToJsonValue(Prop, Prop->ContainerPtrToValuePtr<void>(Target), 0, 0, nullptr, nullptr, EJsonObjectConversionFlags::None);
		}
		catch (...)
		{
			Value.Reset();
		}
		if (Value.IsValid()) Row->SetField(TEXT("value"), Value);
		Rows.Add(MakeShared<FJsonValueObject>(Row));
	}
	Result->SetArrayField(TEXT("properties"), Rows);
	return Result;
}

bool SetObjectPropertiesFromJson(UObject* Target, const TSharedPtr<FJsonObject>& Values, FString& OutError)
{
	if (!Target) { OutError = TEXT("object is null"); return false; }
	if (!Values.IsValid()) { OutError = TEXT("values must be a JSON object"); return false; }

	Target->Modify();
	TArray<FString> Updated;
	for (const auto& Pair : Values->Values)
	{
		FProperty* Prop = FindFProperty<FProperty>(Target->GetClass(), FName(*Pair.Key));
		if (!Prop)
		{
			OutError = FString::Printf(TEXT("property not found on %s: %s"), *Target->GetClass()->GetName(), *Pair.Key);
			return false;
		}
		if (!Pair.Value.IsValid())
		{
			OutError = FString::Printf(TEXT("value is null for property %s"), *Pair.Key);
			return false;
		}
		void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(Target);
		FText FailReason;
		if (!FJsonObjectConverter::JsonValueToUProperty(Pair.Value, Prop, ValuePtr, 0, 0, false, &FailReason))
		{
			OutError = FString::Printf(TEXT("failed to set property %s (%s): %s"), *Pair.Key, *Prop->GetCPPType(), *FailReason.ToString());
			return false;
		}
		Updated.Add(FString(*Pair.Key));
	}
	if (Updated.Num() > 0)
	{
		Target->PostEditChange();
	}
	return true;
}

// ---------------------------------------------------------------------------
// Tool: ue_get_object_properties
// ---------------------------------------------------------------------------

class FDshGetObjectPropertiesTool final : public FDshMcpToolBase
{
public:
	FDshGetObjectPropertiesTool() : FDshMcpToolBase(
		TEXT("ue_get_object_properties"),
		TEXT("Read arbitrary reflected UObject properties as JSON. objectPath can be an editor actor path/label (e.g. from ue_list_level_actors) or an asset path. Optional componentName selects a component on an Actor. Without propertyNames, returns up to maxProperties editable/BlueprintVisible non-transient properties with their UE types and JSON values (vectors as {x,y,z}, object refs as asset paths, etc.)."),
		LR"JSON({
  "type": "object",
  "properties": {
    "objectPath": { "type": "string", "description": "Actor path/label or asset path." },
    "componentName": { "type": "string", "description": "Optional component name on the actor (e.g. StaticMeshComponent0)." },
    "propertyNames": { "type": "array", "items": { "type": "string" }, "description": "Optional explicit UE property names. Omit to list editable/BlueprintVisible properties." },
    "maxProperties": { "type": "integer", "description": "Maximum properties when propertyNames is omitted (default 80, max 1000)." }
  },
  "required": ["objectPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString ObjectPath = GetStringParam(Params, TEXT("objectPath"));
		const FString ComponentName = GetStringParam(Params, TEXT("componentName"));
		FString Error;
		UObject* Target = ResolveObjectReference(ObjectPath, ComponentName, Error);
		if (!Target) return MakeErrorJson(Error);

		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* NameValues = nullptr;
		if (Params.IsValid() && Params->TryGetArrayField(TEXT("propertyNames"), NameValues) && NameValues)
		{
			for (const TSharedPtr<FJsonValue>& Value : *NameValues)
			{
				FString PropName;
				if (Value.IsValid() && Value->TryGetString(PropName) && !PropName.IsEmpty()) Names.Add(PropName);
			}
		}
		const int32 MaxProps = GetIntParam(Params, TEXT("maxProperties"), 80);
		TArray<FString> NotFound;
		TSharedPtr<FJsonObject> Props = GetObjectPropertiesAsJson(Target, Names, MaxProps, &NotFound);

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("objectPath"), Target->GetPathName());
		Result->SetStringField(TEXT("class"), Target->GetClass()->GetPathName());
		if (NotFound.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> Missing;
			for (const FString& MissingName : NotFound) Missing.Add(MakeShared<FJsonValueString>(MissingName));
			Result->SetArrayField(TEXT("notFound"), Missing);
		}
		Result->SetArrayField(TEXT("properties"), Props->GetArrayField(TEXT("properties")));
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_set_object_properties
// ---------------------------------------------------------------------------

class FDshSetObjectPropertiesTool final : public FDshMcpToolBase
{
public:
	FDshSetObjectPropertiesTool() : FDshMcpToolBase(
		TEXT("ue_set_object_properties"),
		TEXT("Set arbitrary reflected UObject properties from a JSON object. objectPath can be an actor path/label or asset path; optional componentName selects a component on an Actor. Values use UE JSON conventions: numbers for scalar/float/double/enum, booleans, strings for FString/FName/FText and object references (asset path), {x,y,z} for Vector, {pitch,yaw,roll} for Rotator, {r,g,b,a} for LinearColor, arrays/maps for container properties. Calls Modify and PostEditChange; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "objectPath": { "type": "string", "description": "Actor path/label or asset path." },
    "componentName": { "type": "string", "description": "Optional component name on the actor." },
    "values": { "type": "object", "description": "Map of UE property name -> JSON value to set.", "additionalProperties": true }
  },
  "required": ["objectPath", "values"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		const FString ObjectPath = GetStringParam(Params, TEXT("objectPath"));
		const FString ComponentName = GetStringParam(Params, TEXT("componentName"));
		const TSharedPtr<FJsonObject>* Values = nullptr;
		if (!Params.IsValid() || !Params->TryGetObjectField(TEXT("values"), Values) || !Values || !Values->IsValid())
		{
			return MakeErrorJson(TEXT("values object is required"));
		}
		FString Error;
		UObject* Target = ResolveObjectReference(ObjectPath, ComponentName, Error);
		if (!Target) return MakeErrorJson(Error);

		if (!SetObjectPropertiesFromJson(Target, *Values, Error)) return MakeErrorJson(Error);

		TArray<TSharedPtr<FJsonValue>> Updated;
		for (const auto& Pair : (*Values)->Values) Updated.Add(MakeShared<FJsonValueString>(FString(*Pair.Key)));
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("objectPath"), Target->GetPathName());
		Result->SetStringField(TEXT("class"), Target->GetClass()->GetPathName());
		Result->SetArrayField(TEXT("updated"), Updated);
		Result->SetStringField(TEXT("note"), TEXT("Properties changed in memory; call ue_save_asset for assets or save the level separately if needed."));
		return MakeJsonResult(Result);
	}
};

void AddDshObjectTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshGetObjectPropertiesTool>());
	OutTools.Add(MakeShared<FDshSetObjectPropertiesTool>());
}
