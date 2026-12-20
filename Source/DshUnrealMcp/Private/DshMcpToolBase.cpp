#include "DshMcpToolBase.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Engine/Blueprint.h"
#include "ModelContextProtocolToolResults.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/Class.h"

DEFINE_LOG_CATEGORY(LogDshUnrealMcp);

FDshMcpToolBase::FDshMcpToolBase(const FString& InName, const FString& InDescription, const TCHAR* InSchemaJson)
	: Name(InName)
	, Description(InDescription)
{
	Schema = ParseJsonString(InSchemaJson);
	if (!Schema.IsValid())
	{
		Schema = MakeShared<FJsonObject>();
		Schema->SetStringField(TEXT("type"), TEXT("object"));
	}
}

TSharedPtr<FJsonObject> ParseJsonString(const FString& Json)
{
	TSharedPtr<FJsonObject> Obj;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Obj))
	{
		UE_LOG(LogDshUnrealMcp, Warning, TEXT("Invalid JSON schema: %s"), *Json);
		return nullptr;
	}
	return Obj;
}

FString StringifyJson(const TSharedPtr<FJsonObject>& Obj)
{
	FString Out;
	if (!Obj.IsValid()) return TEXT("{}");
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(Obj.ToSharedRef(), Writer);
	return Out;
}

FModelContextProtocolToolResult MakeJsonResult(const TSharedPtr<FJsonObject>& Obj)
{
	return UE::ModelContextProtocol::MakeTextResult(StringifyJson(Obj));
}

FModelContextProtocolToolResult MakeErrorJson(const FString& Message)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetBoolField(TEXT("ok"), false);
	Obj->SetStringField(TEXT("error"), Message);
	return UE::ModelContextProtocol::MakeErrorResult(StringifyJson(Obj));
}

FString GetStringParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, const FString& Default)
{
	FString Value;
	if (Params.IsValid() && Params->TryGetStringField(Key, Value)) return Value;
	return Default;
}

bool GetBoolParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, bool Default)
{
	bool Value = Default;
	if (Params.IsValid() && Params->TryGetBoolField(Key, Value)) return Value;
	return Default;
}

int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, int32 Default)
{
	double Value = Default;
	if (Params.IsValid() && Params->TryGetNumberField(Key, Value)) return static_cast<int32>(Value);
	return Default;
}

bool TryGetVectorParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, FVector& Out)
{
	const TSharedPtr<FJsonObject>* Obj = nullptr;
	if (!Params.IsValid() || !Params->TryGetObjectField(Key, Obj) || !Obj || !Obj->IsValid()) return false;
	double X = 0.0, Y = 0.0, Z = 0.0;
	(*Obj)->TryGetNumberField(TEXT("x"), X);
	(*Obj)->TryGetNumberField(TEXT("y"), Y);
	(*Obj)->TryGetNumberField(TEXT("z"), Z);
	Out = FVector(X, Y, Z);
	return true;
}

bool TryGetRotatorParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, FRotator& Out)
{
	const TSharedPtr<FJsonObject>* Obj = nullptr;
	if (!Params.IsValid() || !Params->TryGetObjectField(Key, Obj) || !Obj || !Obj->IsValid()) return false;
	double Pitch = 0.0, Yaw = 0.0, Roll = 0.0;
	(*Obj)->TryGetNumberField(TEXT("pitch"), Pitch);
	(*Obj)->TryGetNumberField(TEXT("yaw"), Yaw);
	(*Obj)->TryGetNumberField(TEXT("roll"), Roll);
	Out = FRotator(Pitch, Yaw, Roll);
	return true;
}

static FString NormalizeAssetInput(const FString& In)
{
	FString Result = In.TrimStartAndEnd();
	Result.ReplaceInline(TEXT("\\"), TEXT("/"));
	return Result;
}

UObject* ResolveAsset(const FString& Input, FAssetData* OutData, FString* OutError)
{
	const FString Wanted = NormalizeAssetInput(Input);
	if (Wanted.IsEmpty())
	{
		if (OutError) *OutError = TEXT("asset path is empty");
		return nullptr;
	}

	// Direct class/object path such as /Script/... is not an asset. Try it anyway.
	if (Wanted.StartsWith(TEXT("/Script/")))
	{
		if (UObject* Direct = LoadObject<UObject>(nullptr, *Wanted, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Direct;
		}
	}

	FAssetRegistryModule& Module = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& Registry = Module.Get();

	// Package path lookup. Strip the object part of a full object path.
	FString PackageName = Wanted;
	if (Wanted.StartsWith(TEXT("/")))
	{
		int32 DotIndex = INDEX_NONE;
		if (Wanted.FindChar(TEXT('.'), DotIndex)) PackageName = Wanted.Left(DotIndex);
		TArray<FAssetData> ByPackage;
		// Include in-memory (unsaved) assets too; duplicates/creates are often not on disk yet.
		Registry.GetAssetsByPackageName(FName(*PackageName), ByPackage, false);
		for (const FAssetData& Data : ByPackage)
		{
			if (UObject* Loaded = Data.GetAsset())
			{
				if (OutData) *OutData = Data;
				return Loaded;
			}
		}
	}

	// Fall back to a /Game asset-name search (lets callers use "BP_house").
	FString SearchName = Wanted;
	if (SearchName.StartsWith(TEXT("/")))
	{
		int32 Slash = INDEX_NONE;
		if (SearchName.FindLastChar(TEXT('/'), Slash)) SearchName = SearchName.Mid(Slash + 1);
	}
	TArray<FAssetData> AllGameAssets;
	Registry.GetAssetsByPath(FName(TEXT("/Game")), AllGameAssets, true);
	TArray<FString> Candidates;
	for (const FAssetData& Data : AllGameAssets)
	{
		const FString AssetName = Data.AssetName.ToString();
		if (AssetName.Equals(SearchName, ESearchCase::IgnoreCase)
			|| (Wanted.StartsWith(TEXT("BP_")) && AssetName.Equals(SearchName, ESearchCase::IgnoreCase)))
		{
			if (UObject* Loaded = Data.GetAsset())
			{
				if (OutData) *OutData = Data;
				return Loaded;
			}
		}
		if (Candidates.Num() < 12 && AssetName.Contains(SearchName, ESearchCase::IgnoreCase)) Candidates.AddUnique(Data.GetObjectPathString());
	}
	if (OutError)
	{
		*OutError = FString::Printf(TEXT("asset not found: %s"), *Wanted);
		if (Candidates.Num() > 0) *OutError += FString::Printf(TEXT("; candidates: %s"), *FString::Join(Candidates, TEXT(", ")));
	}
	return nullptr;
}

UClass* ResolveClass(const FString& Input, FString* OutError)
{
	const FString Wanted = NormalizeAssetInput(Input);
	if (Wanted.IsEmpty())
	{
		if (OutError) *OutError = TEXT("class path is empty");
		return nullptr;
	}

	if (UClass* DirectClass = LoadObject<UClass>(nullptr, *Wanted, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return DirectClass;
	}

	// Try as a project asset: blueprint asset, generated class or a Blueprint asset by name.
	FAssetData Data;
	FString AssetError;
	if (UObject* Asset = ResolveAsset(Wanted, &Data, &AssetError))
	{
		if (UClass* AsClass = Cast<UClass>(Asset)) return AsClass;
		if (UBlueprint* BP = Cast<UBlueprint>(Asset))
		{
			if (BP->GeneratedClass) return BP->GeneratedClass;
			if (BP->SkeletonGeneratedClass) return BP->SkeletonGeneratedClass;
		}
	}

	// Common native class shorthand, e.g. "Actor", "StaticMeshActor".
	FString EngineClassPath = Wanted;
	if (!EngineClassPath.StartsWith(TEXT("/Script/")))
	{
		EngineClassPath = FString::Printf(TEXT("/Script/Engine.%s"), *Wanted);
	}
	if (UClass* NativeClass = LoadObject<UClass>(nullptr, *EngineClassPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return NativeClass;
	}

	// Blueprint generated class name shorthand: BP_Foo_C -> find asset BP_Foo.
	FString BpName = Wanted;
	if (BpName.EndsWith(TEXT("_C"))) BpName.LeftChopInline(2);
	FAssetRegistryModule& Module = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& Registry = Module.Get();
	TArray<FAssetData> Assets;
	Registry.GetAssetsByPath(FName(TEXT("/Game")), Assets, true);
	for (const FAssetData& AssetData : Assets)
	{
		if (!AssetData.AssetName.ToString().Equals(BpName, ESearchCase::IgnoreCase)) continue;
		UObject* Asset = AssetData.GetAsset();
		if (UBlueprint* BP = Cast<UBlueprint>(Asset))
		{
			if (BP->GeneratedClass) return BP->GeneratedClass;
			if (BP->SkeletonGeneratedClass) return BP->SkeletonGeneratedClass;
		}
		if (UClass* AsClass = Cast<UClass>(Asset)) return AsClass;
	}

	if (OutError)
	{
		*OutError = FString::Printf(TEXT("class not found: %s (use a /Script/Module.Class path, a /Game/... blueprint asset path, or a blueprint asset name)"), *Wanted);
	}
	return nullptr;
}

FString ObjectClassPath(const UObject* Obj)
{
	return Obj ? Obj->GetClass()->GetPathName() : FString();
}

TSharedPtr<FJsonObject> VectorToJson(const FVector& V)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetNumberField(TEXT("x"), V.X);
	Obj->SetNumberField(TEXT("y"), V.Y);
	Obj->SetNumberField(TEXT("z"), V.Z);
	return Obj;
}

TSharedPtr<FJsonObject> RotatorToJson(const FRotator& R)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetNumberField(TEXT("pitch"), R.Pitch);
	Obj->SetNumberField(TEXT("yaw"), R.Yaw);
	Obj->SetNumberField(TEXT("roll"), R.Roll);
	return Obj;
}
