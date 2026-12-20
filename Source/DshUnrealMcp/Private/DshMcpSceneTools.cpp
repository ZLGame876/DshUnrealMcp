#include "DshMcpToolBase.h"
#include "DshMcpToolFactories.h"

#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Subsystems/EditorActorSubsystem.h"
#include "UObject/UObjectGlobals.h"

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static FString NormalizePath(const FString& Input)
{
	FString Result = Input.TrimStartAndEnd();
	Result.ReplaceInline(TEXT("\\"), TEXT("/"));
	return Result;
}

static UStaticMesh* ResolveStaticMeshAsset(const FString& Input, FString& OutError)
{
	FString Path = NormalizePath(Input);
	if (Path.IsEmpty()) { OutError = TEXT("static mesh path is empty"); return nullptr; }
	TArray<FString> Candidates;
	Candidates.Add(Path);
	if (Path.StartsWith(TEXT("/")) && !Path.Contains(TEXT(".")))
	{
		int32 Slash = INDEX_NONE;
		if (Path.FindLastChar(TEXT('/'), Slash)) Candidates.Add(Path + TEXT(".") + Path.Mid(Slash + 1));
	}
	if (!Path.StartsWith(TEXT("/")))
	{
		const FString Named = FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), *Path, *Path);
		Candidates.Add(Named);
	}
	for (const FString& Candidate : Candidates)
	{
		if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *Candidate, nullptr, LOAD_NoWarn | LOAD_Quiet)) return Mesh;
	}
	OutError = FString::Printf(TEXT("static mesh not found: %s"), *Input);
	return nullptr;
}

static UMaterialInterface* ResolveMaterialAsset(const FString& Input, FString& OutError)
{
	if (Input.IsEmpty()) return nullptr;
	UObject* Asset = ResolveAsset(Input, nullptr, &OutError);
	if (!Asset) return nullptr;
	if (UMaterialInterface* Material = Cast<UMaterialInterface>(Asset)) return Material;
	OutError = FString::Printf(TEXT("asset is not a material: %s"), *Asset->GetPathName());
	return nullptr;
}

static AActor* FindLevelActor(const FString& Input, UWorld* World, UEditorActorSubsystem* Actors)
{
	const FString Wanted = Input.TrimStartAndEnd();
	if (Wanted.IsEmpty()) return nullptr;
	if (Actors)
	{
		AActor* BySubsystem = Actors->GetActorReference(Wanted);
		if (BySubsystem && BySubsystem->GetWorld() == World) return BySubsystem;
	}
	if (!World) return nullptr;
	TArray<AActor*> LevelActors;
	for (TActorIterator<AActor> It(World); It; ++It) if (*It) LevelActors.Add(*It);
	for (AActor* Actor : LevelActors)
	{
		if (Actor->GetPathName().Equals(Wanted, ESearchCase::IgnoreCase)) return Actor;
		if (Actor->GetName().Equals(Wanted, ESearchCase::IgnoreCase)) return Actor;
#if WITH_EDITOR
		if (Actor->GetActorLabel().Equals(Wanted, ESearchCase::IgnoreCase)) return Actor;
#endif
	}
	for (AActor* Actor : LevelActors)
	{
		if (Actor->GetPathName().EndsWith(Wanted, ESearchCase::IgnoreCase)) return Actor;
	}
	return nullptr;
}

static TSharedPtr<FJsonObject> DescribeActor(AActor* Actor, bool bIncludeComponents)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("actorPath"), Actor->GetPathName());
	Obj->SetStringField(TEXT("name"), Actor->GetName());
#if WITH_EDITOR
	Obj->SetStringField(TEXT("label"), Actor->GetActorLabel());
#endif
	Obj->SetStringField(TEXT("class"), Actor->GetClass()->GetPathName());
	Obj->SetObjectField(TEXT("location"), VectorToJson(Actor->GetActorLocation()));
	Obj->SetObjectField(TEXT("rotation"), RotatorToJson(Actor->GetActorRotation()));
	Obj->SetObjectField(TEXT("scale"), VectorToJson(Actor->GetActorScale3D()));
	Obj->SetStringField(TEXT("folderPath"), Actor->GetFolderPath().ToString());
	TArray<TSharedPtr<FJsonValue>> Tags;
	for (const FName& Tag : Actor->Tags) Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
	Obj->SetArrayField(TEXT("tags"), Tags);

	if (bIncludeComponents)
	{
		TArray<TSharedPtr<FJsonValue>> Components;
		for (UActorComponent* Component : Actor->GetComponents())
		{
			if (!Component) continue;
			TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
			C->SetStringField(TEXT("name"), Component->GetName());
			C->SetStringField(TEXT("class"), Component->GetClass()->GetPathName());
			if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Component))
			{
				C->SetStringField(TEXT("staticMesh"), SMC->GetStaticMesh() ? SMC->GetStaticMesh()->GetPathName() : FString());
				TArray<TSharedPtr<FJsonValue>> Materials;
				for (int32 Index = 0; Index < SMC->GetNumMaterials(); ++Index)
				{
					UMaterialInterface* Mat = SMC->GetMaterial(Index);
					TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
					M->SetNumberField(TEXT("slot"), Index);
					M->SetStringField(TEXT("material"), Mat ? Mat->GetPathName() : FString());
					Materials.Add(MakeShared<FJsonValueObject>(M));
				}
				C->SetArrayField(TEXT("materials"), Materials);
			}
			Components.Add(MakeShared<FJsonValueObject>(C));
		}
		Obj->SetArrayField(TEXT("components"), Components);
	}
	return Obj;
}

static AStaticMeshActor* SpawnMeshPart(UEditorActorSubsystem* Actors, UWorld* World, UStaticMesh* Mesh,
	const FVector& Center, const FVector& Size, const FRotator& Rotation, const FString& Label,
	UMaterialInterface* Material, FString& OutError)
{
	if (!Actors || !Mesh)
	{
		OutError = TEXT("actor subsystem or mesh is unavailable");
		return nullptr;
	}
	AActor* Spawned = Actors->SpawnActorFromClass(AStaticMeshActor::StaticClass(), Center, Rotation);
	AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Spawned);
	if (!SMA && World)
	{
		SMA = World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Center, Rotation);
	}
	if (!SMA)
	{
		OutError = FString::Printf(TEXT("failed to spawn mesh actor for %s"), *Label);
		return nullptr;
	}
	UStaticMeshComponent* Comp = SMA->GetStaticMeshComponent();
	if (!Comp)
	{
		OutError = FString::Printf(TEXT("spawned actor has no StaticMeshComponent: %s"), *Label);
		return nullptr;
	}
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Mesh);
	if (Material)
	{
		for (int32 Index = 0; Index < Comp->GetNumMaterials(); ++Index) Comp->SetMaterial(Index, Material);
	}
	SMA->SetActorScale3D(Size / 100.0);
	SMA->SetActorRotation(Rotation);
	SMA->SetActorLocation(Center);
#if WITH_EDITOR
	SMA->SetActorLabel(Label);
#endif
	return SMA;
}

// ---------------------------------------------------------------------------
// Tool: ue_list_level_actors
// ---------------------------------------------------------------------------

class FDshListLevelActorsTool final : public FDshMcpToolBase
{
public:
	FDshListLevelActorsTool() : FDshMcpToolBase(
		TEXT("ue_list_level_actors"),
		TEXT("List actors in the current editor level (not PIE). Optionally filter by class path/name substring or actor label/name substring. Returns actor paths, labels, classes, transforms and folders. Read-only."),
		LR"JSON({
  "type": "object",
  "properties": {
    "classFilter": { "type": "string", "description": "Optional class path or class name substring, e.g. StaticMeshActor or /Game/.../BP_House." },
    "nameContains": { "type": "string", "description": "Optional actor label or object name substring." },
    "limit": { "type": "integer", "description": "Maximum actors to return (default 200, max 2000)." }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (!World) return MakeErrorJson(TEXT("no editor world is available"));
		const FString ClassFilter = GetStringParam(Params, TEXT("classFilter"));
		const FString NameContains = GetStringParam(Params, TEXT("nameContains"));
		const int32 Limit = FMath::Clamp(GetIntParam(Params, TEXT("limit"), 200), 1, 2000);

		TArray<AActor*> All;
		for (TActorIterator<AActor> It(World); It; ++It) if (*It) All.Add(*It);
		All.Sort([](const AActor& A, const AActor& B) { return A.GetPathName() < B.GetPathName(); });

		TArray<AActor*> Matched;
		for (AActor* Actor : All)
		{
			if (!ClassFilter.IsEmpty() && !Actor->GetClass()->GetPathName().Contains(ClassFilter, ESearchCase::IgnoreCase)) continue;
			if (!NameContains.IsEmpty())
			{
				bool bMatch = Actor->GetName().Contains(NameContains, ESearchCase::IgnoreCase);
#if WITH_EDITOR
				bMatch = bMatch || Actor->GetActorLabel().Contains(NameContains, ESearchCase::IgnoreCase);
#endif
				if (!bMatch) continue;
			}
			Matched.Add(Actor);
		}

		TArray<TSharedPtr<FJsonValue>> Rows;
		for (AActor* Actor : Matched)
		{
			if (Rows.Num() >= Limit) break;
			Rows.Add(MakeShared<FJsonValueObject>(DescribeActor(Actor, false)));
		}
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("world"), World->GetPathName());
		Obj->SetNumberField(TEXT("total"), Matched.Num());
		Obj->SetNumberField(TEXT("returned"), Rows.Num());
		Obj->SetBoolField(TEXT("truncated"), Matched.Num() > Rows.Num());
		Obj->SetArrayField(TEXT("actors"), Rows);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_get_actor
// ---------------------------------------------------------------------------

class FDshGetActorTool final : public FDshMcpToolBase
{
public:
	FDshGetActorTool() : FDshMcpToolBase(
		TEXT("ue_get_actor"),
		TEXT("Read one editor-level actor in detail: path, label, class, transform, folder, tags and components (including StaticMesh path and material slots)."),
		LR"JSON({
  "type": "object",
  "properties": {
    "actorPath": { "type": "string", "description": "Actor path from ue_list_level_actors, or actor label/name." }
  },
  "required": ["actorPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		const FString ActorPath = GetStringParam(Params, TEXT("actorPath"));
		if (ActorPath.IsEmpty()) return MakeErrorJson(TEXT("actorPath is required"));
		AActor* Actor = FindLevelActor(ActorPath, World, Actors);
		if (!Actor) return MakeErrorJson(FString::Printf(TEXT("actor not found in editor level: %s"), *ActorPath));
		TSharedPtr<FJsonObject> Obj = DescribeActor(Actor, true);
		Obj->SetBoolField(TEXT("ok"), true);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_spawn_actor
// ---------------------------------------------------------------------------

class FDshSpawnActorTool final : public FDshMcpToolBase
{
public:
	FDshSpawnActorTool() : FDshMcpToolBase(
		TEXT("ue_spawn_actor"),
		TEXT("Spawn an actor into the current editor level. classPath may be a native /Script/Module.Class path, a Blueprint asset path or a Blueprint asset name (e.g. BP_House); optionally set staticMeshPath on a spawned StaticMeshActor/actor with a StaticMeshComponent, assign materialPath, location/rotation/scale and actor label. Does not save the level."),
		LR"JSON({
  "type": "object",
  "properties": {
    "classPath": { "type": "string", "description": "Class or Blueprint asset path/name to spawn. Optional if staticMeshPath is given (spawns a StaticMeshActor)." },
    "staticMeshPath": { "type": "string", "description": "Optional static mesh asset path, e.g. /Engine/BasicShapes/Cube.Cube or a /Game/... StaticMesh." },
    "materialPath": { "type": "string", "description": "Optional material asset path to apply to all slots of the spawned static mesh component." },
    "location": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } }, "description": "World location in cm (default 0,0,0)." },
    "rotation": { "type": "object", "properties": { "pitch": { "type": "number" }, "yaw": { "type": "number" }, "roll": { "type": "number" } }, "description": "Rotation in degrees." },
    "scale": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } }, "description": "Actor scale (default 1,1,1)." },
    "label": { "type": "string", "description": "Optional actor label." }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));

		const FString ClassPath = GetStringParam(Params, TEXT("classPath"));
		const FString StaticMeshPath = GetStringParam(Params, TEXT("staticMeshPath"));
		const FString MaterialPath = GetStringParam(Params, TEXT("materialPath"));
		const FString Label = GetStringParam(Params, TEXT("label"));
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		FVector Scale = FVector(1.0, 1.0, 1.0);
		TryGetVectorParam(Params, TEXT("location"), Location);
		TryGetRotatorParam(Params, TEXT("rotation"), Rotation);
		TryGetVectorParam(Params, TEXT("scale"), Scale);

		FString Error;
		UStaticMesh* Mesh = nullptr;
		if (!StaticMeshPath.IsEmpty())
		{
			Mesh = ResolveStaticMeshAsset(StaticMeshPath, Error);
			if (!Mesh) return MakeErrorJson(Error);
		}
		UMaterialInterface* Material = nullptr;
		if (!MaterialPath.IsEmpty())
		{
			Material = ResolveMaterialAsset(MaterialPath, Error);
			if (!Material) return MakeErrorJson(Error);
		}

		UClass* ActorClass = nullptr;
		if (!ClassPath.IsEmpty())
		{
			ActorClass = ResolveClass(ClassPath, &Error);
			if (!ActorClass) return MakeErrorJson(Error);
			if (!ActorClass->IsChildOf(AActor::StaticClass())) return MakeErrorJson(FString::Printf(TEXT("class is not an Actor: %s"), *ActorClass->GetPathName()));
		}
		else if (Mesh)
		{
			ActorClass = AStaticMeshActor::StaticClass();
		}
		else
		{
			return MakeErrorJson(TEXT("classPath or staticMeshPath is required"));
		}

		AActor* Actor = Actors->SpawnActorFromClass(ActorClass, Location, Rotation);
		if (!Actor) return MakeErrorJson(FString::Printf(TEXT("SpawnActorFromClass failed for %s"), *ActorClass->GetPathName()));
		Actor->SetActorLocation(Location);
		Actor->SetActorRotation(Rotation);
		Actor->SetActorScale3D(Scale);
		if (!Label.IsEmpty())
		{
#if WITH_EDITOR
			Actor->SetActorLabel(Label);
#endif
		}
		if (Mesh)
		{
			UStaticMeshComponent* Comp = Actor->FindComponentByClass<UStaticMeshComponent>();
			if (!Comp) return MakeErrorJson(FString::Printf(TEXT("spawned actor %s has no StaticMeshComponent to receive staticMeshPath"), *Actor->GetName()));
			Comp->SetStaticMesh(Mesh);
			if (Material)
			{
				for (int32 Index = 0; Index < Comp->GetNumMaterials(); ++Index) Comp->SetMaterial(Index, Material);
			}
		}
		else if (Material)
		{
			UStaticMeshComponent* Comp = Actor->FindComponentByClass<UStaticMeshComponent>();
			if (Comp)
			{
				for (int32 Index = 0; Index < Comp->GetNumMaterials(); ++Index) Comp->SetMaterial(Index, Material);
			}
		}

		TSharedPtr<FJsonObject> Obj = DescribeActor(Actor, true);
		Obj->SetBoolField(TEXT("ok"), true);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_spawn_primitive
// ---------------------------------------------------------------------------

class FDshSpawnPrimitiveTool final : public FDshMcpToolBase
{
public:
	FDshSpawnPrimitiveTool() : FDshMcpToolBase(
		TEXT("ue_spawn_primitive"),
		TEXT("Spawn a primitive shape as a StaticMeshActor in the current editor level using /Engine/BasicShapes meshes. shape=box|sphere|cylinder|cone|plane; size is the full bounding size in cm; location is the center (except plane). Useful for blockouts and test models. Does not save the level."),
		LR"JSON({
  "type": "object",
  "properties": {
    "shape": { "type": "string", "enum": ["box", "sphere", "cylinder", "cone", "plane"], "description": "Primitive shape, default box." },
    "location": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } } },
    "size": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } }, "description": "Bounding size in cm (default 100,100,100)." },
    "rotation": { "type": "object", "properties": { "pitch": { "type": "number" }, "yaw": { "type": "number" }, "roll": { "type": "number" } } },
    "materialPath": { "type": "string" },
    "label": { "type": "string" }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));

		const FString Shape = GetStringParam(Params, TEXT("shape"), TEXT("box")).ToLower();
		FString MeshPath;
		if (Shape == TEXT("box") || Shape == TEXT("cube")) MeshPath = TEXT("/Engine/BasicShapes/Cube.Cube");
		else if (Shape == TEXT("sphere")) MeshPath = TEXT("/Engine/BasicShapes/Sphere.Sphere");
		else if (Shape == TEXT("cylinder")) MeshPath = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
		else if (Shape == TEXT("cone")) MeshPath = TEXT("/Engine/BasicShapes/Cone.Cone");
		else if (Shape == TEXT("plane")) MeshPath = TEXT("/Engine/BasicShapes/Plane.Plane");
		else return MakeErrorJson(FString::Printf(TEXT("unsupported shape: %s (use box, sphere, cylinder, cone, plane)"), *Shape));

		FVector Location = FVector::ZeroVector;
		FVector Size = FVector(100.0, 100.0, 100.0);
		FRotator Rotation = FRotator::ZeroRotator;
		TryGetVectorParam(Params, TEXT("location"), Location);
		TryGetVectorParam(Params, TEXT("size"), Size);
		TryGetRotatorParam(Params, TEXT("rotation"), Rotation);
		const FString MaterialPath = GetStringParam(Params, TEXT("materialPath"));
		const FString Label = GetStringParam(Params, TEXT("label"), FString::Printf(TEXT("Primitive_%s"), *Shape));

		FString Error;
		UStaticMesh* Mesh = ResolveStaticMeshAsset(MeshPath, Error);
		if (!Mesh) return MakeErrorJson(Error);
		UMaterialInterface* Material = nullptr;
		if (!MaterialPath.IsEmpty())
		{
			Material = ResolveMaterialAsset(MaterialPath, Error);
			if (!Material) return MakeErrorJson(Error);
		}
		AStaticMeshActor* SMA = SpawnMeshPart(Actors, World, Mesh, Location, Size, Rotation, Label, Material, Error);
		if (!SMA) return MakeErrorJson(Error);
		TSharedPtr<FJsonObject> Obj = DescribeActor(SMA, true);
		Obj->SetBoolField(TEXT("ok"), true);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_build_test_blockout
// ---------------------------------------------------------------------------

class FDshBuildTestBlockoutTool final : public FDshMcpToolBase
{
public:
	FDshBuildTestBlockoutTool() : FDshMcpToolBase(
		TEXT("ue_build_test_blockout"),
		TEXT("Build a simple closed test room/house blockout from /Engine/BasicShapes cubes: floor, four walls with a centered front door opening, lintel and flat roof. Width runs on X, depth on Y, height is wall height above the floor. Intended for quick scene-building tests and prototypes, not final art. Does not save the level; use ue_delete_actors to remove it."),
		LR"JSON({
  "type": "object",
  "properties": {
    "name": { "type": "string", "description": "Label prefix for generated parts (default TestBlockout)." },
    "location": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } }, "description": "Bottom-center origin in world cm (default 0,0,0)." },
    "width": { "type": "number", "description": "Outer width along X in cm (default 400, minimum 160)." },
    "depth": { "type": "number", "description": "Outer depth along Y in cm (default 300, minimum 160)." },
    "height": { "type": "number", "description": "Wall height above floor in cm (default 250, minimum 140)." },
    "wallThickness": { "type": "number", "description": "Wall/floor thickness in cm (default 20)." },
    "doorWidth": { "type": "number", "description": "Front door opening width in cm (default 90)." },
    "doorHeight": { "type": "number", "description": "Front door opening height in cm (default 200)." },
    "materialPath": { "type": "string", "description": "Optional material to assign to every part." }
  },
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));

		FString Error;
		UStaticMesh* Cube = ResolveStaticMeshAsset(TEXT("/Engine/BasicShapes/Cube.Cube"), Error);
		if (!Cube) return MakeErrorJson(Error);
		const FString MaterialPath = GetStringParam(Params, TEXT("materialPath"));
		UMaterialInterface* Material = nullptr;
		if (!MaterialPath.IsEmpty())
		{
			Material = ResolveMaterialAsset(MaterialPath, Error);
			if (!Material) return MakeErrorJson(Error);
		}

		const FString BlockName = GetStringParam(Params, TEXT("name"), TEXT("TestBlockout"));
		FVector Origin = FVector::ZeroVector;
		TryGetVectorParam(Params, TEXT("location"), Origin);
		const double Width = FMath::Max(160.0, GetIntParam(Params, TEXT("width"), 400));
		const double Depth = FMath::Max(160.0, GetIntParam(Params, TEXT("depth"), 300));
		const double Height = FMath::Max(140.0, GetIntParam(Params, TEXT("height"), 250));
		const double Thick = FMath::Clamp(static_cast<double>(GetIntParam(Params, TEXT("wallThickness"), 20)), 5.0, FMath::Min(Width, Depth) / 4.0);
		const double WallHeight = Height - Thick;
		if (WallHeight < 40.0) return MakeErrorJson(TEXT("height is too small for the wall thickness"));
		const double DoorWidth = FMath::Clamp(static_cast<double>(GetIntParam(Params, TEXT("doorWidth"), 90)), 40.0, Width - 2.0 * Thick - 20.0);
		const double DoorHeight = FMath::Clamp(static_cast<double>(GetIntParam(Params, TEXT("doorHeight"), 200)), 60.0, WallHeight - 10.0);
		const double RoofThick = 12.0;

		struct FPart { FString Suffix; FVector Center; FVector Size; };
		TArray<FPart> Parts;
		Parts.Add({ TEXT("Floor"), Origin + FVector(0, 0, Thick * 0.5), FVector(Width, Depth, Thick) });
		const double WallZ = Origin.Z + Thick + WallHeight * 0.5;
		Parts.Add({ TEXT("WallLeft"), FVector(Origin.X - Width * 0.5 + Thick * 0.5, Origin.Y, WallZ), FVector(Thick, Depth, WallHeight) });
		Parts.Add({ TEXT("WallRight"), FVector(Origin.X + Width * 0.5 - Thick * 0.5, Origin.Y, WallZ), FVector(Thick, Depth, WallHeight) });
		Parts.Add({ TEXT("WallBack"), FVector(Origin.X, Origin.Y + Depth * 0.5 - Thick * 0.5, WallZ), FVector(Width - 2.0 * Thick, Thick, WallHeight) });

		const double FrontY = Origin.Y - Depth * 0.5 + Thick * 0.5;
		const double FrontTotal = Width - 2.0 * Thick;
		const double SideWidth = (FrontTotal - DoorWidth) * 0.5;
		if (SideWidth > 1.0)
		{
			Parts.Add({ TEXT("WallFrontLeft"), FVector(Origin.X - (DoorWidth * 0.5 + SideWidth * 0.5), FrontY, WallZ), FVector(SideWidth, Thick, WallHeight) });
			Parts.Add({ TEXT("WallFrontRight"), FVector(Origin.X + (DoorWidth * 0.5 + SideWidth * 0.5), FrontY, WallZ), FVector(SideWidth, Thick, WallHeight) });
		}
		const double LintelHeight = WallHeight - DoorHeight;
		if (LintelHeight > 1.0)
		{
			const double LintelZ = Origin.Z + Thick + DoorHeight + LintelHeight * 0.5;
			Parts.Add({ TEXT("DoorLintel"), FVector(Origin.X, FrontY, LintelZ), FVector(DoorWidth, Thick, LintelHeight) });
		}
		Parts.Add({ TEXT("Roof"), Origin + FVector(0, 0, Height + RoofThick * 0.5), FVector(Width + 40.0, Depth + 40.0, RoofThick) });

		TArray<TSharedPtr<FJsonValue>> PartRows;
		TArray<AActor*> SpawnedActors;
		for (const FPart& Part : Parts)
		{
			const FString Label = BlockName + TEXT("_") + Part.Suffix;
			AStaticMeshActor* SMA = SpawnMeshPart(Actors, World, Cube, Part.Center, Part.Size, FRotator::ZeroRotator, Label, Material, Error);
			if (!SMA)
			{
				// Roll back partially built blockout to keep the scene tidy.
				if (SpawnedActors.Num() > 0) Actors->DestroyActors(SpawnedActors);
				return MakeErrorJson(Error);
			}
			SpawnedActors.Add(SMA);
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("part"), Part.Suffix);
			Row->SetStringField(TEXT("actorPath"), SMA->GetPathName());
			Row->SetStringField(TEXT("label"), Label);
			Row->SetObjectField(TEXT("center"), VectorToJson(Part.Center));
			Row->SetObjectField(TEXT("size"), VectorToJson(Part.Size));
			PartRows.Add(MakeShared<FJsonValueObject>(Row));
		}

		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("name"), BlockName);
		Obj->SetObjectField(TEXT("origin"), VectorToJson(Origin));
		Obj->SetNumberField(TEXT("count"), PartRows.Num());
		Obj->SetArrayField(TEXT("parts"), PartRows);
		Obj->SetStringField(TEXT("note"), TEXT("Blockout created in memory; level is not saved. Use ue_save_asset on the level if you want to keep it, or ue_delete_actors to remove the generated actors."));
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_delete_actors
// ---------------------------------------------------------------------------

class FDshDeleteActorsTool final : public FDshMcpToolBase
{
public:
	FDshDeleteActorsTool() : FDshMcpToolBase(
		TEXT("ue_delete_actors"),
		TEXT("Delete actors from the current editor level by explicit actor paths (or unique labels/names). Returns which were deleted and which were not found. Does not save the level."),
		LR"JSON({
  "type": "object",
  "properties": {
    "actorPaths": { "type": "array", "items": { "type": "string" }, "description": "Actor paths (preferred) or unique actor labels/names to delete." }
  },
  "required": ["actorPaths"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));

		const TArray<TSharedPtr<FJsonValue>>* PathValues = nullptr;
		if (!Params.IsValid() || !Params->TryGetArrayField(TEXT("actorPaths"), PathValues) || !PathValues)
		{
			return MakeErrorJson(TEXT("actorPaths array is required"));
		}
		TArray<AActor*> ToDestroy;
		TArray<TSharedPtr<FJsonValue>> Destroyed;
		TArray<TSharedPtr<FJsonValue>> NotFound;
		for (const TSharedPtr<FJsonValue>& Value : *PathValues)
		{
			FString Wanted;
			if (!Value.IsValid() || !Value->TryGetString(Wanted) || Wanted.IsEmpty()) continue;
			AActor* Actor = FindLevelActor(Wanted, World, Actors);
			if (!Actor)
			{
				NotFound.Add(MakeShared<FJsonValueString>(Wanted));
				continue;
			}
			if (!ToDestroy.Contains(Actor)) ToDestroy.Add(Actor);
		}
		for (AActor* Actor : ToDestroy)
		{
			const FString Path = Actor->GetPathName();
			if (Actors->DestroyActor(Actor)) Destroyed.Add(MakeShared<FJsonValueString>(Path));
			else NotFound.Add(MakeShared<FJsonValueString>(Path));
		}
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetNumberField(TEXT("destroyedCount"), Destroyed.Num());
		Obj->SetArrayField(TEXT("destroyed"), Destroyed);
		Obj->SetArrayField(TEXT("notFound"), NotFound);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_update_actor
// ---------------------------------------------------------------------------

class FDshUpdateActorTool final : public FDshMcpToolBase
{
public:
	FDshUpdateActorTool() : FDshMcpToolBase(
		TEXT("ue_update_actor"),
		TEXT("Update an editor-level actor's world transform and/or label. Only provided fields change: location {x,y,z} cm, rotation {pitch,yaw,roll} degrees, scale {x,y,z}, label string. Returns the actor's full updated info including components. Does not save the level."),
		LR"JSON({
  "type": "object",
  "properties": {
    "actorPath": { "type": "string", "description": "Actor path from ue_list_level_actors, or actor label/name." },
    "location": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } } },
    "rotation": { "type": "object", "properties": { "pitch": { "type": "number" }, "yaw": { "type": "number" }, "roll": { "type": "number" } } },
    "scale": { "type": "object", "properties": { "x": { "type": "number" }, "y": { "type": "number" }, "z": { "type": "number" } } },
    "label": { "type": "string", "description": "New actor label (optional)." }
  },
  "required": ["actorPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));
		const FString ActorPath = GetStringParam(Params, TEXT("actorPath"));
		if (ActorPath.IsEmpty()) return MakeErrorJson(TEXT("actorPath is required"));
		AActor* Actor = FindLevelActor(ActorPath, World, Actors);
		if (!Actor) return MakeErrorJson(FString::Printf(TEXT("actor not found in editor level: %s"), *ActorPath));

		FVector Location, Scale;
		FRotator Rotation;
		const bool bHasLocation = TryGetVectorParam(Params, TEXT("location"), Location);
		const bool bHasRotation = TryGetRotatorParam(Params, TEXT("rotation"), Rotation);
		const bool bHasScale = TryGetVectorParam(Params, TEXT("scale"), Scale);
		const FString Label = GetStringParam(Params, TEXT("label"));

		Actor->Modify();
		if (bHasLocation) Actor->SetActorLocation(Location);
		if (bHasRotation) Actor->SetActorRotation(Rotation);
		if (bHasScale) Actor->SetActorScale3D(Scale);
		if (!Label.IsEmpty())
		{
#if WITH_EDITOR
			Actor->SetActorLabel(Label);
#endif
		}

		TSharedPtr<FJsonObject> Obj = DescribeActor(Actor, true);
		Obj->SetBoolField(TEXT("ok"), true);
		return MakeJsonResult(Obj);
	}
};

// ---------------------------------------------------------------------------
// Tool: ue_set_actor_material
// ---------------------------------------------------------------------------

class FDshSetActorMaterialTool final : public FDshMcpToolBase
{
public:
	FDshSetActorMaterialTool() : FDshMcpToolBase(
		TEXT("ue_set_actor_material"),
		TEXT("Assign a material to one material slot of a StaticMeshComponent on an editor-level actor. componentName is optional (default: first StaticMeshComponent on the actor); slot defaults to 0. Does not save the level."),
		LR"JSON({
  "type": "object",
  "properties": {
    "actorPath": { "type": "string", "description": "Actor path/label/name." },
    "materialPath": { "type": "string", "description": "Material or MaterialInstance asset path/name." },
    "componentName": { "type": "string", "description": "Optional StaticMeshComponent name." },
    "slot": { "type": "integer", "description": "Material slot index (default 0)." }
  },
  "required": ["actorPath", "materialPath"],
  "additionalProperties": false
})JSON") {}

	FModelContextProtocolToolResult Run(const TSharedPtr<FJsonObject>& Params) override
	{
		if (!GEditor) return MakeErrorJson(TEXT("GEditor is unavailable"));
		UWorld* World = GEditor->GetEditorWorldContext().World();
		UEditorActorSubsystem* Actors = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
		if (!World || !Actors) return MakeErrorJson(TEXT("editor world or actor subsystem unavailable"));
		const FString ActorPath = GetStringParam(Params, TEXT("actorPath"));
		const FString MaterialPath = GetStringParam(Params, TEXT("materialPath"));
		const FString ComponentName = GetStringParam(Params, TEXT("componentName"));
		const int32 Slot = GetIntParam(Params, TEXT("slot"), 0);
		AActor* Actor = FindLevelActor(ActorPath, World, Actors);
		if (!Actor) return MakeErrorJson(FString::Printf(TEXT("actor not found in editor level: %s"), *ActorPath));

		UStaticMeshComponent* Comp = nullptr;
		if (!ComponentName.IsEmpty())
		{
			for (UActorComponent* Candidate : Actor->GetComponents())
			{
				if (Candidate && Candidate->GetName().Equals(ComponentName, ESearchCase::IgnoreCase))
				{
					Comp = Cast<UStaticMeshComponent>(Candidate);
					break;
				}
			}
			if (!Comp) return MakeErrorJson(FString::Printf(TEXT("StaticMeshComponent not found on actor: %s"), *ComponentName));
		}
		else
		{
			Comp = Actor->FindComponentByClass<UStaticMeshComponent>();
		}
		if (!Comp) return MakeErrorJson(FString::Printf(TEXT("actor has no StaticMeshComponent: %s"), *Actor->GetPathName()));
		if (Slot < 0 || Slot >= Comp->GetNumMaterials()) return MakeErrorJson(FString::Printf(TEXT("material slot %d out of range (component has %d slots)"), Slot, Comp->GetNumMaterials()));

		FString Error;
		UMaterialInterface* Material = ResolveMaterialAsset(MaterialPath, Error);
		if (!Material) return MakeErrorJson(Error);
		Comp->Modify();
		Comp->SetMaterial(Slot, Material);
		Comp->PostEditChange();

		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("ok"), true);
		Obj->SetStringField(TEXT("actorPath"), Actor->GetPathName());
		Obj->SetStringField(TEXT("component"), Comp->GetName());
		Obj->SetNumberField(TEXT("slot"), Slot);
		Obj->SetStringField(TEXT("material"), Material->GetPathName());
		return MakeJsonResult(Obj);
	}
};

void AddDshSceneTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools)
{
	OutTools.Add(MakeShared<FDshListLevelActorsTool>());
	OutTools.Add(MakeShared<FDshGetActorTool>());
	OutTools.Add(MakeShared<FDshSpawnActorTool>());
	OutTools.Add(MakeShared<FDshSpawnPrimitiveTool>());
	OutTools.Add(MakeShared<FDshUpdateActorTool>());
	OutTools.Add(MakeShared<FDshSetActorMaterialTool>());
	OutTools.Add(MakeShared<FDshBuildTestBlockoutTool>());
	OutTools.Add(MakeShared<FDshDeleteActorsTool>());
}
