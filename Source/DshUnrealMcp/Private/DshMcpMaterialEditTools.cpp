#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "Engine/Texture.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CString.h"
#include "UObject/UObjectGlobals.h"

static UMaterial* LoadEditableMaterial(const FString& AssetPath, FString& OutError)
{
	if (AssetPath.IsEmpty()) { OutError = TEXT("materialPath is required"); return nullptr; }
	UObject* Asset = ResolveAsset(AssetPath, nullptr, &OutError);
	if (!Asset) return nullptr;
	UMaterial* Material = Cast<UMaterial>(Asset);
	if (!Material)
	{
		OutError = FString::Printf(TEXT("asset is not a UMaterial: %s (class %s)"), *Asset->GetPathName(), *Asset->GetClass()->GetPathName());
		return nullptr;
	}
	return Material;
}

static UMaterialInstanceConstant* LoadEditableMaterialInstance(const FString& AssetPath, FString& OutError)
{
	if (AssetPath.IsEmpty()) { OutError = TEXT("assetPath is required"); return nullptr; }
	UObject* Asset = ResolveAsset(AssetPath, nullptr, &OutError);
	if (!Asset) return nullptr;
	UMaterialInstanceConstant* Instance = Cast<UMaterialInstanceConstant>(Asset);
	if (!Instance)
	{
		OutError = FString::Printf(TEXT("asset is not a UMaterialInstanceConstant: %s (class %s)"), *Asset->GetPathName(), *Asset->GetClass()->GetPathName());
		return nullptr;
	}
	return Instance;
}

static UMaterialExpression* ResolveMaterialExpression(UMaterial* Material, const FString& Ref, FString& OutError)
{
	if (!Material || Ref.IsEmpty()) { OutError = TEXT("expression reference is required"); return nullptr; }
	TArray<UMaterialExpression*> Expressions = UMaterialEditingLibrary::GetMaterialExpressions(Material);
	FString Trimmed = Ref.TrimStartAndEnd();
	if (Trimmed.StartsWith(TEXT("expr_"), ESearchCase::IgnoreCase))
	{
		const int32 Index = FCString::Atoi(*Trimmed.Mid(5));
		if (Index >= 0 && Index < Expressions.Num() && Expressions[Index]) return Expressions[Index];
		OutError = FString::Printf(TEXT("expression index out of range: %s (material has %d expressions)"), *Ref, Expressions.Num());
		return nullptr;
	}
	FString RefPath = Trimmed;
	RefPath.ReplaceInline(TEXT("\\"), TEXT("/"));
	for (UMaterialExpression* Expression : Expressions)
	{
		if (!Expression) continue;
		if (Expression->GetName().Equals(Trimmed, ESearchCase::IgnoreCase) || Expression->GetPathName().Equals(RefPath, ESearchCase::IgnoreCase))
		{
			return Expression;
		}
	}
	OutError = FString::Printf(TEXT("material expression not found: %s (use the name or expr_<index> from ue_read_material)"), *Ref);
	return nullptr;
}

static UClass* ResolveMaterialExpressionClass(const FString& Input, FString& OutError)
{
	FString Name = Input.TrimStartAndEnd();
	if (Name.IsEmpty()) { OutError = TEXT("expressionClass is required"); return nullptr; }
	TArray<FString> Candidates;
	if (Name.StartsWith(TEXT("/"))) Candidates.Add(Name);
	else
	{
		FString Alias = Name;
		const FString Lower = Name.ToLower();
		if (Lower == TEXT("lerp")) Alias = TEXT("LinearInterpolate");
		else if (Lower == TEXT("dot")) Alias = TEXT("DotProduct");
		else if (Lower == TEXT("append")) Alias = TEXT("AppendVector");
		else if (Lower == TEXT("mask")) Alias = TEXT("ComponentMask");
		else if (Lower == TEXT("normalize")) Alias = TEXT("Normalize");
		else if (Lower == TEXT("constant3")) Alias = TEXT("Constant3Vector");
		else if (Lower == TEXT("constant4")) Alias = TEXT("Constant4Vector");
		else if (Lower == TEXT("vertexinterpolator")) Alias = TEXT("VertexInterpolator");
		if (Alias.StartsWith(TEXT("MaterialExpression"))) Candidates.Add(FString::Printf(TEXT("/Script/Engine.%s"), *Alias));
		else
		{
			Candidates.Add(FString::Printf(TEXT("/Script/Engine.MaterialExpression%s"), *Alias));
			Candidates.Add(FString::Printf(TEXT("/Script/Engine.%s"), *Alias));
		}
	}
	for (const FString& Candidate : Candidates)
	{
		if (UClass* Class = LoadObject<UClass>(nullptr, *Candidate, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			if (Class->IsChildOf(UMaterialExpression::StaticClass())) return Class;
		}
	}
	OutError = FString::Printf(TEXT("material expression class not found: %s (try a /Script/Engine.MaterialExpression... path or a name like Constant, ScalarParameter, VectorParameter, Multiply)"), *Input);
	return nullptr;
}

static bool ResolveMaterialProperty(const FString& Input, EMaterialProperty& OutProp)
{
	FString Name = Input.ToLower();
	Name.ReplaceInline(TEXT(" "), TEXT(""));
	Name.ReplaceInline(TEXT("_"), TEXT(""));
	struct FEntry { const TCHAR* Key; EMaterialProperty Prop; };
	static const FEntry Entries[] = {
		{ TEXT("basecolor"), MP_BaseColor }, { TEXT("metallic"), MP_Metallic }, { TEXT("specular"), MP_Specular },
		{ TEXT("roughness"), MP_Roughness }, { TEXT("emissivecolor"), MP_EmissiveColor }, { TEXT("emissive"), MP_EmissiveColor },
		{ TEXT("opacity"), MP_Opacity }, { TEXT("opacitymask"), MP_OpacityMask }, { TEXT("normal"), MP_Normal },
		{ TEXT("ambientocclusion"), MP_AmbientOcclusion }, { TEXT("ao"), MP_AmbientOcclusion },
		{ TEXT("worldpositionoffset"), MP_WorldPositionOffset }, { TEXT("subsurfacecolor"), MP_SubsurfaceColor },
		{ TEXT("refraction"), MP_Refraction }
	};
	for (const FEntry& Entry : Entries)
	{
		if (Name == Entry.Key) { OutProp = Entry.Prop; return true; }
	}
	return false;
}

static TSharedPtr<FJsonObject> ExpressionInfoJson(UMaterialExpression* Expression)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("name"), Expression->GetName());
	Obj->SetStringField(TEXT("path"), Expression->GetPathName());
	Obj->SetStringField(TEXT("class"), Expression->GetClass()->GetPathName());
	Obj->SetNumberField(TEXT("x"), Expression->MaterialExpressionEditorX);
	Obj->SetNumberField(TEXT("y"), Expression->MaterialExpressionEditorY);
	return Obj;
}

static void AddStringArrayField(TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, const TArray<FString>& Values)
{
	TArray<TSharedPtr<FJsonValue>> Rows;
	for (const FString& Value : Values) Rows.Add(MakeShared<FJsonValueString>(Value));
	Obj->SetArrayField(Field, Rows);
}

// ---------------------------------------------------------------------------
// Tool: ue_material_add_expression
// ---------------------------------------------------------------------------

class FDshMaterialAddExpressionTool final : public FDshMcpToolBase
{
public:
	FDshMaterialAddExpressionTool() : FDshMcpToolBase(
		TEXT("ue_material_add_expression"),
		TEXT("Add a material expression node to a UMaterial asset. expressionClass accepts a class path (/Script/Engine.MaterialExpressionVectorParameter) or a short name (Constant, Constant3Vector, ScalarParameter, VectorParameter, Multiply, Add, Lerp, TextureSampleParameter2D, etc.). Optional properties sets UE properties on the new expression (e.g. parameterName, defaultValue, r/g/b/a for Constant3Vector, constant for Constant, texture for TextureSample). Recompiles by default; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "materialPath": { "type": "string", "description": "UMaterial asset path or name." },
    "expressionClass": { "type": "string", "description": "Material expression class path or short name." },
    "x": { "type": "number", "description": "Editor graph X position (default 0)." },
    "y": { "type": "number", "description": "Editor graph Y position (default 0)." },
    "properties": { "type": "object", "description": "Optional UE properties to set on the new expression via JSON reflection.", "additionalProperties": true },
    "recompile": { "type": "boolean", "description": "Recompile the material after adding (default true)." }
  },
  "required": ["materialPath", "expressionClass"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UMaterial* Material = LoadEditableMaterial(GetStringParam(Params, TEXT("materialPath")), Error);
		if (!Material) return MakeErrorJson(Error);
		UClass* ExpressionClass = ResolveMaterialExpressionClass(GetStringParam(Params, TEXT("expressionClass")), Error);
		if (!ExpressionClass) return MakeErrorJson(Error);

		UMaterialExpression* Expression = UMaterialEditingLibrary::CreateMaterialExpression(Material, ExpressionClass, GetIntParam(Params, TEXT("x"), 0), GetIntParam(Params, TEXT("y"), 0));
		if (!Expression) return MakeErrorJson(TEXT("CreateMaterialExpression returned null"));

		const TSharedPtr<FJsonObject>* Properties = nullptr;
		if (Params.IsValid() && Params->TryGetObjectField(TEXT("properties"), Properties) && Properties && Properties->IsValid())
		{
			if (!SetObjectPropertiesFromJson(Expression, *Properties, Error))
			{
				UMaterialEditingLibrary::DeleteMaterialExpression(Material, Expression);
				return MakeErrorJson(Error);
			}
		}

		TArray<FString> Errors;
		const bool bRecompile = GetBoolParam(Params, TEXT("recompile"), true);
		if (bRecompile) Errors = UMaterialEditingLibrary::RecompileMaterial(Material);

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("material"), Material->GetPathName());
		Result->SetObjectField(TEXT("expression"), ExpressionInfoJson(Expression));
		Result->SetBoolField(TEXT("recompiled"), bRecompile);
		AddStringArrayField(Result, TEXT("compileMessages"), Errors);
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_material_connect
// ---------------------------------------------------------------------------

class FDshMaterialConnectTool final : public FDshMcpToolBase
{
public:
	FDshMaterialConnectTool() : FDshMcpToolBase(
		TEXT("ue_material_connect"),
		TEXT("Connect a material expression output either to another expression input (toExpression + toInput) or directly to a material property (property = BaseColor, Metallic, Specular, Roughness, EmissiveColor, Opacity, OpacityMask, Normal, AmbientOcclusion, WorldPositionOffset, SubsurfaceColor, Refraction). fromOutput is the source output pin name; use empty string for the single default output, or e.g. RGB for a vector parameter. Recompiles by default; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "materialPath": { "type": "string" },
    "fromExpression": { "type": "string", "description": "Source expression name/path or expr_<index> from ue_read_material." },
    "fromOutput": { "type": "string", "description": "Source output pin name (default empty = default output; e.g. RGB)." },
    "toExpression": { "type": "string", "description": "Target expression name/path/expr_<index> when connecting expression-to-expression." },
    "toInput": { "type": "string", "description": "Target input pin name, e.g. A, B, Alpha, X, Y." },
    "property": { "type": "string", "description": "Material property to connect to (alternative to toExpression/toInput)." },
    "recompile": { "type": "boolean", "description": "Recompile after connecting (default true)." }
  },
  "required": ["materialPath", "fromExpression"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UMaterial* Material = LoadEditableMaterial(GetStringParam(Params, TEXT("materialPath")), Error);
		if (!Material) return MakeErrorJson(Error);
		UMaterialExpression* From = ResolveMaterialExpression(Material, GetStringParam(Params, TEXT("fromExpression")), Error);
		if (!From) return MakeErrorJson(Error);

		const FString FromOutput = GetStringParam(Params, TEXT("fromOutput"));
		const FString PropertyName = GetStringParam(Params, TEXT("property"));
		const FString ToExpressionRef = GetStringParam(Params, TEXT("toExpression"));
		const FString ToInput = GetStringParam(Params, TEXT("toInput"));
		bool bConnected = false;
		if (!PropertyName.IsEmpty())
		{
			EMaterialProperty Property;
			if (!ResolveMaterialProperty(PropertyName, Property)) return MakeErrorJson(FString::Printf(TEXT("unsupported material property: %s"), *PropertyName));
			bConnected = UMaterialEditingLibrary::ConnectMaterialProperty(From, FromOutput, Property);
		}
		else
		{
			if (ToExpressionRef.IsEmpty() || ToInput.IsEmpty()) return MakeErrorJson(TEXT("provide either property, or both toExpression and toInput"));
			UMaterialExpression* To = ResolveMaterialExpression(Material, ToExpressionRef, Error);
			if (!To) return MakeErrorJson(Error);
			bConnected = UMaterialEditingLibrary::ConnectMaterialExpressions(From, FromOutput, To, ToInput);
		}

		if (!bConnected)
		{
			return MakeErrorJson(FString::Printf(TEXT("connection was refused (check fromOutput '%s', toInput '%s', and pin types)"), *FromOutput, *ToInput));
		}

		TArray<FString> Errors;
		const bool bRecompile = GetBoolParam(Params, TEXT("recompile"), true);
		if (bRecompile) Errors = UMaterialEditingLibrary::RecompileMaterial(Material);
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("material"), Material->GetPathName());
		Result->SetObjectField(TEXT("from"), ExpressionInfoJson(From));
		if (!PropertyName.IsEmpty()) Result->SetStringField(TEXT("property"), PropertyName);
		if (!ToExpressionRef.IsEmpty()) Result->SetStringField(TEXT("toExpression"), ToExpressionRef);
		if (!ToInput.IsEmpty()) Result->SetStringField(TEXT("toInput"), ToInput);
		Result->SetBoolField(TEXT("recompiled"), bRecompile);
		AddStringArrayField(Result, TEXT("compileMessages"), Errors);
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_material_disconnect
// ---------------------------------------------------------------------------

class FDshMaterialDisconnectTool final : public FDshMcpToolBase
{
public:
	FDshMaterialDisconnectTool() : FDshMcpToolBase(
		TEXT("ue_material_disconnect"),
		TEXT("Disconnect a material property (property=...) or an expression input (toExpression + toInput). Optionally recompiles (default true)."),
		LR"JSON({
  "type": "object",
  "properties": {
    "materialPath": { "type": "string" },
    "property": { "type": "string", "description": "Material property to disconnect." },
    "toExpression": { "type": "string", "description": "Target expression name/path/expr_<index>." },
    "toInput": { "type": "string", "description": "Target input pin name." },
    "recompile": { "type": "boolean", "description": "Recompile after disconnecting (default true)." }
  },
  "required": ["materialPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UMaterial* Material = LoadEditableMaterial(GetStringParam(Params, TEXT("materialPath")), Error);
		if (!Material) return MakeErrorJson(Error);
		const FString PropertyName = GetStringParam(Params, TEXT("property"));
		const FString ToExpressionRef = GetStringParam(Params, TEXT("toExpression"));
		const FString ToInput = GetStringParam(Params, TEXT("toInput"));
		bool bOk = false;
		if (!PropertyName.IsEmpty())
		{
			EMaterialProperty Property;
			if (!ResolveMaterialProperty(PropertyName, Property)) return MakeErrorJson(FString::Printf(TEXT("unsupported material property: %s"), *PropertyName));
			bOk = UMaterialEditingLibrary::DisconnectMaterialProperty(Material, Property);
		}
		else
		{
			if (ToExpressionRef.IsEmpty() || ToInput.IsEmpty()) return MakeErrorJson(TEXT("provide either property, or both toExpression and toInput"));
			UMaterialExpression* To = ResolveMaterialExpression(Material, ToExpressionRef, Error);
			if (!To) return MakeErrorJson(Error);
			bOk = UMaterialEditingLibrary::DisconnectMaterialExpressions(To, ToInput);
		}
		if (!bOk) return MakeErrorJson(TEXT("disconnect failed (nothing connected or invalid input name)"));

		TArray<FString> Errors;
		const bool bRecompile = GetBoolParam(Params, TEXT("recompile"), true);
		if (bRecompile) Errors = UMaterialEditingLibrary::RecompileMaterial(Material);
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("material"), Material->GetPathName());
		Result->SetBoolField(TEXT("recompiled"), bRecompile);
		AddStringArrayField(Result, TEXT("compileMessages"), Errors);
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_material_remove_expression
// ---------------------------------------------------------------------------

class FDshMaterialRemoveExpressionTool final : public FDshMcpToolBase
{
public:
	FDshMaterialRemoveExpressionTool() : FDshMcpToolBase(
		TEXT("ue_material_remove_expression"),
		TEXT("Delete a material expression node from a UMaterial. Specify the expression by name or expr_<index> from ue_read_material. Recompiles by default; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "materialPath": { "type": "string" },
    "expression": { "type": "string", "description": "Expression name/path or expr_<index>." },
    "recompile": { "type": "boolean", "description": "Recompile after deleting (default true)." }
  },
  "required": ["materialPath", "expression"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UMaterial* Material = LoadEditableMaterial(GetStringParam(Params, TEXT("materialPath")), Error);
		if (!Material) return MakeErrorJson(Error);
		const FString ExpressionRef = GetStringParam(Params, TEXT("expression"));
		UMaterialExpression* Expression = ResolveMaterialExpression(Material, ExpressionRef, Error);
		if (!Expression) return MakeErrorJson(Error);
		const FString RemovedName = Expression->GetName();
		UMaterialEditingLibrary::DeleteMaterialExpression(Material, Expression);

		TArray<FString> Errors;
		const bool bRecompile = GetBoolParam(Params, TEXT("recompile"), true);
		if (bRecompile) Errors = UMaterialEditingLibrary::RecompileMaterial(Material);
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("material"), Material->GetPathName());
		Result->SetStringField(TEXT("removed"), RemovedName);
		Result->SetBoolField(TEXT("recompiled"), bRecompile);
		AddStringArrayField(Result, TEXT("compileMessages"), Errors);
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_material_set_instance_parameter
// ---------------------------------------------------------------------------

class FDshMaterialSetInstanceParameterTool final : public FDshMcpToolBase
{
public:
	FDshMaterialSetInstanceParameterTool() : FDshMcpToolBase(
		TEXT("ue_material_set_instance_parameter"),
		TEXT("Set a parameter override on a MaterialInstanceConstant. parameterType=scalar (number value), vector (value {r,g,b,a}), texture (value asset path string), or staticSwitch (boolean value). Notes: use the parameter names from ue_read_material (e.g. 基础颜色 / BaseColor / Roughness). Updates the instance; does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "MaterialInstanceConstant asset path or name." },
    "parameterType": { "type": "string", "enum": ["scalar", "vector", "texture", "staticSwitch"] },
    "name": { "type": "string", "description": "Parameter name." },
    "value": { "description": "Number for scalar, {r,g,b,a} for vector, asset path for texture, boolean for staticSwitch." }
  },
  "required": ["assetPath", "parameterType", "name", "value"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UMaterialInstanceConstant* Instance = LoadEditableMaterialInstance(GetStringParam(Params, TEXT("assetPath")), Error);
		if (!Instance) return MakeErrorJson(Error);
		const FString Kind = GetStringParam(Params, TEXT("parameterType")).ToLower();
		const FString ParamName = GetStringParam(Params, TEXT("name"));
		if (ParamName.IsEmpty()) return MakeErrorJson(TEXT("name is required"));
		const FName ParamFName(*ParamName);
		bool bVerified = false;
		bool bSetterReturn = false;
		if (Kind == TEXT("scalar"))
		{
			double Number = 0.0;
			if (!Params->TryGetNumberField(TEXT("value"), Number)) return MakeErrorJson(TEXT("scalar value must be a number"));
			bSetterReturn = UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(Instance, ParamFName, static_cast<float>(Number));
			for (const FScalarParameterValue& V : Instance->ScalarParameterValues)
			{
				if (V.ParameterInfo.Name == ParamFName && FMath::IsNearlyEqual(V.ParameterValue, static_cast<float>(Number), 1e-4f)) { bVerified = true; break; }
			}
		}
		else if (Kind == TEXT("vector"))
		{
			const TSharedPtr<FJsonObject>* Color = nullptr;
			if (!Params->TryGetObjectField(TEXT("value"), Color) || !Color || !Color->IsValid()) return MakeErrorJson(TEXT("vector value must be an object {r,g,b,a}"));
			double R = 0.0, G = 0.0, B = 0.0, A = 1.0;
			(*Color)->TryGetNumberField(TEXT("r"), R);
			(*Color)->TryGetNumberField(TEXT("g"), G);
			(*Color)->TryGetNumberField(TEXT("b"), B);
			(*Color)->TryGetNumberField(TEXT("a"), A);
			const FLinearColor Wanted(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
			bSetterReturn = UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(Instance, ParamFName, Wanted);
			for (const FVectorParameterValue& V : Instance->VectorParameterValues)
			{
				if (V.ParameterInfo.Name == ParamFName && V.ParameterValue.Equals(Wanted, 1e-4f)) { bVerified = true; break; }
			}
		}
		else if (Kind == TEXT("texture"))
		{
			FString TexturePath;
			if (!Params->TryGetStringField(TEXT("value"), TexturePath) || TexturePath.IsEmpty()) return MakeErrorJson(TEXT("texture value must be an asset path string"));
			UObject* TextureObject = ResolveAsset(TexturePath, nullptr, &Error);
			if (!TextureObject) return MakeErrorJson(Error);
			UTexture* Texture = Cast<UTexture>(TextureObject);
			if (!Texture) return MakeErrorJson(FString::Printf(TEXT("asset is not a UTexture: %s"), *TextureObject->GetPathName()));
			bSetterReturn = UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(Instance, ParamFName, Texture);
			for (const FTextureParameterValue& V : Instance->TextureParameterValues)
			{
				if (V.ParameterInfo.Name == ParamFName && V.ParameterValue == Texture) { bVerified = true; break; }
			}
		}
		else if (Kind == TEXT("staticswitch"))
		{
			bool bValue = false;
			if (!Params->TryGetBoolField(TEXT("value"), bValue)) return MakeErrorJson(TEXT("staticSwitch value must be a boolean"));
			bSetterReturn = UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, ParamFName, bValue);
			const FStaticParameterSet StaticSet = Instance->GetStaticParameters();
			for (const FStaticSwitchParameter& Param : StaticSet.StaticSwitchParameters)
			{
				if (Param.ParameterInfo.Name == ParamFName && Param.Value == bValue) { bVerified = true; break; }
			}
		}
		else
		{
			return MakeErrorJson(FString::Printf(TEXT("unsupported parameterType: %s (use scalar, vector, texture, staticSwitch)"), *Kind));
		}
		if (!bVerified) return MakeErrorJson(FString::Printf(TEXT("failed to set parameter %s on %s (setter returned %s; check the parameter name/type)"), *ParamName, *Instance->GetPathName(), bSetterReturn ? TEXT("true") : TEXT("false")));
		UMaterialEditingLibrary::UpdateMaterialInstance(Instance);
		Instance->MarkPackageDirty();

		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("assetPath"), Instance->GetPathName());
		Result->SetStringField(TEXT("parameterType"), Kind);
		Result->SetStringField(TEXT("name"), ParamName);
		Result->SetBoolField(TEXT("updated"), true);
		Result->SetBoolField(TEXT("verified"), true);
		Result->SetStringField(TEXT("note"), TEXT("Instance updated in memory; call ue_save_asset to persist."));
		return MakeJsonResult(Result);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_material_recompile
// ---------------------------------------------------------------------------

class FDshMaterialRecompileTool final : public FDshMcpToolBase
{
public:
	FDshMaterialRecompileTool() : FDshMcpToolBase(
		TEXT("ue_material_recompile"),
		TEXT("Recompile a UMaterial asset and return its compiler messages, or update a MaterialInstanceConstant. Does not save."),
		LR"JSON({
  "type": "object",
  "properties": {
    "assetPath": { "type": "string", "description": "UMaterial or MaterialInstanceConstant asset path/name." }
  },
  "required": ["assetPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		FString Error;
		UObject* Asset = ResolveAsset(GetStringParam(Params, TEXT("assetPath")), nullptr, &Error);
		if (!Asset) return MakeErrorJson(Error);
		TArray<FString> Errors;
		if (UMaterial* Material = Cast<UMaterial>(Asset))
		{
			Errors = UMaterialEditingLibrary::RecompileMaterial(Material);
		}
		else if (UMaterialInstanceConstant* Instance = Cast<UMaterialInstanceConstant>(Asset))
		{
			UMaterialEditingLibrary::UpdateMaterialInstance(Instance);
		}
		else
		{
			return MakeErrorJson(FString::Printf(TEXT("asset is not a UMaterial or MaterialInstanceConstant: %s"), *Asset->GetPathName()));
		}
		TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
		Result->SetBoolField(TEXT("ok"), true);
		Result->SetStringField(TEXT("assetPath"), Asset->GetPathName());
		AddStringArrayField(Result, TEXT("compileMessages"), Errors);
		return MakeJsonResult(Result);
	}
};

void AddDshMaterialEditTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshMaterialAddExpressionTool>());
	OutTools.Add(MakeShared<FDshMaterialConnectTool>());
	OutTools.Add(MakeShared<FDshMaterialDisconnectTool>());
	OutTools.Add(MakeShared<FDshMaterialRemoveExpressionTool>());
	OutTools.Add(MakeShared<FDshMaterialSetInstanceParameterTool>());
	OutTools.Add(MakeShared<FDshMaterialRecompileTool>());
}
