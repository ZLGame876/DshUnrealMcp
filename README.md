# DshUnrealMcp

Unreal Engine 5.8 Editor plugin that registers additional tools on the engine's official `ModelContextProtocol` server (`http://127.0.0.1:8000/mcp`). It is a client-agnostic Streamable HTTP MCP server: any MCP client can connect; no dependency on a specific client.

The plugin was built for UE 5.8 pure-Blueprint workflows — blueprint variables, material graphs/instances, actors, reflected properties, and user-defined data assets — while using the engine's official toolsets for blueprint graph editing.

## Features (31 tools)

### PIE runtime control
- `ue_start_pie` — request Play In Editor, or Simulate In Editor with `simulate: true`, for the current editor level. Starting is asynchronous; poll the resulting state.
- `ue_stop_pie` — request ending the active PIE/SIE session and cancel a queued start request.
- `ue_get_pie_state` — read `pieActive`, `requestQueued`, `simulate`, `paused`, `stopQueued`, `status`, `playWorld`, `worldTimeSeconds` and `pieWorldCount`.
- `ue_set_pie_paused` — pause or resume all PIE/SIE worlds (`paused: true/false`).
- `ue_pie_console_command` — run a console command in the active PIE play world (for example `stat fps`, `showflag` or `slomo`) and return captured output.

### Editor & assets
- `ue_get_editor_state` — project, engine version, current level, PIE flag, selected actors.
- `ue_list_assets` — Asset Registry search by path, class and name.
- `ue_add_blueprint_variable` — add a blueprint variable with primitive, struct, enum, object/Actor, Blueprint reference, class reference, soft object/class reference and array/set/map containers.
- `ue_compile_blueprint` — compile and report blueprint status.
- `ue_save_asset` — save one loaded asset.

### Blueprint & material inspection
- `ue_read_blueprint` — parent class, variables with full `FEdGraphPinType` JSON, SCS components, and **all** graphs: ubergraph pages, function graphs, delegate signature graphs, macro graphs, and interface-override graphs from `ImplementedInterfaces`. Each graph has `kind` (plus `interface` for interface overrides); optional `graph` / `functionName` filters; top-level `availableGraphs`, `graphCount`, `totalGraphCount`, `nodesTruncated` and `truncatedGraphs` make completeness explicit (`graphsTruncated` only concerns the graph list itself, which is not capped).
- `ue_read_material` — UMaterial graph (expressions, input/property connections, scalar/vector parameters) and MaterialInstance parameter overrides.

### Scene / Actor
- `ue_list_level_actors` — actors in the current editor level (path, label, class, transform, folder, tags).
- `ue_get_actor` — one actor with components, static meshes and material slots.
- `ue_update_actor` — location, rotation, scale and label.
- `ue_set_actor_material` — assign a material to a StaticMeshComponent slot.
- `ue_spawn_actor` — spawn a native or blueprint class with optional mesh/material and transform.
- `ue_spawn_primitive` — box, sphere, cylinder, cone or plane from `/Engine/BasicShapes`.
- `ue_build_test_blockout` — build a simple test room blockout: floor, four walls, door opening, lintel, roof.
- `ue_delete_actors` — delete explicit actor paths/labels.

### Generic reflected properties
- `ue_get_object_properties` — read properties from an actor, a component (via `componentName`) or an asset path.
- `ue_set_object_properties` — set reflected properties from JSON (structs, object references, containers, defaults).

### Material editing
- `ue_material_add_expression` — add an expression by class path or short name, optionally set its properties and recompile.
- `ue_material_connect` / `ue_material_disconnect` — connect or disconnect expression inputs or material properties.
- `ue_material_remove_expression` — delete a material expression.
- `ue_material_set_instance_parameter` — set scalar, vector, texture or static-switch overrides on a MaterialInstanceConstant.
- `ue_material_recompile` — recompile a UMaterial or update a MaterialInstanceConstant.

### User-defined assets
- `ue_create_user_defined_struct` — create a User Defined Struct asset; optional fields with types, containers, default values and references.
- `ue_create_user_defined_enum` — create a User Defined Enum asset; optional enumerators and bitflags.
- `ue_create_data_table` — create a DataTable asset from a struct and optionally fill rows.

All write tools change data in memory; use `ue_save_asset` (or save the level) to persist. They do not save automatically. Material editing tools return the engine's `compileMessages` array. For blueprint graph editing (nodes, pins, events, functions), use the official `BlueprintTools`; for asset duplicate/delete/rename, use the official `AssetTools` when they are enabled in the project.

## Requirements

- Unreal Engine 5.8 (built and verified on 5.8.4 Installed Build, Windows).
- The engine's official `ModelContextProtocol` plugin (declared as a plugin dependency).
- A UE project/toolchain that can compile Editor C++ modules (for source builds).

## Install

### Build and use in a project

1. Copy this repository to `<YourProject>/Plugins/DshUnrealMcp`.
2. Build the project's Editor target, for example:

   ```powershell
   & "<UE_ROOT>\Engine\Build\BatchFiles\Build.bat" <YourProject>Editor Win64 Development `
     -Project="<PATH>\<YourProject>.uproject" -WaitMutex -NoHotReload
   ```

3. Open the project in the UE 5.8.4 Editor. The MCP server listens at `http://127.0.0.1:8000/mcp` when the official `ModelContextProtocol` server is active (the plugin also calls `StartServer` when no server is running yet).

The checked-in `.uplugin` deliberately has no `"Installed": true` flag, so UBT compiles the source from a project `Plugins` folder.

### Global install for a UE Installed Build

UE 5.8 Installed Builds cannot compile a new source plugin placed under `Engine/Plugins/Experimental`: UBT tries to resolve its module rules from the read-only prebuilt `UE5Rules` assembly and the build fails. A Marketplace-style plugin directory avoids that.

1. Build the plugin from a project staging copy first (above).
2. Move the whole folder to:

   ```text
   <UE_ROOT>\Engine\Plugins\Marketplace\DshUnrealMcp
   ```

3. Add `"Installed": true` to its `.uplugin` (the deployed version also has `"EnabledByDefault": true`), then launch any UE 5.8.4 project. No copy is needed under that project's `Plugins/` directory.
4. An engine upgrade/reinstall can overwrite or remove files under `Engine`; redeploy the plugin afterwards.

The build used to compile this version targets Windows `Development Editor` (`DshUnrealMcp` module, Editor type, PostEngineInit loading phase). Module dependencies: Core, CoreUObject, Engine, UnrealEd, Json, JsonUtilities, ModelContextProtocol, ModelContextProtocolEngine, AssetRegistry, BlueprintGraph, MaterialEditor, AssetTools.

## MCP client

Any Streamable HTTP MCP client can connect to `http://127.0.0.1:8000/mcp`. For example, DeepSeek Harness uses the official `@deepseek-ai/dsh-mcp-client` plugin with `serverName: unreal`; tools are then exposed as `mcp__unreal__ue_*`.

The official Unreal toolset (`BlueprintTools`, `AssetTools`, etc.) is separate: it is available only when the project enables those official MCP toolsets.

## Notes and limitations

- Blueprint graph editing (creating/connecting/deleting nodes, functions, events) is intentionally left to the official `BlueprintTools`.
- Not implemented: adding SCS components to blueprints, standalone log/screenshot tools, runtime snapshots, and transactional undo/redo.
- PIE tools never save the level or assets. `ue_start_pie` refuses to start if a PIE/SIE session is already active or queued; use `ue_stop_pie` first. PIE runtime state and objects exist only for the current session.
- `ue_create_user_defined_struct` removes the engine's auto-created default `MemberVar_0` field when explicit fields are supplied. An empty-field new struct keeps that default bool.
- `ue_create_user_defined_enum` sets display names as requested; the engine internally names entries `NewEnumerator0`, `NewEnumerator1`, etc.
- Temporary test actors/assets should be deleted after validation; do not leave test content in a production level.
- Some tools mutate editor state and several are destructive (`ue_delete_actors`, `ue_material_remove_expression`). Use read-only inspection first and save only intentional changes.
- `ue_build_test_blockout` is a test helper, not final art.

## Repository layout

```text
DshUnrealMcp.uplugin
Source/
  DshUnrealMcp/
    DshUnrealMcp.Build.cs
    Private/
      DshUnrealMcpModule.cpp
      DshMcpToolBase.h/.cpp
      DshMcpToolFactories.h
      DshMcpEditorTools.cpp
      DshMcpPieTools.cpp
      DshMcpSceneTools.cpp
      DshMcpObjectTools.cpp
      DshMcpMaterialEditTools.cpp
      DshMcpAssetTools.cpp
```

## Version history

- **v0.4.0** — PIE runtime control: `ue_start_pie`, `ue_stop_pie`, `ue_get_pie_state`, `ue_set_pie_paused`, `ue_pie_console_command`; 31 tools.
- **v0.3.1** — `ue_read_blueprint` now enumerates interface-override graphs (fixes missing BPI implementation functions), delegate signature graphs and macro graphs; adds `graph` / `functionName` filters plus `kind`, `interface`, `availableGraphs`, `graphCount`, `totalGraphCount`, `nodesTruncated` and `truncatedGraphs`.
- **v0.3.0** — create User Defined Structs, User Defined Enums and DataTables; 26 tools.
- **v0.2.0** — material graph editing, MaterialInstance parameters, reflected property read/write, actor update/material assignment; 23 tools.
- **v0.1.0** — blueprint variable/read/compile, material read, actor read/spawn/delete, level actors, asset list and test blockout; 13 tools.
