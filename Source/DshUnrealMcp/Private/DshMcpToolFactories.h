#pragma once

#include "CoreMinimal.h"
#include "IModelContextProtocolTool.h"

void AddDshEditorTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
void AddDshPieTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
void AddDshSceneTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
void AddDshObjectTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
void AddDshMaterialEditTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
void AddDshAssetTools(TArray<TSharedRef<IModelContextProtocolTool>>& OutTools);
