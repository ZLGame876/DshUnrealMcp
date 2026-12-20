#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "IModelContextProtocolTool.h"

DECLARE_LOG_CATEGORY_EXTERN(LogDshUnrealMcp, Log, All);

class FDshMcpToolBase : public IModelContextProtocolTool
{
public:
	FDshMcpToolBase(const FString& InName, const FString& InDescription, const TCHAR* InSchemaJson);

	virtual FString GetName() const override { return Name; }
	virtual FString GetDescription() const override { return Description; }
	virtual TSharedPtr<FJsonObject> GetInputJsonSchema() const override { return Schema; }

protected:
	FString Name;
	FString Description;
	TSharedPtr<FJsonObject> Schema;
};

FModelContextProtocolToolResult MakeJsonResult(const TSharedPtr<FJsonObject>& Obj);
FModelContextProtocolToolResult MakeErrorJson(const FString& Message);
TSharedPtr<FJsonObject> ParseJsonString(const FString& Json);
FString StringifyJson(const TSharedPtr<FJsonObject>& Obj);

FString GetStringParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, const FString& Default = FString());
bool GetBoolParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, bool Default);
int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, int32 Default);
bool TryGetVectorParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, FVector& Out);
bool TryGetRotatorParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Key, FRotator& Out);

UObject* ResolveAsset(const FString& Input, FAssetData* OutData = nullptr, FString* OutError = nullptr);
UClass* ResolveClass(const FString& Input, FString* OutError = nullptr);
FString ObjectClassPath(const UObject* Obj);
TSharedPtr<FJsonObject> VectorToJson(const FVector& V);
TSharedPtr<FJsonObject> RotatorToJson(const FRotator& R);

// Generic reflection helpers shared by property/material tools.
bool SetObjectPropertiesFromJson(UObject* Obj, const TSharedPtr<FJsonObject>& Values, FString& OutError);
TSharedPtr<FJsonObject> GetObjectPropertiesAsJson(UObject* Obj, const TArray<FString>& RequestedNames, int32 MaxProps, TArray<FString>* OutNotFound = nullptr);
UObject* ResolveObjectReference(const FString& ObjectPath, const FString& ComponentName, FString& OutError);

// Shared Blueprint pin type builder (used by blueprint variable and struct asset tools).
struct FEdGraphPinType;
bool BuildPinTypeFromSpec(const FString& TypeNameRaw, const FString& TargetClass, const FString& StructName, const FString& EnumName, FEdGraphPinType& Out, FString& OutError);
bool ApplyContainerAndValueType(const TSharedPtr<FJsonObject>& Params, FEdGraphPinType& Out, FString& OutError);
