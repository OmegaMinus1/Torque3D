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
| `test/` | Four hand-written scenes and a test of the reader that needs neither the engine nor a GPU. |

## What is read

- **Transforms and joints**: translate, rotate with its rotate order, scale, joint orient, rotate axis; parents from
  `createNode -p` and the `parent` command. Transforms that hold no mesh and no joint (cameras, lights, empty groups)
  are left out. A joint whose translate or rotate is driven by nodes the reader doesn't run (a control rig's
  constraints) has no values in the file for those channels; its rest pose comes from the bind pose the joint keeps
  (`.bindPose`), so a character exported with its rig still stands in its bind pose.
- **Meshes that show** (not hidden, not intermediate): for a deformed mesh, the shape its deformer chain starts from
  (`...ShapeOrig`) with its tweaks (`pnts`); map1 UVs; per face-corner normals, or, where the file has none, normals
  made the way Maya makes them (faces averaged by area round a vertex, split at hard edges). Polygons are fanned into
  triangles. Each mesh becomes one Torque mesh with a primitive per material.
- **Materials** by face: Maya's per-face material groups (`instObjGroups` -> `groupId` -> `groupParts`) or one
  shading group for the whole shape. The material list holds the surface shader's name (lambert, blinn, phong,
  phongE, anisotropic, standardSurface, aiStandardSurface, surfaceShader, usdPreviewSurface, StingrayPBS); the reader
  also keeps the shader's colour and its texture maps (below).
- **Texture maps** for each material: the file nodes on its base colour, normal, roughness, metalness, occlusion,
  emission and opacity inputs, by shader type (`color`/`normalCamera`/`incandescence`/`transparency` on Maya's own
  shaders, `base_color`/`specular_roughness`/`metalness`/`emission_color`/`opacity` on standardSurface, the `TEX_*`
  maps on StingrayPBS, the usdPreviewSurface inputs). A normal map is read through a `bump2d` set to tangent or object
  space normals, or an `aiNormalMap`; a `bump2d` used as a height bump is not taken as one. One file on both roughness
  and metalness is a packed (ORM) map.
- **skinClusters**: each vertex's weights (the strongest four, normalised), the joints on the cluster's `matrix[i]`
  inputs, and their bind matrices (`bindPreMatrix[i]` and `geomMatrix`). A mesh keeps only the joints it is weighted
  to: a character's pieces are often each bound to the whole skeleton, and Torque skins a mesh with at most
  `$MaxSkinBones` (70) bones.
- **blendShapes**: each target's full-weight offsets (`inputTargetItem[6000]`), named from the alias list or the node
  driving the weight. They become the mesh's morph targets.
- **Set driven keys** on blend shape weights, as face rigs wire them: a control's channel or its own attribute (added
  with `addAttr`) through driven key curves (`animCurveUU`, `UL`, `UA`, `LU` ... with the driver value as the key's
  time), `blendWeighted` sums and `unitConversion`. The weight at rest is worked out from the values the file gives
  the controls; a control keyed over time animates the weights it drives in the `ambient` sequence, so a face
  animated on its controls plays in Torque. A network that goes through any other node is not read. The controls
  are kept on the shape (`TSShape::morphControls`, saved in the `.cached.dts`): `setMorphControl("node.attribute",
  value)` on a TSStatic or ShapeBase sets the weights of the morphs a control drives, and the Shape Editor's Rig tab
  has a slider for each.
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
- Constraints, IK, expressions, driven keys other than on blend shape weights, character sets, animation layers, Trax clips, and pre and
  post infinity on curves (the first and last key hold).
- Deformers other than skinCluster and blendShape (cluster, lattice, wrap, nonLinear ...), in-between blend shape
  targets, and a skinned mesh's own transform (a skin is placed by its joints, as skinned meshes usually are).
- Pivots, shear, segment scale compensation, and mirrored (negative scale) transforms.
- UV sets other than map1, vertex colours, and a shader's other attributes (scalar roughness, specular, colour
  multipliers ...). Opacity maps are found but not imported: Torque takes opacity from the albedo's alpha.
- Referenced files (`file -r`) and namespaces beyond taking a name's last `|` and `:` part. Nodes are found by their
  leaf name, so two DAG nodes with the same short name under different parents are not told apart.

Mesh names: Torque reads a trailing number as a detail size, while Maya numbers every node (`pCube1`). The importer
gives every mesh the one detail size (`singleDetailSize`) unless the scene has Torque's LOD layout, a top-level
`base##` transform with a `start##` child.

## Finding the textures

Models seldom arrive with their textures where the file says: a `.ma` names paths on the artist's disk
(`D:\Work\...\Hero_Skin_BaseColor.png`), and many name only the base colour, with the other PBR maps left in the
folder beside it. When the asset importer brings in a `.ma` (`MayaShapeLoader::getMaterialMaps`, built on
`MayaAscii::findTextures`), each map is looked for in turn:

1. the path the file names, if it exists here (relative paths from the `.ma`'s folder);
2. the same file name anywhere under the `.ma`'s folder (up to six levels down), nearest first;
3. the same name with another image extension (a `.tga` or `.psd` in the file, a `.png` on disk).

Then the maps the shader leaves out are taken from files that share the base colour's name with another map's suffix,
in the base colour's folder first: `Hero_Skin_BaseColor.png` (or `_BaceColor`, `_Albedo`, `_Diffuse`, `_Color` ...)
brings `Hero_Skin_Normal`, `Hero_Skin_OcclusionRoughnessMetallic` (or `_ORM`), or else separate `_Roughness`,
`_Metallic` and `_AO` maps, and `_Emissive`. The importer adds them to the material as typed images, so the material
gets its normal, ORM config (or roughness / metalness / AO) and glow maps without relying on the import config's suffix
lists. A map the file names but that can't be found is logged as a warning.

## Testing without the engine

```bash
g++ -std=c++17 -IEngine/source Engine/source/ts/maya/mayaAscii.cpp Engine/source/ts/maya/test/mayaAsciiTest.cpp -o mayaAsciiTest
./mayaAsciiTest Engine/source/ts/maya/test
```

`test/rig.ma` is a quad skinned to a joint chain a control rig drives: one joint's channels come from constraints and
only its bind pose is in the file, and another joint is on the skinCluster without weight. The test checks the rest
pose, that the mesh keeps two joints, and that it skins back onto itself.

`test/face.ma` is a quad with four blend shape targets that face controls drive through set driven keys: a slider
attribute, a translate channel keyed over time, a `blendWeighted` sum of two driven curves, and a rotation through a
`unitConversion`. The test checks each weight at rest and the animated ones partway through the keys.

`test/pbr.ma` has three quads with PBR materials wired three ways: an aiStandardSurface with a normal map through
`bump2d`, a packed map on roughness and metalness, and emission; a lambert with only a base colour on another
machine's Windows path, a height bump and a transparency map; a StingrayPBS with colour, normal and AO maps. The test
checks what each shader wires, then builds a folder of stand-in image files in the system's temporary directory and
checks what `findTextures` resolves (moved paths, a changed extension, the maps found beside the base colour), and
removes the folder.

`test/cube.ma` is a unit cube with UVs and two materials on its faces (one with a file texture) under a moved, turned
and scaled transform, next to a camera that must be left out. `test/skinned.ma` is a two-segment column skinned to two
joints, with a blend shape and three keyed curves (a linear rise, an auto-tangent bend, the blend shape weight). The
test checks the counts (transforms, meshes, parts, vertices, triangles, materials, joints, morphs, curves), the
winding against the normals, UVs, the weights, curve values between keys, and a skinned vertex at a keyed frame.
