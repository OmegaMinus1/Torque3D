//-----------------------------------------------------------------------------
// Copyright (c) Torque3D contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#ifndef _RTSCENEMANAGER_H_
#define _RTSCENEMANAGER_H_

#ifndef _GFXDEVICE_H_
#include "gfx/gfxDevice.h"
#endif
#ifndef _TDICTIONARY_H_
#include "core/util/tDictionary.h"
#endif
#ifndef _TSIGNAL_H_
#include "core/util/tSignal.h"
#endif

class SceneManager;
class SceneRenderState;
class SceneObject;
class TSMesh;
class TSSkinMesh;
class TSShapeInstance;
class TerrainBlock;
class DecalRoad;
class DecalManager;
class ShapeBase;
class ConvexShape;
class MeshRoad;
class GroundCover;
class HairStrands;
class Precipitation;
class TSMaterialList;
class Forest;
class BaseMatInstance;
class GFXShader;
class GFXShaderConstBuffer;

/// Keeps the ray tracing acceleration structures for the client scene.
///
/// Each static mesh gets one bottom-level structure (BLAS), built the first
/// time an instance of it comes within range and shared by every instance.
/// Terrain gets one BLAS per 64x64-square tile, rebuilt when edited. Each
/// frame, on the first diffuse pass, the objects within the RT radius of the
/// camera are gathered into a top-level structure (TLAS), which is bound to
/// register t0 for shaders that trace (GFXDevice::setAccelStructure).
///
/// For shading what rays hit, each BLAS also keeps its triangles' vertex
/// indices, materials and vertex attributes in a storage buffer, and each
/// frame three tables are uploaded (see HitTables and rtScene.hlsl).
///
/// Meshes with an alpha-tested material build as non-opaque, and the shaders
/// that trace test the material's alpha on candidate hits (rtScene.hlsl,
/// RT_RESOLVE_ALPHA_TEST).
///
/// Forest items within the radius are instances of their item shape's BLAS.
///
/// Skinned meshes get a BLAS per shape instance, skinned on the CPU with the
/// bone transforms the renderer uses and refitted when the pose changes
/// (rebuilt every $pref::Video::RT::skinRebuildInterval refits). The pose is
/// the one the shape last rendered with, so it trails by up to a frame.
///
/// The scene is two TLASes. The static one holds forest items and still
/// TSStatics (no ambient animation, skin or morphs) within the radius plus
/// staticRecenter of it, and is rebuilt only when the camera has moved
/// staticRecenter times the radius from where it was built, or when a member
/// moves, hides, changes shape or materials, or is added or removed. A member
/// that moves is traced as dynamic until it has been still a while. The
/// dynamic one holds everything else (players, vehicles, animated and skinned
/// shapes, terrain, the ground plane) and is rebuilt every frame. Shaders
/// trace both (rtScene and rtDynamicScene); an instance's index in the hit
/// tables is its InstanceContributionToHitGroupIndex, static instances first.
///
/// Precipitation's gpuDrops rain and snow: the near box's streaks, as many as
/// smPrecipMax, two crossed quads each, in one BLAS rebuilt every frame. They
/// are non-opaque: a candidate passes with the chance of its opacity (rtScene.hlsl,
/// RT_MAT_PRECIP), the same drops for every ray where nothing sets a seed (RT
/// reflections and shadows), anew each ray in the path tracer.
///
/// Not covered yet: billboards.
class RTSceneManager
{
public:
   /// @name Preferences ($pref::Video::RT::*)
   /// @{
   static bool smEnabled;       ///< Master switch.
   static F32 smRadius;         ///< Objects within this distance are traced.
   static S32 smLodDrop;        ///< Detail levels below the highest to trace.
   static S32 smBuildBudget;    ///< BLAS builds per frame; the rest wait.
   /// While a video is captured with RT lighting and no path traced view: rendered frames each
   /// captured frame holds for, so the lighting's history settles as at play's frame rates.
   static S32 smCaptureFrames;
   static void _onCaptureReady(bool& ready);
   static void _onCaptureAdvance();
   /// While path tracing: its frames are long, and its average starts over
   /// each frame until nothing waits, so it builds more of them per frame.
   static S32 smPathTraceBuildBudget;
   static S32 smTerrainStep;    ///< Terrain squares per triangle edge (1 = full).
   static bool smTerrainSlopeCull; ///< Lets shadow and AO rays skip terrain they outclimb.
   static S32 smTerrainCell;       ///< Terrain squares per cell side.
   static S32 smAlphaMaskSize;     ///< Largest alpha mask side in texels, 0 for none.
   static F32 smTerrainLodDistance; ///< Terrain cells this far out halve their detail, and again at each doubling (0 = off).
   static U32 terrainCellSize();   ///< smTerrainCell as a power of two from 8 to 128.
   static S32 smSkinRebuildInterval; ///< Refits of a skinned BLAS between rebuilds.
   static bool smGpuSkinning;        ///< Skin the ray traced copies of skinned meshes with a compute shader.
   static bool smStaticScene;        ///< Keep still objects in a TLAS of their own, rebuilt only as needed.
   static F32 smStaticRecenter;      ///< Camera travel, in radii, that rebuilds the static TLAS around it.
   static F32 smFarRadius;           ///< Static objects out to here, at their lowest detail (the far ring).
   static bool smGroundCover;        ///< Trace GroundCover billboards.
   static bool smGroundCoverUnseen;  ///< And their cells out of view (the path tracer always).
   static bool smHairCurves;         ///< Hair as the device's curves where it has them, not triangle ribbons.
   static S32 smHairRibbonStep;      ///< Ribbons: one segment for this many of the strand's (1 all, up to 8).
   static F32 smFarMinSize;          ///< Far objects whose radius over distance is less are left out.
   static bool smPrecipitation;      ///< Trace Precipitation's gpuDrops (falling rain and snow).
   static S32 smPrecipMax;           ///< Drops traced at most (the near box's first ones).
   static F32 smPrecipWidth;         ///< Scales their widths over the raster's.
   /// @}

   static RTSceneManager* get();
   static void shutdown();

   /// True if the device can trace and the master switch is on.
   static bool isActive();

   /// The TLAS rebuilt every frame (the dynamic part of the scene), or NULL.
   GFXAccelStructure* getTop() const { return mTop; }

   /// The static part of the scene, or NULL (none yet, or staticScene off).
   GFXAccelStructure* getStaticTop() const { return mStatic.valid ? mStaticTop.getPointer() : NULL; }

   /// Binds both TLASes for shaders that trace: rtScene (static) and rtDynamicScene, at slots 0 and 1.
   void bindScene() const;

   /// Rebuilds the static TLAS next frame (after edits it can't see: forest item datablocks, mesh visibility).
   void invalidateStatic() { mStatic.dirty = true; }

   /// True once this frame's TLAS and hit tables are built. Until then,
   /// getTop() and the hit tables are last frame's, which may name
   /// structures and frame storage that are gone.
   bool isBuiltThisFrame() const { return mBuiltThisFrame; }
   /// Nothing traced the scene these last frames, or it has everything in
   /// it: no structure waiting for the build budget, no alpha mask to bake.
   /// Until then, what is near the camera may still pop in.
   bool isSettled() const;

   /// Fires once a frame, just after the TLAS and hit tables are built,
   /// before the view that gathered them renders.
   typedef Signal<void()> UpdatedSignal;
   UpdatedSignal& getUpdatedSignal() { return mUpdatedSignal; }

   /// True for the view the TLAS is gathered around: the first diffuse
   /// (not reflection) view each frame. Ray traced effects only run there;
   /// other views keep their raster versions.
   bool isTracedView(const SceneRenderState* state) const;

   /// Counts frames (device start-of-frame events).
   U32 getFrame() const { return mFrame; }

   /// The scene object behind a TLAS instance custom index (for debug views).
   SimObjectId getInstanceObject(U32 customIndex) const;

   struct Stats
   {
      U32 objects = 0;       ///< Scene objects with instances last frame.
      U32 instances = 0;
      U32 meshBlas = 0;      ///< Mesh BLAS in the cache.
      U32 terrainBlas = 0;
      U32 skinnedBlas = 0;   ///< One per skinned mesh of each shape instance.
      U32 skinUpdates = 0;   ///< Skinned BLAS refitted or rebuilt last frame.
      U32 gpuSkins = 0;      ///< Of those, skinned by the compute shader.
      U32 pendingBuilds = 0; ///< Instances skipped last frame for want of a BLAS.
      U32 movingObjects = 0; ///< Moved since the frame before (the denoisers trace these).
      U32 movingSelf = 0;    ///< Of those, the shape the camera looks out of (first person).
      U32 posedSelf = 0;     ///< Of those, its first person weapon and arms animating in place (the view unmoved).
      F32 poseDrift = 0.0f;  ///< How far (metres) their nodes have drifted since they last counted as moved.
      U32 movingOthers = 0;  ///< The rest that moved visibly (past a millimetre, or 1e-4 turning).
      U64 triangles = 0;     ///< In all cached BLAS.
      U64 terrainSlopeClass[4] = { 0, 0, 0, 0 }; ///< Terrain triangles by slope class (MaskTerrainSlope0..3).
      U32 terrainLevelTiles[4] = { 0, 0, 0, 0 }; ///< Terrain cells by detail level (0 = full) as built.
      U32 alphaMasks = 0;       ///< Baked alpha masks in the cache.
      U32 alphaTested = 0;      ///< Alpha tested materials last frame.
      U32 maskedMaterials = 0;  ///< Of those, the ones testing a mask.
      F32 updateMs = 0.0f;      ///< CPU time of the last frame's update (gather, builds recorded, tables).
      U32 staticInstances = 0;  ///< Of instances, the ones in the static TLAS.
      U32 staticObjects = 0;
      U32 staticRebuilds = 0;   ///< Since the scene manager started.
      F32 staticBuildMs = 0.0f; ///< CPU time of the last static rebuild.
      U32 farInstances = 0;     ///< Of staticInstances, the far ring's.
      U32 precipDrops = 0;      ///< Falling drops (or flakes) traced last frame.
   };
   const Stats& getStats() const { return mStats; }

   /// Drops every structure (they are rebuilt as needed).
   void clear();

   /// @name Hit shading tables
   /// Records shaders read by device address (rtScene.hlsl mirrors them).
   /// Built on devices with buffer device addresses and 64-bit shader
   /// integers; the addresses last until the frame completes.
   /// @{

   /// One per TLAS instance, at its InstanceIndex().
   struct GPUInstance
   {
      U32 triangles[2];    ///< Address: uint4 (three indices, material) per triangle.
      U32 vertices[2];     ///< Address: VertexStride bytes per vertex (packHitVertex).
      U32 materialBase;    ///< First of its slots in the slot table (the low 22 bits), and above that a
                           ///< shape's weather coat (CoatShift: packCoat).
      U32 kind;            ///< InstanceKind in the low 8 bits, HitData::split above.
      F32 uvScale[2];      ///< KindPlane: uv = world xy * scale.
   };
   /// GPUInstance::materialBase: the slot in the low bits, a shape's weather coat above (rtScene.hlsl
   /// rtLoadInstance): 5 bits wet + 1 (0 for no coat), 5 bits snow.
   enum { CoatShift = 22, SlotMask = ( 1u << CoatShift ) - 1u };
   /// The coat bits for wet and snow (0 .. 1).
   static U32 packCoat(F32 wet, F32 snow);

   /// A vertex's hit shading attributes: float3 normal, float2 uv, and the
   /// tangent packed as four snorm8 (xyz, and w the bitangent's sign; all
   /// zero for none).
   enum { VertexStride = 24 };
   /// fade: an opacity the vertex multiplies its surface's by (decal roads'
   /// ends), in the tangent's w (its size; the sign is the bitangent's).
   static void packHitVertex(U8* out, const Point3F& normal, const Point2F& uv, const Point4F& tangent,
                             F32 fade = 1.0f);

   enum InstanceKind
   {
      KindMesh = 0,        ///< Normals and uvs from the vertex attributes.
      KindPlane = 1,       ///< Faces +z; uvs from world position.
      /// Strands (GFXAccelGeometryDesc::Curves): triangles holds a uint4 per
      /// segment (its first point, 0, 0, material slot), vertices a float4
      /// per point (object space position, radius).
      KindCurve = 2,
   };

   /// Indexed by the slot table, which maps instance material slots here.
   struct GPUMaterial
   {
      F32 baseColor[4];    ///< Linear; multiplies the diffuse texture.
      F32 roughness;
      F32 metalness;
      U32 flags;           ///< MaterialFlags.
      U32 diffuseTex;      ///< Bindless texture indices, U32_MAX for none.
      U32 ormTex;          ///< AO, roughness, metalness in r, g, b.
      U32 normalTex;
      F32 alphaRef;        ///< 0-1, with MatAlphaTest.
      U32 glowTex;         ///< Emission map (Material glowMap), U32_MAX for none.
      F32 glowMul;         ///< Scales the emission map before its curve.
      U32 maskAddress[2];  ///< The alpha test's bit mask (AlphaMask), 0 to sample the texture.
      U32 maskSize;        ///< log2 of its width, and of its height << 8.
      F32 emissive[3];     ///< Light it gives off, linear: emissiveColor * emissiveStrength.
      F32 normalStrength;  ///< Scales the normal map's tangent-space slope.
      F32 aoStrength;      ///< 0 ignores the ORM map's occlusion, 1 applies it fully.
      F32 skinScatter;     ///< MatSkin: how far light scatters under it, 0-1 (Material subSurfaceScatter).
      U32 skinMapTex;      ///< MatSkin: its subSurfaceMap (r times skinScatter), U32_MAX for none.
      U32 pad[1];
   };
   enum MaterialFlags
   {
      MatInvertRoughness = BIT(0), ///< The ORM texture holds smoothness.
      MatAlphaTest = BIT(1),
      MatGlow = BIT(2),            ///< Emits ten times its colour (Material glow).
      MatTranslucent = BIT(3),
      MatNormalBC3 = BIT(4),       ///< The normal map holds x, y in a, g (MFT_IsBC3nm).
      MatNormalBC5 = BIT(5),       ///< The normal map holds x, y in r, g (MFT_IsBC5nm).
      MatTerrain = BIT(6),         ///< A terrain's base texture; maskAddress is its TerrainDetail.
      MatGroundCover = BIT(7),     ///< GroundCover's grass: its up-facing normals are kept from either side.
      MatDoubleSided = BIT(8),     ///< Drawn from both sides: its back faces are surfaces too (RTGI's inside test).
      /// Hair strands (KindCurve): roughness is the fibre's longitudinal
      /// roughness (beta_m), metalness its azimuthal roughness (beta_n), the
      /// base colour its colour (the path tracer's hair BSDF absorbs by it).
      MatHair = BIT(9),
      /// Falling rain or snow (Precipitation): a candidate passes with the chance of its opacity, the
      /// vertices' fade (rtScene.hlsl rtAlphaTestPasses).
      MatPrecip = BIT(10),
      MatSkin = BIT(11),           ///< Skin (subSurfaceScatter): lit as the deferred evaluateSkinBRDF.
      /// Takes the season's colours on its green (Material::takesSeason, the raster's MFT_SeasonTint).
      MatSeasonal = BIT(12),
      /// Snow lying settles on what faces up (Material::takesSnow, the raster's MFT_SnowCover).
      MatSnow = BIT(13),
   };

   struct HitTables
   {
      U64 instances = 0;
      U64 slots = 0;       ///< U32 each.
      U64 materials = 0;
      U64 objectMotion = 0; ///< Three float4 rows per object: world now to world last frame.
      U64 movingBoxes = 0;  ///< Two float4 per object that moved: world box min (w: object index), max.
      S32 movingCount = 0;  ///< Boxes in movingBoxes; -1 when too many moved to list.
      U32 instanceCount = 0;
      U32 slotCount = 0;
      U32 materialCount = 0;
      U32 objectCount = 0;
   };
   /// This frame's tables; all zero when there are none.
   const HitTables& getHitTables() const { return mHitTables; }

   /// Sets $rtInstances, $rtMaterialSlots, $rtMaterials and $rtObjectMotion (uint2 each),
   /// their counts and $rtTablesValid on @a consts. False if there are no tables.
   bool setHitTableConsts(GFXShader* shader, GFXShaderConstBuffer* consts) const;
   /// @}

private:
   RTSceneManager();
   ~RTSceneManager();

   /// Triangles then vertex attributes, for GPUInstance.
   struct HitData
   {
      GFXStorageBufferRef buffer;
      U32 vertexOffset = 0;
      /// Where the BLAS's second (opaque) geometry starts among the
      /// triangles, 0 for one geometry; the first holds the alpha-tested.
      U32 split = 0;
      /// Its uvs per metre of surface in its own space (texture detail at a
      /// hit follows it), 0 unknown.
      F32 uvPerMetre = 0.0f;
   };
   /// The uvs a metre of surface covers, over the triangles' areas.
   static F32 _uvPerMetre(const Vector<Point3F>& positions, const Vector<U32>& indices, const Vector<Point2F>& uvs);

   struct MeshEntry
   {
      GFXAccelStructureRef blas;
      HitData hit;
      bool alphaTest = false; ///< Built non-opaque: some material alpha tests.
      bool failed = false;   ///< No triangles; don't try again.
   };

   /// A skinned mesh of one shape instance.
   struct SkinEntry
   {
      GFXAccelStructureRef blas;
      HitData hit;                ///< Triangles; vertex attributes come per frame.
      Vector<U32> indices;
      Vector<Point3F> positions;  ///< Skinned, shape space.
      Vector<Point3F> normals;
      Vector<Point4F> restTangents; ///< As the mesh holds them, w the bitangent's sign.
      Vector<Point4F> tangents;     ///< Skinned.
      Vector<Point2F> uvs;
      Vector<MatrixF> bones;      ///< The pose last skinned.
      U64 vertexAddress = 0;      ///< This frame's vertex attributes.
      U32 vertexFrame = 0;
      U32 morphVersion = 0;       ///< The shape's morph weights last skinned (TSShapeInstance::getMorphVersion).
      GFXStorageBufferRef gpuOutput; ///< Skinned on the GPU: positions, then hit vertices at gpuAttrOffset.
      U32 gpuAttrOffset = 0;
      bool gpu = false;           ///< Last skinned by the compute shader.
      U32 refits = 0;
      U32 lastSeenFrame = 0;
      U32 alphaTris = 0;          ///< The first triangles, alpha-tested.
      bool alphaTest = false;
      bool failed = false;
   };
   typedef Map<TSMesh*, SkinEntry> SkinMeshes;

   /// A cell of the heightmap, traced as one structure.
   struct TerrainTile
   {
      GFXAccelStructureRef blas;
      HitData hit;
      U8 slopeMask = GFXAccelInstance::MaskTerrainSlope3; ///< Its steepest slope's class.
      bool dirty = true;    ///< The heightmap changed under it.
      U8 level = 0;         ///< Detail level it wants (step = terrainStep << level).
      U8 builtLevel = 0;    ///< Detail level of blas.
      U16 builtEdge[4] = { 0, 0, 0, 0 }; ///< Steps of its -x, +x, -y, +y edges in blas.
   };

   struct TerrainEntry
   {
      Vector<TerrainTile> tiles;
      U32 tilesPerSide = 0;
      U32 cellSize = 0;         ///< Squares per tile side.
      U32 blockSize = 0;
      U32 lastSeenFrame = 0;
      /// Its layers' detail maps, for hits to add as the raster terrain does:
      /// a header, a record a layer, then the layer map, four squares a word.
      GFXStorageBufferRef detail;
      U32 detailHash = 0;       ///< Of what @a detail was built from.
      bool layersDirty = true;
   };
   /// The terrain's detail buffer, rebuilt when its layers or materials change.
   void _updateTerrainDetail(TerrainBlock* terrain, TerrainEntry& entry);

   void _onPreRender(SceneManager* scene, const SceneRenderState* state);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _onMeshDestroyed(TSMesh* mesh);
   void _onTerrainUpdate(U32 flags, TerrainBlock* terrain, const Point2I& min, const Point2I& max);
   void _onMaterialFlush() { mStatic.dirty = true; }

   /// @name The static TLAS
   /// @{

   /// A material the tables hold, in table order: a material instance, or a texture (_addTextureMaterial).
   struct MaterialKey
   {
      BaseMatInstance* material = NULL;
      GFXTextureObject* texture = NULL;
   };

   /// Something the static TLAS was built from, checked every frame for changes: a scene object (a TSStatic
   /// or a Forest), or a forest item datablock whose shape and materials its items use.
   struct StaticMember
   {
      SimObjectPtr<SimObject> owner;
      SimObjectId id = 0;
      MatrixF transform;              ///< Scene objects: render transform, scale applied.
      TSShapeInstance* shape = NULL;
      TSMaterialList* materials = NULL;
      Vector<BaseMatInstance*> matInsts;
      const void* forestData = NULL;
      U32 forestVersion = 0;
      bool animated = false;          ///< TSStatic: plays an ambient animation.
   };

   struct StaticScene
   {
      bool valid = false;
      bool dirty = false;
      bool incomplete = false;        ///< Some BLAS weren't built yet: rebuild as the budget allows.
      Point3F center = Point3F::Zero; ///< Camera position it was gathered around.
      F32 radius = 0.0f;              ///< smRadius then.
      F32 gatherRadius = 0.0f;        ///< What it holds in full: radius * (1 + smStaticRecenter).
      F32 farRadius = 0.0f;           ///< And out to here, the far ring (0 for none); smFarRadius then.
      F32 farMinSize = 0.0f;
      F32 outerRadius = 0.0f;         ///< The larger of the two: its candidates are hashed within this.
      F32 windRadius = 0.0f;          ///< Forest items the wind bends within this of center are left out: added each frame, bent.
      S32 lodDrop = 0;
      U32 candidateHash = 0;          ///< Of the static candidates within gatherRadius.
      U32 candidateCount = 0;
      Vector<GFXAccelInstance> instances;
      Vector<GPUInstance> gpuInstances;
      Vector<U32> slots;
      Vector<MaterialKey> materials;
      Vector<SimObjectId> objects;    ///< By custom index; static objects come first.
      Vector<StaticMember> members;
      Map<SimObjectId, bool> memberIds; ///< Scene objects only.
      Vector<GFXAccelStructureRef> bottoms;   ///< Held while the TLAS names them (each once).
      Vector<U32> bottomVersions;             ///< Their versions when it was built (compaction moves them).
      Vector<GFXStorageBufferRef> buffers;    ///< The hit data its table entries point into.
      Vector<GFXTexHandle> textures;          ///< Of texture materials.
      U32 farInstances = 0;
   };

   /// True for a scene object that belongs in the static TLAS.
   bool _isStaticCandidate(SceneObject* obj) const;
   /// True if the static TLAS must be rebuilt this frame.
   bool _staticNeedsRebuild(SceneManager* scene, const Point3F& camera, F32 radius);
   /// Hash and count of the static candidates within @a box.
   void _hashCandidates(SceneManager* scene, const Box3F& box, U32& outHash, U32& outCount) const;
   /// Gathers and builds the static TLAS; leaves its tables as this frame's first entries.
   void _buildStatic(SceneManager* scene, const Point3F& camera, F32 radius);
   /// Puts the static TLAS's tables back as this frame's first entries.
   void _restoreStatic();
   StaticMember _makeMember(SimObject* owner, TSShapeInstance* shape) const;
   bool _memberChanged(const StaticMember& member);

   StaticScene mStatic;
   GFXAccelStructureRef mStaticTop;
   bool mGatheringStatic = false;
   Map<SimObjectId, U32> mDynamicUntil;  ///< Static candidates that moved: traced as dynamic until this frame.
   Vector<MaterialKey> mMaterialKeys;    ///< Parallel to mGpuMaterials.
   /// @}

   void _update(SceneManager* scene, const SceneRenderState* state);
   /// @a far: in the far ring, at the shape's lowest mesh detail.
   void _addShape(SceneObject* obj, TSShapeInstance* shape, U32 objectIndex, bool far = false);
   /// A ShapeBase, as the raster draws it: in first person its own shape
   /// only casts shadows (or is left out), and its mounted images are there.
   /// True if it added first person mounted images under objectIndex + 1:
   /// they move with the view, not the shape (_addViewModelMotion).
   bool _addShapeBase(ShapeBase* shape, U32 objectIndex);
   bool _addShapeBaseParts(ShapeBase* shape, U32 objectIndex);
   void _addViewModelMotion(const MatrixF& camToWorld);
   /// Non-zero: the mask _addShapeInstance gives its instances.
   U8 mShapeMask = 0;
   /// The weather coat _pushInstance gives the shape's instances (GPUInstance::materialBase's high bits).
   U32 mShapeCoat = 0;
   /// Records @a obj's motion since last frame for the object index just added.
   void _addObjectMotion(SceneObject* obj);
   /// The object just added changed shape in place (hair the wind or its
   /// skin moved): it counts as moving, so the path tracer keeps a short
   /// history near it, as near objects that move.
   bool mObjectPosed = false;
   /// @a materialBase is the shape's first slot, from _addShapeMaterials.
   void _addShapeInstance(const MatrixF& objToWorld, TSShapeInstance* shape, U32 materialBase, U32 objectIndex,
                          bool far = false);
   void _extendObjectGeometryBox(const MatrixF& meshToWorld, TSMesh* mesh);
   U32 _addShapeMaterials(TSShapeInstance* shape);
   /// Which forest items: all of them, all but those the wind bends near the static scene's
   /// centre (the static scene's), or only those (each frame's).
   enum ForestWind { ForestAll, ForestStill, ForestWindy };
   /// Items within @a radius, and those out to @a farRadius big enough to see (the far ring).
   void _addForest(Forest* forest, const Box3F& box, const Point3F& camera, F32 radius, U32 objectIndex,
                   F32 farRadius = 0.0f, ForestWind which = ForestAll);
   /// The static scene's wind ring: smWindEffectRadius, plus how far the camera goes before it's gathered again.
   F32 _windRadius(F32 radius) const;
   void _addTerrain(TerrainBlock* terrain, const Point3F& camera, U32 objectIndex);
   void _addGroundPlane(SceneObject* plane, const Point3F& camera, U32 objectIndex);
   /// A DecalRoad: its strip over the terrain, lifted a little off it.
   void _addDecalRoad(DecalRoad* road, U32 objectIndex);
   void _addConvexShape(ConvexShape* brush, U32 objectIndex);
   void _addMeshRoad(MeshRoad* road, U32 objectIndex);
   /// The DecalManager's decals within @a radius: one strip over what they
   /// lie on, lifted a little off it, rebuilt when they change.
   void _addDecals(DecalManager* decals, const Point3F& camera, F32 radius, U32 objectIndex);
   /// A GroundCover's cells: their billboards as crossed quads.
   void _addGroundCover(GroundCover* cover, U32 objectIndex);
   struct CoverEntry
   {
      GFXAccelStructureRef blas;
      HitData hit;
      U32 generation = 0;       ///< The cell's when built.
      U32 lastSeenFrame = 0;
   };
   struct RoadEntry
   {
      GFXAccelStructureRef blas;
      HitData hit;
      U32 version = U32_MAX;    ///< The road geometry's it was built from.
      U32 lastSeenFrame = 0;
      bool alphaTest = false;   ///< ConvexShapes: some material cut out or blended
      U32 pose = 0;             ///< Skinned hair: the pose it was last built or refit to.
      U32 refits = 0;           ///< Skinned hair: refits since its last build.
      U64 vertexAddress = 0;    ///< Skinned hair: this frame's points (frame storage).
      U32 vertexFrame = U32_MAX; ///< The frame they were sent in.
      U32 motionPose = 0;       ///< Hair: the pose last frame's motion saw.
   };

   RoadEntry mDecals;            ///< version: of the decals gathered
   U32 mDecalsHash = 0;
   U32 mDecalsBuilt = U32_MAX;   ///< The version mDecals' BLAS holds.
   Vector<BaseMatInstance*> mDecalMaterials;

   /// Brushes and mesh roads: @a entry's BLAS and hit data rebuilt for
   /// @a version if it differs, and an instance of it pushed.
   void _addBuiltGeometry(RoadEntry& entry, U32 version, const Vector<Point3F>& positions,
                          const Vector<Point3F>& normals, const Vector<Point4F>& tangents,
                          const Vector<Point2F>& uvs, const Vector<U32>& indices, const Vector<U32>& triMaterials,
                          const Vector<BaseMatInstance*>& materials, const MatrixF& transform, U32 objectIndex);

   /// @a materials numbers the mesh's material slots (may be NULL).
   MeshEntry* _getMeshBlas(TSMesh* mesh, S32 frame, TSMaterialList* materials);
   /// Skins @a mesh for @a shape's current pose and refits its BLAS.
   SkinEntry* _getSkinBlas(TSShapeInstance* shape, TSMesh* mesh, const Vector<MatrixF>& transforms,
                           TSMaterialList* materials);
   /// Skins @a entry's mesh with the compute shader into entry.gpuOutput, from @a restVerts and @a restNorms
   /// (a morphed rest pose) when given. False if it can't, for the CPU to do it.
   bool _gpuSkin(SkinEntry& entry, TSSkinMesh* mesh, const Vector<MatrixF>& bones,
                 const Vector<Point3F>* restVerts, const Vector<Point3F>* restNorms);
   bool _initSkinShader();
   /// @a step is the tile's squares per triangle edge; @a edgeStep its four
   /// edges' (-x, +x, -y, +y), each a multiple of @a step: edge vertices
   /// between that coarser step's samples lie on the line between them.
   void _buildTerrainTile(TerrainBlock* terrain, U32 tileX, U32 tileY, U32 cell, U32 step, const U32 edgeStep[4],
                          TerrainTile& outTile);

   /// Uploads triangles (indices and material) and vertex attributes.
   static HitData _makeHitData(const Vector<U32>& indices, const Vector<U32>& triMaterials,
                               const Vector<Point3F>& normals, const Vector<Point2F>& uvs,
                               const Vector<Point4F>& tangents, const Vector<F32>* fades = NULL);
   bool _wantsHitData() const { return mHitDataSupported; }
   /// @a vertexAddress, when not 0, replaces the hit data's vertex attributes.
   void _pushInstance(const GFXAccelInstance& inst, const HitData* hit, U32 materialBase, U32 kind,
                      const Point2F& uvScale = Point2F(0.0f, 0.0f), U64 vertexAddress = 0);
   U32 _addMaterial(BaseMatInstance* mat);

   /// An alpha-tested texture's cut-out as one bit a texel, baked by
   /// rtAlphaMaskC.hlsl: ray queries test a bit instead of sampling the
   /// texture, which costs far more inside traversal.
   struct AlphaMask
   {
      GFXTexHandle texture;        ///< Held while the mask is cached (its address is the key).
      GFXStorageBufferRef buffer;
      U32 size = 0;                ///< GPUMaterial::maskSize.
      F32 threshold = 0.0f;
      U32 lastUsedFrame = 0;
      bool baked = false;
   };
   /// The mask of @a texture for alpha at least @a threshold, queued to bake
   /// if new, or NULL if there is none (yet).
   const AlphaMask* _alphaMask(GFXTextureObject* texture, F32 threshold);
   /// Bakes the masks queued this frame, then drops those unused a while.
   void _bakeAlphaMasks();
   bool _initMaskShader();
   U32 _addTextureMaterial(GFXTextureObject* diffuse, U64 terrainDetail = 0);
   /// A material of a colour and roughness alone (no textures), not shared.
   U32 _addPlainMaterial(const LinearColorF& color, F32 roughness, F32 metalness, U32 flags);
   void _addHair(HairStrands* hair, U32 objectIndex);
   /// Precipitation's falling drops near @a camera (smPrecipMax at most), in one BLAS rebuilt each frame.
   void _addPrecipitation(Precipitation* precip, const Point3F& camera, U32 objectIndex);
   struct PrecipEntry
   {
      GFXAccelStructureRef blas;
      HitData hit;               ///< Triangles for capacity drops (their vertices come per frame).
      U32 capacity = 0;          ///< Drops the BLAS and triangles hold; the unused are collapsed to a point.
      Vector<U32> indices;       ///< Two quads a drop, for capacity drops.
      Vector<Point3F> corners;   ///< This frame's, eight a drop.
      Vector<F32> opacity;
      Vector<U8> attrs;          ///< This frame's packed hit vertices.
   };
   PrecipEntry mPrecip;
   void _uploadHitTables();
   bool _canBuild();

   Map<TSMesh*, MeshEntry> mMeshes;
   Map<SimObjectId, TerrainEntry> mTerrains;
   Map<SimObjectId, RoadEntry> mRoads;
   Map<SimObjectId, RoadEntry> mBrushes;   ///< ConvexShapes and MeshRoads
   Map<SimObjectId, RoadEntry> mHair;      ///< HairStrands; version: their curves'
   Map<const void*, CoverEntry> mCovers;  ///< By cell; keys are never dereferenced.
   Map<TSShapeInstance*, SkinMeshes> mSkins;  ///< Dropped when unseen for a while.
   Vector<U32> mTempTriMaterials;
   GFXAccelStructureRef mGroundQuad;
   GFXAccelStructureRef mTop;

   Vector<GFXAccelInstance> mInstances;
   Vector<SimObjectId> mInstanceObjects;  ///< By custom index.

   bool mHitDataSupported;
   Vector<GPUInstance> mGpuInstances;     ///< Parallel to mInstances.
   Vector<U32> mSlots;
   Vector<GPUMaterial> mGpuMaterials;
   Vector<F32> mObjectMotion;             ///< 12 per object, by custom index.
   Vector<F32> mMovingBoxes;              ///< 8 per object that moved since last frame.
   U32 mMovingObjects;
   U32 mMovingSelf = 0;
   U32 mPosedSelf = 0;
   U32 mMovingOthers = 0;
   /// The world box of the meshes the object being added put in the scene,
   /// for its moving box: a shape's declared bounds needn't hold its geometry.
   Box3F mObjectGeometryBox;
   /// Past this many moving objects the denoisers look under every pixel instead.
   static const U32 MaxMovingBoxes = 64;
   Map<SimObjectId, MatrixF> mObjectTransforms;      ///< This frame's, object to world.
   Map<SimObjectId, MatrixF> mPrevObjectTransforms;  ///< Last frame's.
   MatrixF mViewModelCamera;      ///< This frame's first person image to world (the camera's when none), for their motion.
   MatrixF mPrevViewModelCamera;  ///< Last frame's.
   MatrixF mViewModelImage;       ///< This frame's first image at the eye, as drawn: the camera with the image's bob and sway.
   bool mHasViewModelImage;
   Vector<Point3F> mViewModelNodes;  ///< This frame's first person shapes' node positions: their animation (the arms' skin, a recoil) moves them where the transform doesn't.
   Vector<Point3F> mViewModelRef;    ///< As they were when they last counted as moved.
   bool mHasViewModel;
   bool mHadViewModel;
   Map<BaseMatInstance*, U32> mMaterialIndex;
   Map<GFXTextureObject*, U32> mTextureMaterialIndex;
   HitTables mHitTables;

   Map<U64, AlphaMask> mAlphaMasks;  ///< By texture and threshold.
   Vector<U64> mMasksToBake;
   GFXShaderRef mMaskShader;
   GFXShaderConstBufferRef mMaskConsts;
   GFXStateBlockRef mMaskState;
   bool mMaskShaderFailed = false;


   bool mBuiltThisFrame;
   U32 mLastBuiltFrame = 0;
   UpdatedSignal mUpdatedSignal;
   Point3F mTracedCamera;   ///< Camera of the view gathered this frame.
   U32 mFrame;
   U32 mBuildsThisFrame;
   Stats mStats;

   static RTSceneManager* smInstance;
   /// The frame counter when a captured video's game time last moved on (captureFrames).
   static U32 smCaptureFrameStart;
};

#endif // _RTSCENEMANAGER_H_
