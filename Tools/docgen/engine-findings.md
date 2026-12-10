# Engine findings from writing the descriptions

Bugs and doc mistakes noticed while reading the C++ for `descriptions/*.json`. Nothing here is fixed yet.
Each batch adds its own section. ✔ = checked against the source by a second reader.

## Batch 1: gameObjects

### Bugs
1. ✔ `T3D/projectile.cpp:175-176`: `activateSeq` and `maintainSeq` are never looked up in the
   projectile shape; they stay -1, so the "activate" and "maintain" animations never play
   (the code at :850 and :1353 that would play them is dead).
2. `T3D/staticShape.cpp:185-191`: `mPowered` isn't initialised in the constructor;
   `getPoweredState` returns garbage until `setPoweredState` is called.
3. `T3D/turret/aiTurretShape.cpp:223, 306, 347`: `AITurretShapeData.stateScan` is stored and sent
   to clients, but the state machine never reads it.
4. ✔ `T3D/proximityMine.cpp:455-485`: the trigger loop keeps going after the mine is triggered, so
   one tick can re-trigger it (sound and callback again), and `onTriggered` gets `sql.mList[0]`
   instead of `sql.mList[i]`, the object that set it off.
5. `T3D/trigger.cpp:762, 810`: `mTripped` is set even when `tripIf` is false, so with TripOnce a
   failed condition on the first entry uses up the only trip.
6. `T3D/trigger.cpp:717-722, 815-820`: inverted check (`objectName != NULL` where `== NULL` was meant);
   unnamed triggers pass NULL to a "%s".
7. `T3D/trigger.cpp`: TripOnce, TrippedBy and tripIf aren't networked, so client-side triggers
   (`TriggerData.clientSide`) always use the defaults.
8. `scene/sceneObject.cpp:642` (`soMountRange(-1, NumMountPoints)`) and `T3D/shapeImage.cpp:595`
   (`mountRange`): both accept 32, but mount points are 0-31; `mountNode` is packed in 5 bits
   (sceneObject.cpp:937), so 32 arrives on clients as 0.
9. `T3D/shapeBase.cpp:476`: AIRepairNode is 31, so slot 31 is overwritten and a `mount31` node is
   never used.
10. `scene/sceneObject.cpp:1972`: `SceneObject::detachChild` doesn't check the object is a child of
    this one; it detaches it from whatever parent it has.
11. `ts/assimp/assimpShapeLoader.cpp:211-214`: `aiProcess_ConvertToLeftHanded & ~aiProcess_MakeLeftHanded`
    is always in the flags, which turns FlipUVs and FlipWindingOrder on for every import, so
    `flipUVCoords=false` and `reverseWindingOrder=false` do nothing. `invertNormals` maps to
    `aiProcess_FixInfacingNormals`, which doesn't reverse all normals.
12. `T3D/player.cpp:3455`: `PlayerData.maxUnderwaterForwardSpeed` divides the water drag, but its
    validator allows 0. `ShapeBaseData.maxDamage` can also be 0 and divides in `getDamagePercent`.
13. Scripts: `core/clientServer/scripts/server/connectionToClient.tscript:296` checks
    `isObject(controlMap)` on the server; ActionMaps are client objects, so on a dedicated server
    the map is probably never sent.

### Doc mistakes in the engine
- `T3D/proximityMine.cpp:95`: TriggerSoundAsset is documented as "Arming sound" (copy-paste).
- `console/simObject.cpp:48`: GameTypeMasksType says "The type of animation effect to apply to this
  material" and is in `@ingroup GFX`.
- `T3D/lighting/reflectionProbe.cpp:74, 81`: ReflectProbeType and ReflectionModeEnum are both documented
  as "Type of mesh data available in a shape"; `:187` ReflectionProbe.radius says "The name of the
  material used to render the mesh"; `:207, :216` the probe variables describe light frustums.
- `materials/materialDefinition.cpp:484-500`: footstepSoundId and impactSoundId list IDs 0-17; the code
  accepts 0-3 (`player.cpp:7388, 7426`).
- `T3D/projectile.h:176`: says "= 231 ms"; 7 ticks × 32 ms is 224 ms.
- `T3D/vehicles/vehicle.cpp:333, 338`: the `controlMap` field is added twice.
