# Maya ASCII (`.ma`) shape import

A `.ma` file holds no stored model. It is MEL: the commands (`createNode`, `setAttr`, `connectAttr`, `parent`,
`currentUnit` ...) that rebuild the scene when Maya opens it. This importer runs the part of that language a game
shape needs, then hands the result to `TSShapeLoader` like the Collada and Assimp importers do. A `.ma` loads
anywhere a shape does (`TSShape` resources, `TSStatic`, `ShapeAsset`, the asset importer), is cached next to the
file as `<name>.cached.dts` (with the sequence as `<name>.cached_ambient.dsq`), and takes a `TSShapeConstructor`'s
import options: `upAxis`, `unit`, `lodType`, `singleDetailSize`, `matNamePrefix`, and the always/never import lists.

No library and no CMake option: the reader is plain C++.

| File | What it does |
| --- | --- |
| `mayaAscii.h/.cpp` | The reader: runs the commands into nodes and connections, then evaluates meshes, skins, blend shapes, materials and curves. Standard C++ only, no Torque headers, so it builds and tests on its own. |
| `mayaShapeLoader.h/.cpp` | Registers the `ma` extension and turns the scene into a `TSShape` (`MayaShapeLoader`, plus the sequence and material classes). |
| `mayaAppNode.h/.cpp`, `mayaAppMesh.h/.cpp` | The scene's transforms and meshes as `AppNode` / `AppMesh`. |
| `test/` | Two hand-written scenes and a test of the reader that needs neither the engine nor a GPU. |

## What is read

- **Transforms and joints**: translate, rotate with its rotate order, scale, joint orient, rotate axis; parents from
  `createNode -p` and the `parent` command. Transforms that hold no mesh and no joint (cameras, lights, empty groups)
  are left out.
- **Meshes that show** (not hidden, not intermediate): for a deformed mesh, the shape its deformer chain starts from
  (`...ShapeOrig`) with its tweaks (`pnts`); map1 UVs; per face-corner normals, or, where the file has none, normals
  made the way Maya makes them (faces averaged by area round a vertex, split at hard edges). Polygons are fanned into
  triangles. Each mesh becomes one Torque mesh with a primitive per material.
- **Materials** by face: Maya's per-face material groups (`instObjGroups` -> `groupId` -> `groupParts`) or one
  shading group for the whole shape. The material list holds the surface shader's name (lambert, blinn, phong,
  phongE, anisotropic, standardSurface, aiStandardSurface, surfaceShader, usdPreviewSurface); the reader also keeps
  the shader's colour and the file texture on its colour.
- **skinClusters**: each vertex's weights (the strongest four, normalised), the joints on the cluster's `matrix[i]`
  inputs, and their bind matrices (`bindPreMatrix[i]` and `geomMatrix`).
- **blendShapes**: each target's full-weight offsets (`inputTargetItem[6000]`), named from the alias list or the node
  driving the weight. They become the mesh's morph targets.
- **Animation**: curves driven by time (`animCurveTL`, `animCurveTA`, `animCurveTU`) on translate, rotate and scale
  channels and on blend shape weights, sampled into one sequence, `ambient`, over the playback range
  (`playbackOptions -min/-max` in the scene's configuration script, else the keys' span). Step, step-next, linear and
  flat tangents are exact; spline, clamped, auto and plateau are cubic curves through the keys with tangents worked out
  the way those types shape them (flat at peaks and holds, no overshoot); fixed tangents use the file's tangent
  direction. Tangent weights are not read.
- **Units**: `currentUnit` linear, angular and time units. Geometry and matrices are in centimetres as Maya keeps them,
  so a shape comes in at 0.01 unless a `TSShapeConstructor` sets `unit`. Maya's Y up becomes Torque's Z up (Maya's
  front, +Z, faces Torque's -Y), unless `upAxis` is set.

## What is not read

- Maya Binary (`.mb`): the format is not published.
- Construction history: the mesh must hold its own points and faces, as it does once history is deleted or for any
  shape a deformer starts from. A mesh whose geometry only exists as the output of a `polyCube`, `polySmooth` ... node
  is skipped.
- NURBS and subdivision surfaces, curves, particles, lights and cameras.
- Constraints, IK, expressions, driven keys (`animCurveU*`), character sets, animation layers, Trax clips, and pre and
  post infinity on curves (the first and last key hold).
- Deformers other than skinCluster and blendShape (cluster, lattice, wrap, nonLinear ...), in-between blend shape
  targets, and a skinned mesh's own transform (a skin is placed by its joints, as skinned meshes usually are).
- Pivots, shear, segment scale compensation, and mirrored (negative scale) transforms.
- UV sets other than map1, vertex colours, and the rest of a shader's attributes (only the name reaches the shape).
- Referenced files (`file -r`) and namespaces beyond taking a name's last `|` and `:` part. Nodes are found by their
  leaf name, so two DAG nodes with the same short name under different parents are not told apart.

Mesh names: Torque reads a trailing number as a detail size, while Maya numbers every node (`pCube1`). The importer
gives every mesh the one detail size (`singleDetailSize`) unless the scene has Torque's LOD layout, a top-level
`base##` transform with a `start##` child.

## Testing without the engine

```bash
g++ -std=c++17 -IEngine/source Engine/source/ts/maya/mayaAscii.cpp Engine/source/ts/maya/test/mayaAsciiTest.cpp -o mayaAsciiTest
./mayaAsciiTest Engine/source/ts/maya/test
```

`test/cube.ma` is a unit cube with UVs and two materials on its faces (one with a file texture) under a moved, turned
and scaled transform, next to a camera that must be left out. `test/skinned.ma` is a two-segment column skinned to two
joints, with a blend shape and three keyed curves (a linear rise, an auto-tangent bend, the blend shape weight). The
test checks the counts (transforms, meshes, parts, vertices, triangles, materials, joints, morphs, curves), the
winding against the normals, UVs, the weights, curve values between keys, and a skinned vertex at a keyed frame.
