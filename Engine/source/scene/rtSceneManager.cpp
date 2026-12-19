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

#include "platform/platform.h"
#include "scene/rtSceneManager.h"
#include "platform/threads/parallelFor.h"
#include "terrain/terrMaterial.h"

#include <chrono>
#include "ts/tsDualQuat.h"

#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneContainer.h"
#include "ts/tsShapeInstance.h"
#include "ts/tsMesh.h"
#include "ts/tsComputeSkin.h"
#include "T3D/tsStatic.h"
#include "T3D/shapeBase.h"
#include "T3D/player.h"
#include "T3D/groundPlane.h"
#include "terrain/terrData.h"
#include "environment/decalRoad.h"
#include "T3D/decal/decalManager.h"
#include "T3D/decal/decalData.h"
#include "environment/waterObject.h"
#include "T3D/convexShape.h"
#include "environment/meshRoad.h"
#include "T3D/fx/groundCover.h"
#include "T3D/hairStrands.h"
#include "T3D/fx/precipitation.h"
#include "scene/rtPathTrace.h"
#include "gfx/video/videoCapture.h"
#include "environment/weatherState.h"
#include "materials/materialManager.h"
#include "forest/forest.h"
#include "forest/forestDataFile.h"
#include "forest/ts/tsForestItemData.h"
#include "forest/forestWindMgr.h"
#include "forest/forestWindAccumulator.h"
#include "terrain/terrFile.h"
#include "ts/tsMaterialList.h"
#include "materials/matInstance.h"
#include "materials/processedMaterial.h"
#include "materials/materialDefinition.h"
#include "materials/materialFeatureTypes.h"
#include "gfx/gfxShader.h"
#include "materials/shaderData.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/module.h"

bool RTSceneManager::smEnabled = false;
F32 RTSceneManager::smRadius = 500.0f;
S32 RTSceneManager::smLodDrop = 0;
S32 RTSceneManager::smBuildBudget = 32;
S32 RTSceneManager::smPathTraceBuildBudget = 512;
S32 RTSceneManager::smSkinRebuildInterval = 30;
S32 RTSceneManager::smTerrainStep = 1;
bool RTSceneManager::smTerrainSlopeCull = true;
bool RTSceneManager::smGpuSkinning = true;
bool RTSceneManager::smStaticScene = true;
F32 RTSceneManager::smStaticRecenter = 0.25f;
F32 RTSceneManager::smFarRadius = 2000.0f;
bool RTSceneManager::smGroundCover = true;
bool RTSceneManager::smGroundCoverUnseen = false;
bool RTSceneManager::smHairCurves = false;
S32 RTSceneManager::smHairRibbonStep = 1;
F32 RTSceneManager::smFarMinSize = 0.01f;
bool RTSceneManager::smPrecipitation = true;
S32 RTSceneManager::smPrecipMax = 4096;
F32 RTSceneManager::smPrecipWidth = 1.5f;
S32 RTSceneManager::smTerrainCell = 32;
F32 RTSceneManager::smTerrainLodDistance = 64.0f;
S32 RTSceneManager::smAlphaMaskSize = 4096;
RTSceneManager* RTSceneManager::smInstance = NULL;

U32 RTSceneManager::terrainCellSize()
{
   U32 cell = 8;
   while (cell < 128 && cell < (U32)smTerrainCell)
      cell <<= 1;
   return cell;
}

MODULE_BEGIN( RTSceneManager )

   MODULE_INIT
   {
      Con::addVariable( "$pref::Video::RT::enable", TypeBool, &RTSceneManager::smEnabled,
         "Ray tracing master switch (only where isRayTracingSupported() is true: Vulkan, D3D12 or Metal on hardware with ray tracing).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::radius", TypeF32, &RTSceneManager::smRadius,
         "Objects within this distance of the camera are in the ray tracing scene.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::lodDrop", TypeS32, &RTSceneManager::smLodDrop,
         "Shape detail levels below the highest that ray tracing uses.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::buildBudget", TypeS32, &RTSceneManager::smBuildBudget,
         "Bottom-level acceleration structures built per frame at most.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::pathTraceBuildBudget", TypeS32, &RTSceneManager::smPathTraceBuildBudget,
         "buildBudget while path tracing (if more): its frames are long, and its average starts over each "
         "frame until the scene is built, so a thousand terrain cells at 32 a frame would take it half a minute.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::skinRebuildInterval", TypeS32, &RTSceneManager::smSkinRebuildInterval,
         "Refits of a skinned mesh's acceleration structure between full rebuilds; refits get slower "
         "to trace as the pose strays from the one built.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::gpuSkinning", TypeBool, &RTSceneManager::smGpuSkinning,
         "Skin the ray traced copies of skinned meshes with a compute shader (SkinComputeShader) that writes the "
         "positions their acceleration structures are built from, instead of on the CPU.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::staticScene", TypeBool, &RTSceneManager::smStaticScene,
         "Keep still objects (forest items, TSStatics without animation, skin or morphs) in a TLAS of their own, "
         "rebuilt only when the camera has moved staticRecenter radii or one of them changes; everything else "
         "goes in a TLAS rebuilt every frame. Off, every object is gathered and built every frame.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::staticRecenter", TypeF32, &RTSceneManager::smStaticRecenter,
         "How far the camera moves, in radii, before the static TLAS is gathered again around it. It holds "
         "objects within the radius plus this much, so the radius stays covered in between.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::groundCover", TypeBool, &RTSceneManager::smGroundCover,
         "Trace GroundCover billboards (grass): each as two crossed quads, built per cell as the cells fill.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::groundCoverUnseen", TypeBool, &RTSceneManager::smGroundCoverUnseen,
         "Fill and trace GroundCover cells out of view too (behind the camera), for their shadows, reflections "
         "and bounced light, at some cost to every ray near the ground (about 1.5 ms of local light shadows "
         "on Pacific). The path tracer does this whatever this says. Default off.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::hairCurves", TypeBool, &RTSceneManager::smHairCurves,
         "Trace HairStrands as the device's own curves (linear swept spheres, Vulkan on NVIDIA RTX) where it "
         "has them. Off (the default), hair is traced as two crossed triangle ribbons a segment on every "
         "device; both shade alike.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::hairRibbonStep", TypeS32, &RTSceneManager::smHairRibbonStep,
         "Hair as triangle ribbons: one traced segment for this many of each strand's (1-8; its ends kept). "
         "Memory and build time go down about as many times over; the strands bend in coarser steps. Curves "
         "and the raster's lines keep every segment. Default 1.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::precipitation", TypeBool, &RTSceneManager::smPrecipitation,
         "Trace Precipitation's gpuDrops rain and snow near the camera (its 26 m box), so reflections, shadows "
         "and the path tracer see them: each drop two crossed quads (a flake's second lies flat), passing rays "
         "by its opacity. Default on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::precipMax", TypeS32, &RTSceneManager::smPrecipMax,
         "Falling drops traced at most (the raster draws up to 14000 near the camera); each one traced is "
         "the more opaque for those left out. Their structure is rebuilt every frame. Default 4096.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::precipWidth", TypeF32, &RTSceneManager::smPrecipWidth,
         "Scales the traced drops' widths over the raster's (a few millimetres), so fewer, thin streaks still "
         "show in reflections and shadows. Default 1.5.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::farRadius", TypeF32, &RTSceneManager::smFarRadius,
         "The far ring: still objects (TSStatics, forest items) out to this distance join the static TLAS at "
         "their lowest mesh detail, and terrain blocks out to it are traced, so reflections, GI and the path "
         "tracer see distant land past the radius. 0 (or no more than the radius) for none.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::farMinSize", TypeF32, &RTSceneManager::smFarMinSize,
         "Far ring objects whose bounding radius over their distance is less than this are left out (0.01 is "
         "a 10 m tree 1 km away).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::terrainSlopeCull", TypeBool, &RTSceneManager::smTerrainSlopeCull,
         "Sort terrain triangles by slope so shadow and AO rays skip those they climb away from.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::terrainCell", TypeS32, &RTSceneManager::smTerrainCell,
         "Terrain squares per ray tracing cell side (a power of two, 8 to 128). Each cell is one structure, "
         "classed by its steepest slope for terrainSlopeCull; smaller cells cull more but add instances.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::terrainStep", TypeS32, &RTSceneManager::smTerrainStep,
         "Terrain squares per ray tracing triangle edge (1 is full resolution).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::terrainLodDistance", TypeF32, &RTSceneManager::smTerrainLodDistance,
         "Terrain cells at least this far from the camera are traced at half detail, and half again at "
         "each doubling of the distance (to an eighth). 0 traces all terrain at terrainStep.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::alphaMaskSize", TypeS32, &RTSceneManager::smAlphaMaskSize,
         "Ray queries test alpha-tested materials against a bit mask of the diffuse texture's cut-out, this "
         "many texels across at most (a power of two; smaller textures keep their size), instead of sampling "
         "the texture. 0 samples the texture. A mask coarser than its texture steps the cut-out's edges and "
         "ends thin leaves short; a cell passes where any texel in it does.\n"
         "@ingroup Rendering" );

      Con::addVariable( "$pref::Video::RT::captureFrames", TypeS32, &RTSceneManager::smCaptureFrames,
         "While a video is captured (startVideoCapture) with RT lighting on and the path traced view off: "
         "each frame holds, game time standing still, for this many rendered frames before it's captured. "
         "RT's lighting history and GI probes blend over frames, so at a movie's few frames a second they "
         "trail what moved (light held under the first person weapon as it bobs, a roof's shade arriving "
         "late) for several times as long as in play; held, they settle on each frame as they do at the "
         "frame rates of play. 1 or less: frames are captured as they come.\n"
         "@ingroup Rendering" );

      // Listens from the start; it does nothing until RT is switched on.
      RTSceneManager::get();
      VideoCapture::getFrameReadySignal().notify(&RTSceneManager::_onCaptureReady);
      VideoCapture::getFrameAdvanceSignal().notify(&RTSceneManager::_onCaptureAdvance);
   }

   MODULE_SHUTDOWN
   {
      VideoCapture::getFrameReadySignal().remove(&RTSceneManager::_onCaptureReady);
      VideoCapture::getFrameAdvanceSignal().remove(&RTSceneManager::_onCaptureAdvance);
      RTSceneManager::shutdown();
   }

MODULE_END;

RTSceneManager* RTSceneManager::get()
{
   if (!smInstance)
      smInstance = new RTSceneManager();
   return smInstance;
}

void RTSceneManager::shutdown()
{
   SAFE_DELETE(smInstance);
}

bool RTSceneManager::isActive()
{
   return smEnabled && GFX && GFX->getRayTracingCaps().accelerationStructures;
}

RTSceneManager::RTSceneManager()
   : mBuiltThisFrame(false),
     mTracedCamera(Point3F::Zero),
     mFrame(0),
     mBuildsThisFrame(0),
     mHitDataSupported(false),
     mMovingObjects(0),
     mViewModelCamera(true),
     mPrevViewModelCamera(true),
     mHasViewModel(false),
     mHadViewModel(false),
     mViewModelImage(true),
     mHasViewModelImage(false)
{
   SceneManager::getPreRenderSignal().notify(this, &RTSceneManager::_onPreRender);
   GFXDevice::getDeviceEventSignal().notify(this, &RTSceneManager::_onDeviceEvent);
   TSMesh::getDestroySignal().notify(this, &RTSceneManager::_onMeshDestroyed);
   TerrainBlock::smUpdateSignal.notify(this, &RTSceneManager::_onTerrainUpdate);
   MATMGR->getFlushSignal().notify(this, &RTSceneManager::_onMaterialFlush);
}

RTSceneManager::~RTSceneManager()
{
   SceneManager::getPreRenderSignal().remove(this, &RTSceneManager::_onPreRender);
   GFXDevice::getDeviceEventSignal().remove(this, &RTSceneManager::_onDeviceEvent);
   TSMesh::getDestroySignal().remove(this, &RTSceneManager::_onMeshDestroyed);
   TerrainBlock::smUpdateSignal.remove(this, &RTSceneManager::_onTerrainUpdate);
   if (MaterialManager* materials = MaterialManager::instanceOrNull())
      materials->getFlushSignal().remove(this, &RTSceneManager::_onMaterialFlush);
   clear();
}

void RTSceneManager::clear()
{
   if (GFX)
   {
      GFX->setAccelStructure(0, NULL);
      GFX->setAccelStructure(1, NULL);
   }
   mStatic = StaticScene();
   mStaticTop = NULL;
   mDynamicUntil.clear();
   mMaterialKeys.clear();
   mMeshes.clear();
   mTerrains.clear();
   mRoads.clear();
   mDecals = RoadEntry();
   mDecalsBuilt = U32_MAX;
   mDecalMaterials.clear();
   mBrushes.clear();
   mHair.clear();
   mCovers.clear();
   mSkins.clear();
   mPrecip = PrecipEntry();
   mGroundQuad = NULL;
   mTop = NULL;
   mInstances.clear();
   mInstanceObjects.clear();
   mGpuInstances.clear();
   mSlots.clear();
   mGpuMaterials.clear();
   mMaterialIndex.clear();
   mTextureMaterialIndex.clear();
   mHitTables = HitTables();
   mStats = Stats();
   mAlphaMasks.clear();
   mMasksToBake.clear();
   mMaskShader = NULL;
   mMaskConsts = NULL;
   mMaskState = NULL;
   mMaskShaderFailed = false;
}

bool RTSceneManager::_canBuild()
{
   S32 budget = smBuildBudget;
   if (RTPathTrace::smEnabled)
      budget = getMax(budget, smPathTraceBuildBudget);
   return mBuildsThisFrame < (U32)getMax(budget, 1);
}

bool RTSceneManager::isSettled() const
{
   if (!isActive() || mFrame - mLastBuiltFrame > 2)
      return true;
   return mStats.pendingBuilds == 0 && mMasksToBake.empty() && !(mStatic.valid && mStatic.incomplete);
}

DefineEngineFunction( isRTSceneSettled, bool, (), ,
   "True when ray tracing has the whole scene near the camera: nothing traced it these last frames, or "
   "no acceleration structure waits for the build budget and no alpha mask for baking. The loading screen "
   "waits for it, so what is near the camera doesn't pop in.\n"
   "@ingroup Rendering" )
{
   return RTSceneManager::get()->isSettled();
}

S32 RTSceneManager::smCaptureFrames = 8;
U32 RTSceneManager::smCaptureFrameStart = 0;

// Game time moved on to the next frame of a captured video: its hold counts from here.
void RTSceneManager::_onCaptureAdvance()
{
   if (smInstance)
      smCaptureFrameStart = smInstance->mFrame;
}

// A captured video's frame waits captureFrames rendered frames while RT lighting is on and the
// path traced view isn't (that holds its frames for its samples instead).
void RTSceneManager::_onCaptureReady(bool& ready)
{
   if (smCaptureFrames <= 1 || !smInstance || !isActive() || RTPathTrace::smEnabled)
      return;
   if (smInstance->mFrame - smCaptureFrameStart < (U32)smCaptureFrames)
      ready = false;
}

SimObjectId RTSceneManager::getInstanceObject(U32 customIndex) const
{
   return customIndex < (U32)mInstanceObjects.size() ? mInstanceObjects[customIndex] : 0;
}

bool RTSceneManager::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   switch (evt)
   {
   case GFXDevice::deStartOfFrame:
      mBuiltThisFrame = false;
      mBuildsThisFrame = 0;
      mFrame++;
      break;
   case GFXDevice::deDestroy:
      clear();
      break;
   default:
      break;
   }
   return true;
}

void RTSceneManager::_onMeshDestroyed(TSMesh* mesh)
{
   // The static TLAS keeps the structures and hit data it names until it's rebuilt.
   if (mStatic.valid && mMeshes.contains(mesh))
      mStatic.dirty = true;
   mMeshes.erase(mesh);
   for (Map<TSShapeInstance*, SkinMeshes>::Iterator it = mSkins.begin(); it != mSkins.end(); ++it)
      it->value.erase(mesh);
}

void RTSceneManager::_onTerrainUpdate(U32 flags, TerrainBlock* terrain, const Point2I& min, const Point2I& max)
{
   Map<SimObjectId, TerrainEntry>::Iterator it = mTerrains.find(terrain->getId());
   if (it == mTerrains.end())
      return;
   TerrainEntry& entry = it->value;
   if (flags & TerrainBlock::LayersUpdate)
      entry.layersDirty = true;
   if (!(flags & (TerrainBlock::HeightmapUpdate | TerrainBlock::EmptyUpdate)))
      return;
   if (entry.blockSize != terrain->getBlockSize())
   {
      mTerrains.erase(it);
      return;
   }
   // Squares touch the vertices on their far edges, so widen by one.
   const S32 x0 = mClamp(min.x - 1, 0, (S32)entry.blockSize - 1) / (S32)entry.cellSize;
   const S32 y0 = mClamp(min.y - 1, 0, (S32)entry.blockSize - 1) / (S32)entry.cellSize;
   const S32 x1 = mClamp(max.x + 1, 0, (S32)entry.blockSize - 1) / (S32)entry.cellSize;
   const S32 y1 = mClamp(max.y + 1, 0, (S32)entry.blockSize - 1) / (S32)entry.cellSize;
   for (S32 y = y0; y <= y1; y++)
      for (S32 x = x0; x <= x1; x++)
         entry.tiles[y * entry.tilesPerSide + x].dirty = true;
}

void RTSceneManager::_onPreRender(SceneManager* scene, const SceneRenderState* state)
{
   // Once a frame, for the first view rendered (the main camera, or the
   // first editor viewport): a top-level structure can only be rebuilt once
   // per frame while earlier work may still read it.
   if (mBuiltThisFrame || !state->isDiffusePass() || !isActive())
      return;
   // Only the client scene renders.
   mBuiltThisFrame = true;
   mLastBuiltFrame = mFrame;
   mTracedCamera = state->getCameraPosition();
   // The acceleration structure builds and hit table uploads.
   GFX->beginGpuTimer("RTScene");
   _update(scene, state);
   GFX->endGpuTimer();
   mUpdatedSignal.trigger();
}

bool RTSceneManager::isTracedView(const SceneRenderState* state) const
{
   if (!isActive() || !state->isDiffusePass())
      return false;
   // Before the gather, the first diffuse view is the one it will be for.
   return !mBuiltThisFrame || state->getCameraPosition() == mTracedCamera;
}

void RTSceneManager::_update(SceneManager* scene, const SceneRenderState* state)
{
   PROFILE_SCOPE(RTSceneManager_update);
   struct Timer
   {
      F32& out;
      std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
      ~Timer() { out = std::chrono::duration<F32, std::milli>(std::chrono::steady_clock::now() - start).count(); }
   } timer{ mStats.updateMs };

   mInstances.clear();
   mInstanceObjects.clear();
   mGpuInstances.clear();
   mSlots.clear();
   mGpuMaterials.clear();
   mMaterialIndex.clear();
   mTextureMaterialIndex.clear();
   mHitTables = HitTables();
   mObjectMotion.clear();
   mMovingBoxes.clear();
   mMovingObjects = 0;
   mMovingSelf = 0;
   mPosedSelf = 0;
   mMovingOthers = 0;
   mObjectTransforms.clear();
   mStats.instances = mStats.objects = mStats.pendingBuilds = mStats.skinUpdates = mStats.gpuSkins = 0;
   mStats.alphaTested = mStats.maskedMaterials = 0;
   mStats.precipDrops = 0;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   const bool hitData = caps.bufferDeviceAddress && caps.int64;
   if (hitData != mHitDataSupported)
   {
      // Structures built without hit data are of no use to hit shading.
      mMeshes.clear();
      mTerrains.clear();
   mRoads.clear();
   mDecals = RoadEntry();
   mDecalsBuilt = U32_MAX;
   mDecalMaterials.clear();
   mBrushes.clear();
   mHair.clear();
   mCovers.clear();
   mPrecip = PrecipEntry();
      mSkins.clear();
      mHitDataSupported = hitData;
   }

   const Point3F camera = state->getCameraPosition();
   const F32 radius = getMax(smRadius, 1.0f);
   Box3F box(camera - Point3F(radius, radius, radius), camera + Point3F(radius, radius, radius));
   mMaterialKeys.clear();

   // The static part: kept, or gathered again. Its tables come first.
   if (!smStaticScene)
   {
      if (mStatic.valid)
         mStatic = StaticScene();
      mDynamicUntil.clear();
   }
   else if (_staticNeedsRebuild(scene, camera, radius))
      _buildStatic(scene, camera, radius);
   else
      _restoreStatic();

   // The dynamic part: everything in the radius the static part doesn't hold.
   Vector<SceneObject*> found;
   scene->getContainer()->findObjectList(box, 0xFFFFFFFF, &found);
   // Terrain blocks out to the far radius (each traces all its cells, coarser with distance).
   if (smFarRadius > radius)
   {
      const F32 f = smFarRadius;
      Vector<SceneObject*> terrains;
      scene->getContainer()->findObjectList(Box3F(camera - Point3F(f, f, f), camera + Point3F(f, f, f)),
                                            TerrainObjectType, &terrains);
      for (U32 i = 0; i < terrains.size(); i++)
         if (!box.isOverlapped(terrains[i]->getWorldBox()))
            found.push_back(terrains[i]);
   }

   for (U32 i = 0; i < found.size(); i++)
   {
      SceneObject* obj = found[i];
      // The decal manager is the client's, though not a ghost.
      if (obj == gDecalManager && !obj->isHidden())
      {
         const U32 before = mInstances.size();
         const U32 objectIndex = mInstanceObjects.size();
         _addDecals(gDecalManager, camera, radius, objectIndex);
         if (mInstances.size() > before)
         {
            mInstanceObjects.push_back(obj->getId());
            mStats.objects++;
            _addObjectMotion(obj);
         }
         continue;
      }
      if (obj->isHidden() || !obj->isClientObject())
         continue;
      if (mStatic.valid && mStatic.memberIds.contains(obj->getId()))
      {
         // The static scene left out the trees the wind bends near it: here, bent as drawn.
         Forest* forest = mStatic.windRadius > 0.0f ? dynamic_cast<Forest*>(obj) : NULL;
         if (forest)
         {
            const U32 windBefore = mInstances.size();
            const U32 windIndex = mInstanceObjects.size();
            const F32 w = mStatic.windRadius;
            const Box3F ring(mStatic.center - Point3F(w, w, w), mStatic.center + Point3F(w, w, w));
            // The camera stays within the recentring distance of the centre: all of the ring in full.
            _addForest(forest, ring, camera, 2.0f * w, windIndex, 0.0f, ForestWindy);
            if (mInstances.size() > windBefore)
            {
               mInstanceObjects.push_back(obj->getId());
               mStats.objects++;
               _addObjectMotion(obj);
            }
         }
         continue;
      }
      const U32 before = mInstances.size();
      const U32 objectIndex = mInstanceObjects.size();
      mObjectGeometryBox = Box3F::Invalid;
      mObjectPosed = false;

      bool viewModel = false;
      if (TSStatic* ts = dynamic_cast<TSStatic*>(obj))
         _addShape(obj, ts->getShapeInstance(), objectIndex);
      else if (ShapeBase* sb = dynamic_cast<ShapeBase*>(obj))
         viewModel = _addShapeBase(sb, objectIndex);
      else if (TerrainBlock* terrain = dynamic_cast<TerrainBlock*>(obj))
         _addTerrain(terrain, camera, objectIndex);
      else if (dynamic_cast<GroundPlane*>(obj))
         _addGroundPlane(obj, camera, objectIndex);
      else if (Forest* forest = dynamic_cast<Forest*>(obj))
         _addForest(forest, box, camera, radius, objectIndex);
      else if (DecalRoad* road = dynamic_cast<DecalRoad*>(obj))
         _addDecalRoad(road, objectIndex);
      else if (ConvexShape* brush = dynamic_cast<ConvexShape*>(obj))
         _addConvexShape(brush, objectIndex);
      else if (MeshRoad* meshRoad = dynamic_cast<MeshRoad*>(obj))
         _addMeshRoad(meshRoad, objectIndex);
      else if (HairStrands* hair = dynamic_cast<HairStrands*>(obj))
         _addHair(hair, objectIndex);
      else if (GroundCover* cover = dynamic_cast<GroundCover*>(obj))
      {
         if (smGroundCover)
            _addGroundCover(cover, objectIndex);
      }
      else if (Precipitation* precip = dynamic_cast<Precipitation*>(obj))
      {
         if (smPrecipitation)
            _addPrecipitation(precip, camera, objectIndex);
         // The drops are in world space, and each frame's are new: no motion for the denoisers to follow
         // (the object itself moves with the camera).
         if (mInstances.size() > before)
         {
            mInstanceObjects.push_back(obj->getId());
            mStats.objects++;
            const MatrixF still(true);
            for (U32 m = 0; m < 12; m++)
               mObjectMotion.push_back(((const F32*)still)[m]);
         }
         continue;
      }

      if (mInstances.size() > before)
      {
         mInstanceObjects.push_back(obj->getId());
         mStats.objects++;
         _addObjectMotion(obj);
         // The first person images: the same object, moving with the view.
         if (viewModel)
         {
            mInstanceObjects.push_back(obj->getId());
            _addViewModelMotion(state->getCameraTransform());
         }
      }
   }
   mHadViewModel = mHasViewModel;
   mPrevViewModelCamera = mViewModelCamera;
   mHasViewModel = false;
   // Objects not seen this frame start again from no motion.
   mPrevObjectTransforms.clear();
   for (Map<SimObjectId, MatrixF>::Iterator it = mObjectTransforms.begin(); it != mObjectTransforms.end(); ++it)
      mPrevObjectTransforms.insert(it->key, it->value);

   // Shape instances gone for a while (deleted, or long out of range) let
   // go of their skins. Their keys are never dereferenced.
   mStats.skinnedBlas = 0;
   for (Map<TSShapeInstance*, SkinMeshes>::Iterator it = mSkins.begin(); it != mSkins.end();)
   {
      Map<TSShapeInstance*, SkinMeshes>::Iterator next = it;
      ++next;
      bool seen = false;
      for (SkinMeshes::Iterator m = it->value.begin(); m != it->value.end(); ++m)
      {
         seen = seen || mFrame - m->value.lastSeenFrame <= 300;
         mStats.skinnedBlas += m->value.blas.isValid();
      }
      if (!seen)
         mSkins.erase(it);
      it = next;
   }

   // Terrains gone for a while (deleted, or long out of range) let go.
   for (Map<SimObjectId, TerrainEntry>::Iterator it = mTerrains.begin(); it != mTerrains.end();)
   {
      Map<SimObjectId, TerrainEntry>::Iterator next = it;
      ++next;
      if (mFrame - it->value.lastSeenFrame > 300)
         mTerrains.erase(it);
      it = next;
   }
   // Ground cover cells not traced for a moment were refilled or let go.
   for (Map<const void*, CoverEntry>::Iterator it = mCovers.begin(); it != mCovers.end();)
   {
      Map<const void*, CoverEntry>::Iterator next = it;
      ++next;
      if (mFrame - it->value.lastSeenFrame > 30)
         mCovers.erase(it);
      it = next;
   }
   for (Map<SimObjectId, RoadEntry>::Iterator it = mRoads.begin(); it != mRoads.end();)
   {
      Map<SimObjectId, RoadEntry>::Iterator next = it;
      ++next;
      if (mFrame - it->value.lastSeenFrame > 300)
         mRoads.erase(it);
      it = next;
   }
   for (Map<SimObjectId, RoadEntry>::Iterator it = mBrushes.begin(); it != mBrushes.end();)
   {
      Map<SimObjectId, RoadEntry>::Iterator next = it;
      ++next;
      if (mFrame - it->value.lastSeenFrame > 300)
         mBrushes.erase(it);
      it = next;
   }
   for (Map<SimObjectId, RoadEntry>::Iterator it = mHair.begin(); it != mHair.end();)
   {
      Map<SimObjectId, RoadEntry>::Iterator next = it;
      ++next;
      if (mFrame - it->value.lastSeenFrame > 300)
         mHair.erase(it);
      it = next;
   }

   if (!mTop)
      mTop = GFX->createTopAccel();
   if (!mTop)
      return;
   GFX->buildTopAccel(mTop, mInstances.address(), mInstances.size());
   bindScene();
   _bakeAlphaMasks();
   _uploadHitTables();

   mStats.staticInstances = mStatic.valid ? mStatic.instances.size() : 0;
   mStats.staticObjects = mStatic.valid ? mStatic.objects.size() : 0;
   mStats.farInstances = mStatic.valid ? mStatic.farInstances : 0;
   mStats.instances = mStats.staticInstances + mInstances.size();
   mStats.objects += mStats.staticObjects;
   mStats.movingObjects = mMovingObjects;
   mStats.movingSelf = mMovingSelf;
   mStats.posedSelf = mPosedSelf;
   mStats.movingOthers = mMovingOthers;
   mStats.meshBlas = 0;
   mStats.triangles = 0;
   for (Map<TSMesh*, MeshEntry>::Iterator it = mMeshes.begin(); it != mMeshes.end(); ++it)
      if (it->value.blas)
      {
         mStats.meshBlas++;
         mStats.triangles += it->value.blas->getPrimitiveCount();
      }
   mStats.terrainBlas = 0;
   dMemset(mStats.terrainSlopeClass, 0, sizeof(mStats.terrainSlopeClass));
   dMemset(mStats.terrainLevelTiles, 0, sizeof(mStats.terrainLevelTiles));
   for (Map<SimObjectId, TerrainEntry>::Iterator it = mTerrains.begin(); it != mTerrains.end(); ++it)
      for (U32 t = 0; t < it->value.tiles.size(); t++)
         if (GFXAccelStructure* blas = it->value.tiles[t].blas)
         {
            const U8 cls = it->value.tiles[t].slopeMask;
            U32 c = 0;
            while (c < 3 && cls != (GFXAccelInstance::MaskTerrainSlope0 << c))
               c++;
            mStats.terrainBlas++;
            mStats.terrainSlopeClass[c] += blas->getPrimitiveCount();
            mStats.terrainLevelTiles[getMin((U32)it->value.tiles[t].builtLevel, 3u)]++;
            mStats.triangles += blas->getPrimitiveCount();
         }
}

void RTSceneManager::_addObjectMotion(SceneObject* obj)
{
   // World now to world last frame, so the denoisers can find where a point on a moving object was.
   MatrixF objToWorld = obj->getRenderTransform();
   objToWorld.scale(obj->getScale());
   MatrixF motion(true);
   bool moved = false, movedVisibly = false;
   Map<SimObjectId, MatrixF>::Iterator prev = mPrevObjectTransforms.find(obj->getId());
   // Compared directly: prev * inverse(now) of a still object far from the
   // origin is identity only to within rounding, which would count it as moving.
   if (prev != mPrevObjectTransforms.end() && dMemcmp((const F32*)prev->value, (const F32*)objToWorld, 12 * sizeof(F32)) != 0)
   {
      MatrixF worldToObj = objToWorld;
      worldToObj.fullInverse();
      motion = prev->value;
      motion.mul(worldToObj);
      moved = true;
      // Past a millimetre or a ten thousandth in rotation: settling physics
      // twitches below that every so often.
      const F32* a = prev->value;
      const F32* b = objToWorld;
      for (U32 i = 0; i < 12 && !movedVisibly; i++)
         movedVisibly = mFabs(a[i] - b[i]) > ((i & 3) == 3 ? 1e-3f : 1e-4f);
   }
   // Changed shape in place: moving, by no motion of its own.
   if (mObjectPosed && !moved)
      moved = movedVisibly = true;
   mObjectPosed = false;
   mObjectTransforms.insert(obj->getId(), objToWorld);
   const F32* m = motion;
   const U32 objectIndex = mObjectMotion.size() / 12;
   for (U32 i = 0; i < 12; i++)
      mObjectMotion.push_back(m[i]);

   // The denoisers look for the object under a pixel only inside the boxes of objects that moved.
   if (!moved)
      return;
   mMovingObjects++;
   ShapeBase* sb = dynamic_cast<ShapeBase*>(obj);
   if (sb && sb->isFirstPerson())
      mMovingSelf++;
   else if (movedVisibly)
      mMovingOthers++;
   if (mMovingObjects > MaxMovingBoxes)
      return;
   // From the transform the motion uses; the object's world box can lag it.
   // With the meshes' own bounds too: a shape's declared bounds needn't hold
   // its geometry (the Prototyping cube's sit half a unit above it).
   Box3F box = obj->getObjBox();
   objToWorld.mul(box);
   if (mObjectGeometryBox.isValidBox())
      box.intersect(mObjectGeometryBox);
   const Point3F pad(0.05f, 0.05f, 0.05f);
   box.minExtents -= pad;
   box.maxExtents += pad;
   const F32 index = (F32)objectIndex;
   const F32 entry[8] = { box.minExtents.x, box.minExtents.y, box.minExtents.z, index,
                          box.maxExtents.x, box.maxExtents.y, box.maxExtents.z, 0.0f };
   for (U32 i = 0; i < 8; i++)
      mMovingBoxes.push_back(entry[i]);
}

void RTSceneManager::_addViewModelMotion(const MatrixF& camToWorld)
{
   // A point on them was last frame where last frame's transform puts it,
   // prev * inverse(this). The transform is the first image's as drawn: the
   // camera's, with the image's bob and sway as the player walks and turns
   // (with the camera's alone, those left the history behind as streaks).
   const MatrixF now = mHasViewModelImage ? mViewModelImage : camToWorld;
   mHasViewModelImage = false;
   MatrixF motion(true);
   // Moved, or animated (the arms' skin and the weapon's nodes: walking,
   // turning, firing), so their history is renewed as they move either way.
   // Animating, only once their nodes have drifted two millimetres (a pixel
   // or two) from where they last counted as moved: the idle sway, within
   // about a millimetre and a quarter, would otherwise hold them to a short
   // history for good, their reflections never settling.
   const F32 PoseTolerance = 0.002f;
   F32 drift = 0.0f;
   bool posed = mViewModelNodes.size() != mViewModelRef.size();
   for (U32 i = 0; !posed && i < mViewModelNodes.size(); i++)
      drift = getMax(drift, (mViewModelNodes[i] - mViewModelRef[i]).len());
   posed = posed || drift > PoseTolerance;
   mStats.poseDrift = drift;
   const bool placed = dMemcmp((const F32*)mPrevViewModelCamera, (const F32*)now, 12 * sizeof(F32)) != 0;
   if (placed || posed)
      mViewModelRef = mViewModelNodes;
   mViewModelNodes.clear();
   const bool moved = mHadViewModel && (placed || posed);
   if (moved && placed)
   {
      MatrixF worldToNow = now;
      worldToNow.fullInverse();
      motion = mPrevViewModelCamera;
      motion.mul(worldToNow);
   }
   mViewModelCamera = now;
   mHasViewModel = true;
   const F32* m = motion;
   const U32 objectIndex = mObjectMotion.size() / 12;
   for (U32 i = 0; i < 12; i++)
      mObjectMotion.push_back(m[i]);
   if (!moved)
      return;
   mMovingObjects++;
   // Placed elsewhere, they move with the view; animating in place (the
   // arms' idle sway), the view holds still and keeps its history.
   if (placed)
      mMovingSelf++;
   else
      mPosedSelf++;
   if (mMovingObjects > MaxMovingBoxes)
      return;
   // The images stay within reach of the eye.
   const Point3F eye = camToWorld.getPosition();
   const F32 r = 2.0f;
   const F32 entry[8] = { eye.x - r, eye.y - r, eye.z - r, (F32)objectIndex,
                          eye.x + r, eye.y + r, eye.z + r, 0.0f };
   for (U32 i = 0; i < 8; i++)
      mMovingBoxes.push_back(entry[i]);
}

//-----------------------------------------------------------------------------
// The static TLAS
//-----------------------------------------------------------------------------

void RTSceneManager::bindScene() const
{
   GFX->setAccelStructure(0, mStatic.valid ? mStaticTop.getPointer() : NULL);
   GFX->setAccelStructure(1, mTop);
}

bool RTSceneManager::_isStaticCandidate(SceneObject* obj) const
{
   if (obj->isHidden() || !obj->isClientObject() || mDynamicUntil.contains(obj->getId()))
      return false;
   if (dynamic_cast<Forest*>(obj))
      return true;
   TSStatic* ts = dynamic_cast<TSStatic*>(obj);
   if (!ts)
      return false;
   TSShapeInstance* shape = ts->getShapeInstance();
   if (!shape || !shape->getShape())
      return false;
   // Skinned meshes' hit vertices are written every frame; morphs and animation move them.
   return !(ts->isAnimated() && ts->hasAnim()) && !shape->hasSkinMeshes() && !shape->getShape()->hasMorphs();
}

void RTSceneManager::_hashCandidates(SceneManager* scene, const Box3F& box, U32& outHash, U32& outCount) const
{
   Vector<SceneObject*> found;
   scene->getContainer()->findObjectList(box, 0xFFFFFFFF, &found);
   outHash = 0;
   outCount = 0;
   for (U32 i = 0; i < found.size(); i++)
      if (_isStaticCandidate(found[i]))
      {
         // Order-independent: the container lists objects in no fixed order.
         U32 h = found[i]->getId() * 0x9E3779B1u;
         h ^= h >> 15;
         outHash += h * 0x85EBCA77u;
         outCount++;
      }
}

RTSceneManager::StaticMember RTSceneManager::_makeMember(SimObject* owner, TSShapeInstance* shape) const
{
   StaticMember m;
   m.owner = owner;
   m.id = owner->getId();
   m.shape = shape;
   m.materials = shape ? shape->getMaterialList() : NULL;
   if (m.materials)
      for (U32 i = 0; i < m.materials->size(); i++)
         m.matInsts.push_back(m.materials->getMaterialInst(i));
   if (SceneObject* obj = dynamic_cast<SceneObject*>(owner))
   {
      m.transform = obj->getRenderTransform();
      m.transform.scale(obj->getScale());
   }
   if (TSStatic* ts = dynamic_cast<TSStatic*>(owner))
      m.animated = ts->isAnimated() && ts->hasAnim();
   if (Forest* forest = dynamic_cast<Forest*>(owner))
   {
      const Resource<ForestData>& data = forest->getData();
      m.forestData = data ? (const ForestData*)data : NULL;
      m.forestVersion = data ? data->getVersion() : 0;
   }
   return m;
}

bool RTSceneManager::_memberChanged(const StaticMember& member)
{
   SimObject* owner = member.owner;
   if (!owner)
      return true;
   TSShapeInstance* shape = NULL;
   if (SceneObject* obj = dynamic_cast<SceneObject*>(owner))
   {
      if (obj->isHidden())
         return true;
      MatrixF now = obj->getRenderTransform();
      now.scale(obj->getScale());
      if (dMemcmp((const F32*)now, (const F32*)member.transform, 12 * sizeof(F32)) != 0)
      {
         // Moving: dynamic until it has been still a while (a few seconds).
         mDynamicUntil.insert(member.id, mFrame + 180);
         return true;
      }
      if (Forest* forest = dynamic_cast<Forest*>(obj))
      {
         const Resource<ForestData>& data = forest->getData();
         return (data ? (const void*)(const ForestData*)data : NULL) != member.forestData ||
                (data && data->getVersion() != member.forestVersion);
      }
      TSStatic* ts = dynamic_cast<TSStatic*>(obj);
      if (!ts || (ts->isAnimated() && ts->hasAnim()) != member.animated)
         return true;
      shape = ts->getShapeInstance();
   }
   else if (TSForestItemData* itemData = dynamic_cast<TSForestItemData*>(owner))
      shape = itemData->getShapeInstance();
   if (shape != member.shape)
      return true;
   TSMaterialList* materials = shape ? shape->getMaterialList() : NULL;
   if (materials != member.materials || (materials && materials->size() != member.matInsts.size()))
      return true;
   for (U32 i = 0; materials && i < materials->size(); i++)
      if (materials->getMaterialInst(i) != member.matInsts[i])
         return true;
   return false;
}

bool RTSceneManager::_staticNeedsRebuild(SceneManager* scene, const Point3F& camera, F32 radius)
{
   bool rebuild = !mStatic.valid || mStatic.dirty || (mStatic.incomplete && _canBuild()) ||
                  radius != mStatic.radius || smLodDrop != mStatic.lodDrop ||
                  (smFarRadius > radius * (1.0f + getMax(smStaticRecenter, 0.0f)) ? smFarRadius : 0.0f) != mStatic.farRadius ||
                  smFarMinSize != mStatic.farMinSize ||
                  _windRadius(radius) != mStatic.windRadius ||
                  (camera - mStatic.center).len() > radius * getMax(smStaticRecenter, 0.0f);

   // Objects that moved go back in once they've been still long enough.
   for (Map<SimObjectId, U32>::Iterator it = mDynamicUntil.begin(); it != mDynamicUntil.end();)
   {
      Map<SimObjectId, U32>::Iterator next = it;
      ++next;
      if ((S32)(mFrame - it->value) >= 0)
      {
         SimObject* obj = Sim::findObject(it->key);
         mDynamicUntil.erase(it);
         rebuild = rebuild || obj != NULL;
      }
      it = next;
   }
   if (rebuild)
      return true;

   // Structures compacted since: the TLAS names storage that goes when this frame completes.
   for (U32 i = 0; i < mStatic.bottoms.size(); i++)
      if (mStatic.bottoms[i]->getVersion() != mStatic.bottomVersions[i])
         return true;

   for (U32 i = 0; i < mStatic.members.size(); i++)
      if (_memberChanged(mStatic.members[i]))
         return true;

   // Objects added in range (or removed).
   const F32 r = mStatic.outerRadius;
   U32 hash, count;
   _hashCandidates(scene, Box3F(mStatic.center - Point3F(r, r, r), mStatic.center + Point3F(r, r, r)), hash, count);
   return hash != mStatic.candidateHash || count != mStatic.candidateCount;
}

void RTSceneManager::_buildStatic(SceneManager* scene, const Point3F& camera, F32 radius)
{
   PROFILE_SCOPE(RTSceneManager_buildStatic);
   const auto started = std::chrono::steady_clock::now();
   const U32 pendingBefore = mStats.pendingBuilds;

   mStatic = StaticScene();
   mStatic.center = camera;
   mStatic.radius = radius;
   mStatic.lodDrop = smLodDrop;
   mStatic.gatherRadius = radius * (1.0f + getMax(smStaticRecenter, 0.0f));
   mStatic.farRadius = smFarRadius > mStatic.gatherRadius ? smFarRadius : 0.0f;
   mStatic.farMinSize = smFarMinSize;
   mStatic.outerRadius = getMax(mStatic.gatherRadius, mStatic.farRadius);
   mStatic.windRadius = _windRadius(radius);
   const F32 r = mStatic.gatherRadius;
   const F32 o = mStatic.outerRadius;
   const Box3F box(camera - Point3F(o, o, o), camera + Point3F(o, o, o));

   mGatheringStatic = true;
   Vector<SceneObject*> found;
   scene->getContainer()->findObjectList(box, 0xFFFFFFFF, &found);
   Map<SimObject*, bool> itemDatas;
   for (U32 i = 0; i < found.size(); i++)
   {
      SceneObject* obj = found[i];
      if (!_isStaticCandidate(obj))
         continue;
      const U32 objectIndex = mInstanceObjects.size();
      const U32 before = mInstances.size();
      mObjectGeometryBox = Box3F::Invalid;
      if (TSStatic* ts = dynamic_cast<TSStatic*>(obj))
      {
         // Past the full radius: the far ring, if big enough to see.
         const F32 dist = obj->getWorldBox().getDistanceToPoint(camera);
         const bool far = mStatic.farRadius > 0.0f && dist > r;
         if (far && obj->getWorldSphere().radius < smFarMinSize * dist)
            continue;
         const U32 farBefore = mInstances.size();
         _addShape(obj, ts->getShapeInstance(), objectIndex, far);
         if (far)
            mStatic.farInstances += mInstances.size() - farBefore;
         mStatic.members.push_back(_makeMember(obj, ts->getShapeInstance()));
      }
      else if (Forest* forest = dynamic_cast<Forest*>(obj))
      {
         _addForest(forest, box, camera, r, objectIndex, mStatic.farRadius, ForestStill);
         mStatic.members.push_back(_makeMember(obj, NULL));
         // The item datablocks' shapes and materials.
         Vector<ForestItemData*> datas;
         if (forest->getData())
            forest->getData()->getDatablocks(&datas);
         for (U32 d = 0; d < datas.size(); d++)
         {
            TSForestItemData* itemData = dynamic_cast<TSForestItemData*>(datas[d]);
            if (itemData && !itemDatas.contains(itemData))
            {
               itemDatas.insert(itemData, true);
               mStatic.members.push_back(_makeMember(itemData, itemData->getShapeInstance()));
            }
         }
      }
      mStatic.memberIds.insert(obj->getId(), true);
      if (mInstances.size() > before)
      {
         // Still: no motion, never a moving box.
         mInstanceObjects.push_back(obj->getId());
         const MatrixF identity(true);
         for (U32 k = 0; k < 12; k++)
            mObjectMotion.push_back(((const F32*)identity)[k]);
      }
   }
   mGatheringStatic = false;
   _hashCandidates(scene, box, mStatic.candidateHash, mStatic.candidateCount);

   mStatic.incomplete = mStats.pendingBuilds > pendingBefore;
   mStatic.instances = mInstances;
   mStatic.gpuInstances = mGpuInstances;
   mStatic.slots = mSlots;
   mStatic.materials = mMaterialKeys;
   mStatic.objects = mInstanceObjects;
   Map<GFXAccelStructure*, bool> seen;
   for (U32 i = 0; i < mInstances.size(); i++)
      if (mInstances[i].bottom && !seen.contains(mInstances[i].bottom))
      {
         seen.insert(mInstances[i].bottom, true);
         mStatic.bottoms.push_back(mInstances[i].bottom);
         mStatic.bottomVersions.push_back(mInstances[i].bottom->getVersion());
      }
   for (U32 i = 0; i < mMaterialKeys.size(); i++)
      if (mMaterialKeys[i].texture)
         mStatic.textures.push_back(GFXTexHandle(mMaterialKeys[i].texture));

   if (!mStaticTop)
      mStaticTop = GFX->createTopAccel();
   if (mStaticTop)
      GFX->buildTopAccel(mStaticTop, mStatic.instances.address(), mStatic.instances.size());
   mStatic.valid = mStaticTop != NULL;
   mInstances.clear();
   mStats.staticRebuilds++;
   mStats.staticBuildMs = std::chrono::duration<F32, std::milli>(std::chrono::steady_clock::now() - started).count();
}

void RTSceneManager::_restoreStatic()
{
   PROFILE_SCOPE(RTSceneManager_restoreStatic);
   mGpuInstances = mStatic.gpuInstances;
   mSlots = mStatic.slots;
   mInstanceObjects = mStatic.objects;
   const MatrixF identity(true);
   mObjectMotion.setSize(mStatic.objects.size() * 12);
   for (U32 o = 0; o < mStatic.objects.size(); o++)
      dMemcpy(mObjectMotion.address() + o * 12, (const F32*)identity, 12 * sizeof(F32));
   // The materials again, in the same order (so the same indices): live edits show, and alpha masks stay in
   // use. Every material instance here is checked each frame through its member.
   for (U32 i = 0; i < mStatic.materials.size(); i++)
   {
      const MaterialKey& key = mStatic.materials[i];
      const U32 index = key.material ? _addMaterial(key.material) : _addTextureMaterial(key.texture);
      AssertFatal(index == i, "RTSceneManager::_restoreStatic - material order changed");
      (void)index;
   }
}

//-----------------------------------------------------------------------------
// Shapes
//-----------------------------------------------------------------------------

void RTSceneManager::_addShape(SceneObject* obj, TSShapeInstance* shape, U32 objectIndex, bool far)
{
   if (!shape || !shape->getShape())
      return;
   MatrixF objToWorld = obj->getRenderTransform();
   objToWorld.scale(obj->getScale());
   _addShapeInstance(objToWorld, shape, _addShapeMaterials(shape), objectIndex, far);
}

U32 RTSceneManager::packCoat(F32 wet, F32 snow)
{
   const U32 w = 1u + (U32)mClampF(wet * 30.0f + 0.5f, 0.0f, 30.0f);
   const U32 s = (U32)mClampF(snow * 31.0f + 0.5f, 0.0f, 31.0f);
   return (w | (s << 5)) << CoatShift;
}

bool RTSceneManager::_addShapeBase(ShapeBase* sb, U32 objectIndex)
{
   if (!sb->getShapeInstance() || !sb->getShapeInstance()->getShape())
      return false;
   // The weather on it (and its images), as the raster draws it
   const Point4F coat = sb->getWeatherCoat();
   mShapeCoat = coat.w > 0.0f ? packCoat(coat.x, coat.y) : 0;
   const bool viewModel = _addShapeBaseParts(sb, objectIndex);
   mShapeCoat = 0;
   return viewModel;
}

bool RTSceneManager::_addShapeBaseParts(ShapeBase* sb, U32 objectIndex)
{
   // The shape being looked out of: drawn in first person only if its
   // datablock says so, its shadow kept if it says that. Shadow only: the
   // path tracer's view and bounce rays leave such instances out.
   bool self = true;
   U8 selfMask = 0;
   if (sb->isFirstPerson())
   {
      const PlayerData* data = dynamic_cast<const PlayerData*>(sb->getDataBlock());
      if (data && !data->renderFirstPerson)
      {
         self = data->firstPersonShadows;
         selfMask = GFXAccelInstance::MaskShadow;
      }
   }
   if (self)
   {
      mShapeMask = selfMask;
      _addShape(sb, sb->getShapeInstance(), objectIndex);
      mShapeMask = 0;
   }
   // Mounted images (weapons): where they are drawn, first person ones at
   // the eye. Those move with the view, under their own motion (the next
   // index); one per frame, the view's own shape.
   const bool viewModel = sb->isFirstPerson() && !mHasViewModel;
   // With the body there for its shadow only, the shadow holds the images
   // as the body does (their standard shapes, shadow only), and the ones at
   // the eye cast none: seen and reflected only.
   const bool shadowBody = self && selfMask == GFXAccelInstance::MaskShadow;
   bool added = false;
   if (shadowBody)
      for (U32 i = 0; i < ShapeBase::MaxMountedImages; i++)
      {
         MatrixF mat;
         TSShapeInstance* shape = NULL;
         if (!sb->getRTShadowImage(i, &mat, shape))
            continue;
         mShapeMask = GFXAccelInstance::MaskShadow;
         _addShapeInstance(mat, shape, _addShapeMaterials(shape), objectIndex);
         mShapeMask = 0;
      }
   for (U32 i = 0; i < ShapeBase::MaxMountedImages; i++)
   {
      MatrixF mat;
      TSShapeInstance* shapes[2] = { NULL, NULL };
      if (!sb->getRTMountedImage(i, &mat, shapes[0], shapes[1]))
         continue;
      for (U32 s = 0; s < 2; s++)
         if (shapes[s] && shapes[s]->getShape())
         {
            mShapeMask = shadowBody ? GFXAccelInstance::MaskReflection : 0;
            if (viewModel && !mHasViewModelImage)
            {
               mViewModelImage = mat;
               mHasViewModelImage = true;
            }
            if (viewModel)
               for (U32 n = 0; n < shapes[s]->mNodeTransforms.size(); n++)
                  mViewModelNodes.push_back(shapes[s]->mNodeTransforms[n].getPosition());
            _addShapeInstance(mat, shapes[s], _addShapeMaterials(shapes[s]), viewModel ? objectIndex + 1 : objectIndex);
            mShapeMask = 0;
            added = true;
         }
   }
   return viewModel && added;
}

U32 RTSceneManager::_addShapeMaterials(TSShapeInstance* shape)
{
   // The shape's material slots, as its primitives number them.
   const U32 materialBase = mSlots.size();
   TSMaterialList* materials = shape ? shape->getMaterialList() : NULL;
   if (_wantsHitData() && materials)
      for (U32 m = 0; m < materials->size(); m++)
         mSlots.push_back(_addMaterial(materials->getMaterialInst(m)));
   return materialBase;
}

F32 RTSceneManager::_windRadius(F32 radius) const
{
   return ForestWindMgr::smWindEffectRadius > 0.0f
             ? ForestWindMgr::smWindEffectRadius + radius * getMax(smStaticRecenter, 0.0f)
             : 0.0f;
}

// The tilt that bends forest item's shape as the raster's wind does (the
// trunk bending of windDeformation and wind.hlsl): its top, at height in
// the shape's space, moved by the wind at that height and brought back to
// its length. Pacific's trunks bend a few percent of their height, where the
// bend is near straight, so one rotation about the base follows every
// height. The branch and leaf flutter it doesn't follow.
static bool forestWindTilt(const ForestItem& item, const TSForestItemData* itemData, const Point3F& camera,
                           F32 height, MatrixF& tilt)
{
   if (!WINDMGR || height <= 0.0f)
      return false;
   const F32 bendScale = itemData->mTrunkBendScale * itemData->mWindScale;
   if (bendScale == 0.0f)
      return false;
   ForestWindAccumulator* wind = WINDMGR->getLocalWind(item.getKey());
   if (!wind)
      return false;
   // As WindDeformationConstHandles::setConsts gives the shader its wind.
   const F32 fade = mClampF(1.0f - (camera - wind->getPosition()).len() / ForestWindMgr::smWindEffectRadius, 0.0f, 1.0f);
   VectorF dir = wind->getDirection() * (fade / item.getScale());
   MatrixF invXfm(item.getTransform());
   invXfm.inverse();
   invXfm.mulV(dir);
   F32 bend = 1.0f + height * bendScale;
   bend *= bend;
   bend = bend * bend - bend;
   const Point2F offset(dir.x * bend, dir.y * bend);
   if (offset.lenSquared() < 1e-10f)
      return false;
   Point3F top(offset.x, offset.y, height);
   top.normalize();
   Point3F axis = mCross(Point3F(0, 0, 1), top);
   const F32 s = axis.len();
   if (s < 1e-6f)
      return false;
   axis /= s;
   // AngAxisF turns the other way to the right-hand rule: by minus the angle
   // here, z goes to the top. Turned the other way the trees leant upwind,
   // away from the raster's, which then showed beside them.
   AngAxisF(axis, -mAtan2(s, top.z)).setMatrix(&tilt);
   return true;
}

void RTSceneManager::_addForest(Forest* forest, const Box3F& box, const Point3F& camera, F32 radius,
                                U32 objectIndex, F32 farRadius, ForestWind which)
{
   const Resource<ForestData>& data = forest->getData();
   if (!data)
      return;
   Vector<ForestItem> items;
   data->getItems(box, &items);
   if (items.empty())
      return;

   // Items sharing a datablock share its shape and material slots.
   Map<ForestItemData*, U32> shapeSlots;
   const F32 radiusSq = radius * radius;
   for (U32 i = 0; i < items.size(); i++)
   {
      const ForestItem& item = items[i];
      TSForestItemData* itemData = dynamic_cast<TSForestItemData*>(item.getData());
      if (!itemData)
         continue;
      // The trees the wind bends near the static scene's centre are each frame's.
      if (which != ForestAll)
      {
         const F32 w = mStatic.windRadius;
         const bool windy = w > 0.0f && itemData->mTrunkBendScale * itemData->mWindScale != 0.0f &&
                            (item.getPosition() - mStatic.center).lenSquared() <= w * w;
         if (windy != (which == ForestWindy))
            continue;
      }
      const F32 distSq = (item.getPosition() - camera).lenSquared();
      if (distSq > radiusSq && (farRadius <= radius || distSq > farRadius * farRadius))
         continue;
      TSShapeInstance* shape = itemData->getShapeInstance();
      if (!shape || !shape->getShape())
         continue;
      // The far ring: only what's big enough to see, at its lowest detail.
      const bool far = distSq > radiusSq;
      if (far && shape->getShape()->mRadius * item.getScale() < smFarMinSize * mSqrt(distSq))
         continue;
      Map<ForestItemData*, U32>::Iterator it = shapeSlots.find(itemData);
      if (it == shapeSlots.end())
         it = shapeSlots.insert(itemData, _addShapeMaterials(shape));

      // As TSForestItemData::render places it, bent by the wind as it draws.
      MatrixF objToWorld = item.getTransform();
      objToWorld.scale(item.getScale());
      MatrixF tilt;
      if (which != ForestStill && forestWindTilt(item, itemData, camera, shape->getShape()->mBounds.maxExtents.z, tilt))
         objToWorld.mul(tilt);
      const U32 before = mInstances.size();
      _addShapeInstance(objToWorld, shape, it->value, objectIndex, far);
      if (far && mGatheringStatic)
         mStatic.farInstances += mInstances.size() - before;
   }
}

void RTSceneManager::_extendObjectGeometryBox(const MatrixF& meshToWorld, TSMesh* mesh)
{
   Box3F bounds = mesh->getBounds();
   if (!bounds.isValidBox())
      return;
   meshToWorld.mul(bounds);
   if (mObjectGeometryBox.isValidBox())
      mObjectGeometryBox.intersect(bounds);
   else
      mObjectGeometryBox = bounds;
}

void RTSceneManager::_addShapeInstance(const MatrixF& objToWorld, TSShapeInstance* shape, U32 materialBase,
                                       U32 objectIndex, bool far)
{
   const TSShape* tsShape = shape->getShape();
   TSMaterialList* materials = shape->getMaterialList();

   // Double-sided materials are hit from either side, as the rasteriser draws them.
   bool doubleSided = false;
   for (U32 m = 0; materials && m < materials->size() && !doubleSided; m++)
   {
      BaseMatInstance* matInst = materials->getMaterialInst(m);
      Material* mat = matInst ? dynamic_cast<Material*>(matInst->getMaterial()) : NULL;
      doubleSided = mat && mat->isDoubleSided();
   }

   // The highest visible detail level, less the LOD drop.
   S32 dl = -1;
   S32 visibleCount = 0;
   for (S32 i = 0; i < tsShape->details.size(); i++)
      if (tsShape->details[i].size >= 0 && tsShape->details[i].subShapeNum >= 0)
         visibleCount = i + 1;
      else
         break;
   if (visibleCount == 0)
      return;
   // The far ring takes the lowest mesh detail (billboard details aren't counted).
   dl = far ? visibleCount - 1 : mClamp(smLodDrop, 0, visibleCount - 1);

   // This frame's pose: shapes animate as they're drawn, which is after this; animating here (dirty parts
   // only) saves the drawing the work, and keeps skinned and animated meshes from trailing by a frame.
   shape->animate(dl);

   const TSShape::Detail& detail = tsShape->details[dl];
   const S32 ss = detail.subShapeNum;
   const S32 od = detail.objectDetailNum;
   const S32 start = tsShape->subShapeFirstObject[ss];
   const S32 end = start + tsShape->subShapeNumObjects[ss];

   for (S32 i = start; i < end; i++)
   {
      const TSShapeInstance::MeshObjectInstance& meshObj = shape->mMeshObjects[i];
      if (od >= meshObj.object->numMeshes || meshObj.forceHidden || meshObj.visible <= 0.01f)
         continue;
      TSMesh* mesh = meshObj.getMesh(od);
      if (!mesh || mesh->getFlags(TSMesh::Billboard | TSMesh::BillboardZAxis))
         continue;

      if (mesh->getMeshType() == TSMesh::SkinMeshType)
      {
         SkinEntry* skin = meshObj.mTransforms ? _getSkinBlas(shape, mesh, *meshObj.mTransforms, materials) : NULL;
         if (!skin)
            continue;
         GFXAccelInstance inst;
         inst.transform.mul(objToWorld, meshObj.getTransform());
         _extendObjectGeometryBox(inst.transform, mesh);
         inst.bottom = skin->blas;
         inst.customIndex = objectIndex;
         inst.cullDisable = doubleSided;
         inst.mask = (skin->alphaTest ? GFXAccelInstance::MaskAlphaTest : GFXAccelInstance::MaskOpaque) |
                     GFXAccelInstance::MaskShadow | GFXAccelInstance::MaskReflection;
         if (mShapeMask)
            inst.mask = mShapeMask;
         _pushInstance(inst, &skin->hit, materialBase, KindMesh, Point2F(0.0f, 0.0f), skin->vertexAddress);
         continue;
      }
      if (mesh->getMeshType() != TSMesh::StandardMeshType)
         continue;

      MeshEntry* entry = _getMeshBlas(mesh, meshObj.frame, materials);
      if (!entry)
         continue;

      GFXAccelInstance inst;
      inst.transform.mul(objToWorld, meshObj.getTransform());
      _extendObjectGeometryBox(inst.transform, mesh);
      inst.bottom = entry->blas;
      inst.customIndex = objectIndex;
      inst.cullDisable = doubleSided;
      inst.mask = (entry->alphaTest ? GFXAccelInstance::MaskAlphaTest : GFXAccelInstance::MaskOpaque) |
                  GFXAccelInstance::MaskShadow | GFXAccelInstance::MaskReflection;
      if (mShapeMask)
         inst.mask = mShapeMask;
      _pushInstance(inst, &entry->hit, materialBase, KindMesh);
   }
}

static bool isAlphaTested(TSMaterialList* materials, U32 slot)
{
   if (!materials || slot >= materials->size())
      return false;
   BaseMatInstance* inst = materials->getMaterialInst(slot);
   Material* mat = inst ? dynamic_cast<Material*>(inst->getMaterial()) : NULL;
   // Blended translucent ones too: each pass decides whether rays stop there.
   return mat && (mat->mAlphaTest || mat->isTranslucent());
}

/// A mesh's strips and lists as one triangle list over @a vertCount vertices,
/// read the way TSMesh::buildPolyList reads them, with each triangle's
/// material slot (when @a hitData). Triangles of alpha-tested materials come
/// first, @a alphaTris of them, so they can be a geometry of their own.
static void gatherTriangles(TSMesh* mesh, U32 vertCount, TSMaterialList* materials, bool hitData,
                            Vector<U32>& indices, Vector<U32>& triMaterials, U32& alphaTris)
{
   // The opaque materials' triangles, appended after the alpha-tested ones.
   static Vector<U32> opaqueIndices, opaqueMaterials;
   opaqueIndices.clear();
   opaqueMaterials.clear();
   const U32 firstIndex = indices.size();
   for (S32 p = 0; vertCount && p < mesh->mPrimitives.size(); p++)
   {
      const TSDrawPrimitive& draw = mesh->mPrimitives[p];
      if (!(draw.matIndex & TSDrawPrimitive::Indexed))
         continue;
      const U32 start = draw.start;
      if (start + draw.numElements > (U32)mesh->mIndices.size())
         continue;
      const U32* idx = mesh->mIndices.address() + start;
      // The shape's material slot, or none.
      const U32 material = (draw.matIndex & TSDrawPrimitive::NoMaterial) ? U32_MAX
                           : (draw.matIndex & TSDrawPrimitive::MaterialMask);
      const bool alpha = material != U32_MAX && isAlphaTested(materials, material);
      Vector<U32>& out = alpha ? indices : opaqueIndices;
      const U32 trisBefore = out.size() / 3;

      if ((draw.matIndex & TSDrawPrimitive::TypeMask) == TSDrawPrimitive::Triangles)
      {
         for (S32 j = 0; j + 2 < draw.numElements; j += 3)
            if (idx[j] < vertCount && idx[j + 1] < vertCount && idx[j + 2] < vertCount)
            {
               out.push_back(idx[j]);
               out.push_back(idx[j + 1]);
               out.push_back(idx[j + 2]);
            }
      }
      else if ((draw.matIndex & TSDrawPrimitive::TypeMask) == TSDrawPrimitive::Strip)
      {
         for (S32 j = 2; j < draw.numElements; j++)
         {
            const U32 a = idx[j - 2], b = idx[j - 1], c = idx[j];
            if (a == b || b == c || a == c || a >= vertCount || b >= vertCount || c >= vertCount)
               continue;
            // Every other triangle of a strip is wound the other way.
            out.push_back(a);
            out.push_back((j & 1) ? c : b);
            out.push_back((j & 1) ? b : c);
         }
      }
      if (hitData)
         for (U32 t = trisBefore; t < out.size() / 3; t++)
            (alpha ? triMaterials : opaqueMaterials).push_back(material);
   }
   alphaTris = (indices.size() - firstIndex) / 3;
   for (U32 i = 0; i < opaqueIndices.size(); i++)
      indices.push_back(opaqueIndices[i]);
   for (U32 i = 0; i < opaqueMaterials.size(); i++)
      triMaterials.push_back(opaqueMaterials[i]);
}

/// A mesh's geometries: its alpha-tested triangles (the first @a alphaTris)
/// non-opaque, the rest opaque, so rays meet only the former as candidates.
/// Returns how many there are; @a split is where the second's triangles
/// start in the hit data, 0 for one geometry.
static U32 meshGeometries(GFXAccelGeometryDesc geoms[2], const Point3F* positions, U32 vertexCount,
                          const Vector<U32>& indices, U32 alphaTris, bool alphaTest, U32& split)
{
   const U32 tris = indices.size() / 3;
   if (!alphaTest)
      alphaTris = 0;
   for (U32 g = 0; g < 2; g++)
   {
      geoms[g] = GFXAccelGeometryDesc();
      geoms[g].positions = positions;
      geoms[g].vertexCount = vertexCount;
   }
   split = 0;
   if (alphaTris == 0 || alphaTris == tris)
   {
      geoms[0].indices = indices.address();
      geoms[0].indexCount = indices.size();
      geoms[0].opaque = alphaTris == 0;
      return 1;
   }
   geoms[0].indices = indices.address();
   geoms[0].indexCount = alphaTris * 3;
   geoms[0].opaque = false;
   geoms[1].indices = indices.address() + alphaTris * 3;
   geoms[1].indexCount = (tris - alphaTris) * 3;
   geoms[1].opaque = true;
   split = alphaTris;
   return 2;
}



RTSceneManager::MeshEntry* RTSceneManager::_getMeshBlas(TSMesh* mesh, S32 frame, TSMaterialList* materials)
{
   Map<TSMesh*, MeshEntry>::Iterator it = mMeshes.find(mesh);
   if (it != mMeshes.end())
   {
      if (it->value.blas)
         return &it->value;
      if (it->value.failed)
         return NULL;
   }
   if (!_canBuild())
   {
      mStats.pendingBuilds++;
      return NULL;
   }

   // Positions of the frame, and its strips and lists as one triangle list,
   // read the way TSMesh::buildPolyList reads them.
   const S32 vertsPerFrame = mesh->vertsPerFrame;
   const S32 firstVert = vertsPerFrame * getMax(frame, 0);
   const bool hitData = _wantsHitData();
   Vector<Point3F> positions, normals;
   Vector<Point4F> tangents;
   Vector<Point2F> uvs;
   Vector<U32> indices, triMaterials;
   U32 alphaTris = 0;
   if (vertsPerFrame > 0)
   {
      positions.setSize(vertsPerFrame);
      if (hitData)
      {
         normals.setSize(vertsPerFrame);
         tangents.setSize(vertsPerFrame);
         uvs.setSize(vertsPerFrame);
      }
      if (mesh->mVertexData.isReady())
      {
         for (S32 v = 0; v < vertsPerFrame; v++)
         {
            const TSMesh::__TSMeshVertexBase& base = mesh->mVertexData.getBase(v + firstVert);
            positions[v] = base.vert();
            if (hitData)
            {
               normals[v] = base.normal();
               tangents[v] = base.tangent();
               uvs[v] = base.tvert();
            }
         }
      }
      else if (firstVert + vertsPerFrame <= (S32)mesh->mVerts.size())
      {
         for (S32 v = 0; v < vertsPerFrame; v++)
         {
            positions[v] = mesh->mVerts[v + firstVert];
            if (hitData)
            {
               normals[v] = v + firstVert < (S32)mesh->mNorms.size() ? mesh->mNorms[v + firstVert] : Point3F(0, 0, 1);
               tangents[v] = v + firstVert < (S32)mesh->mTangents.size() ? mesh->mTangents[v + firstVert]
                                                                         : Point4F(0, 0, 0, 0);
               uvs[v] = v < (S32)mesh->mTverts.size() ? mesh->mTverts[v] : Point2F(0, 0);
            }
         }
      }
      else
         positions.clear();
   }

   gatherTriangles(mesh, positions.size(), materials, hitData, indices, triMaterials, alphaTris);

   MeshEntry& entry = mMeshes[mesh];
   if (indices.empty())
   {
      entry.failed = true;
      return NULL;
   }

   // Without hit data the shaders can't read the material, so it stays opaque.
   entry.alphaTest = alphaTris > 0 && hitData;
   GFXAccelGeometryDesc geoms[2];
   U32 split = 0;
   const U32 geomCount = meshGeometries(geoms, positions.address(), positions.size(), indices, alphaTris,
                                        entry.alphaTest, split);
   entry.blas = GFX->createBottomAccel(geoms, geomCount);
   if (entry.blas && hitData)
   {
      entry.hit = _makeHitData(indices, triMaterials, normals, uvs, tangents);
      entry.hit.split = split;
      entry.hit.uvPerMetre = _uvPerMetre(positions, indices, uvs);
      if (!entry.hit.buffer)
         entry.blas = NULL;
   }
   entry.failed = entry.blas.isNull();
   mBuildsThisFrame++;
   return entry.failed ? NULL : &entry;
}

RTSceneManager::SkinEntry* RTSceneManager::_getSkinBlas(TSShapeInstance* shape, TSMesh* mesh,
                                                        const Vector<MatrixF>& transforms, TSMaterialList* materials)
{
   TSSkinMesh* skinMesh = static_cast<TSSkinMesh*>(mesh);
   const TSSkinMesh::BatchData& batch = skinMesh->batchData;
   if (!batch.initialized || batch.initialVerts.empty())
      return NULL;
   const U32 vertCount = batch.initialVerts.size();

   SkinEntry& entry = mSkins[shape][mesh];
   if (entry.failed)
      return NULL;
   entry.lastSeenFrame = mFrame;
   const bool hitData = _wantsHitData();

   // The bone transforms the renderer uses (TSSkinMesh::updateSkinBones).
   static Vector<MatrixF> bones;
   bones.setSize(batch.nodeIndex.size());
   for (U32 b = 0; b < bones.size(); b++)
   {
      const S32 node = batch.nodeIndex[b];
      if (node < 0 || node >= transforms.size())
         bones[b] = batch.initialTransforms[b];
      else
         bones[b].mul(transforms[node], batch.initialTransforms[b]);
   }
   const bool posed = entry.bones.size() == bones.size() &&
                      dMemcmp(entry.bones.address(), bones.address(), bones.size() * sizeof(MatrixF)) == 0;

   if (!entry.blas)
   {
      if (!_canBuild())
      {
         mStats.pendingBuilds++;
         return NULL;
      }
      gatherTriangles(mesh, vertCount, materials, hitData, entry.indices, mTempTriMaterials, entry.alphaTris);
      if (entry.indices.empty())
      {
         entry.failed = true;
         return NULL;
      }
      entry.positions.setSize(vertCount);
      entry.normals.setSize(vertCount);
      entry.restTangents.setSize(vertCount);
      entry.uvs.setSize(vertCount);
      for (U32 v = 0; v < vertCount; v++)
      {
         entry.positions[v] = batch.initialVerts[v];
         entry.normals[v] = batch.initialNorms[v];
         entry.restTangents[v] = mesh->mVertexData.isReady() && (S32)v < mesh->mVertexData.size()
                                ? mesh->mVertexData.getBase(v).tangent()
                                : (v < mesh->mTangents.size() ? mesh->mTangents[v] : Point4F(0, 0, 0, 0));
         entry.uvs[v] = mesh->mVertexData.isReady() && (S32)v < mesh->mVertexData.size()
                           ? mesh->mVertexData.getBase(v).tvert()
                           : (v < mesh->mTverts.size() ? mesh->mTverts[v] : Point2F(0, 0));
      }
      if (hitData)
      {
         entry.hit = _makeHitData(entry.indices, mTempTriMaterials, entry.normals, entry.uvs, entry.restTangents);
         entry.hit.uvPerMetre = _uvPerMetre(entry.positions, entry.indices, entry.uvs);
         mTempTriMaterials.clear();
         if (!entry.hit.buffer)
         {
            entry.failed = true;
            return NULL;
         }
      }
      entry.alphaTest = entry.alphaTris > 0 && hitData;
   }

   // Skin when the pose or the morphs moved, for the first build, or when the way of skinning changed.
   const bool gpu = smGpuSkinning && _initSkinShader();
   const bool skin = !posed || !entry.blas || entry.morphVersion != shape->getMorphVersion() || entry.gpu != gpu;
   // morph targets move the rest pose (the weights drawn, sequences' keys included)
   static Vector<Point3F> morphVerts, morphNorms;
   bool morphed = false;
   if (skin)
   {
      entry.morphVersion = shape->getMorphVersion();
      const Vector<F32>& morphWeights = shape->getMorphWeights();
      morphed = mesh->morphRestPose(morphWeights.address(), morphWeights.size(), batch.initialVerts,
                                    batch.initialNorms, morphVerts, morphNorms);
      entry.gpu = gpu && _gpuSkin(entry, skinMesh, bones, morphed ? &morphVerts : NULL, morphed ? &morphNorms : NULL);
      if (entry.gpu)
         entry.bones = bones;
   }
   if (skin && !entry.gpu)
   {
      PROFILE_SCOPE(RTSceneManager_skin);
      const Vector<Point3F>& restVerts = morphed ? morphVerts : batch.initialVerts;
      const Vector<Point3F>& restNorms = morphed ? morphNorms : batch.initialNorms;
      // The rest pose's tangents, skinned as the normals are.
      static Vector<Point3F> skinnedTangents;
      skinnedTangents.setSize(vertCount);
      entry.tangents.setSize(vertCount);
      for (U32 v = 0; v < vertCount; v++)
      {
         entry.positions[v].zero();
         entry.normals[v].zero();
         skinnedTangents[v].zero();
      }
      // dual quaternion skinning, as the renderer does it for this shape (TSShape::setDualQuatSkinning)
      static Vector<TSDualQuat> dualQuats;
      const bool dualQuat = mesh->usesDualQuatSkinning();
      if (dualQuat)
      {
         dualQuats.setSize(bones.size());
         for (U32 b = 0; b < bones.size(); b++)
            dualQuats[b].set(bones[b]);
      }
      // Each vertex writes only its own outputs.
      const TSSkinMesh::BatchData::BatchedVertex* ops = batch.vertexBatchOperations.address();
      parallelFor(0, S32(batch.vertexBatchOperations.size()) - 1, [&](S32 from, S32 to)
      {
         Point3F p, n, tan;
         for (S32 i = from; i <= to; i++)
         {
            const TSSkinMesh::BatchData::BatchedVertex& bv = ops[i];
            const U32 v = bv.vertexIndex;
            if (v >= vertCount)
               continue;
            if (dualQuat)
            {
               TSDualQuatBlend blend;
               for (S32 t = 0; t < bv.transformCount; t++)
               {
                  const TSSkinMesh::BatchData::TransformOp& op = bv.transform[t];
                  if (op.transformIndex >= 0 && op.transformIndex < dualQuats.size())
                     blend.add(dualQuats[op.transformIndex], op.weight);
               }
               if (!blend.finish())
                  continue;
               entry.positions[v] = blend.mulP(restVerts[v]);
               entry.normals[v] = blend.mulV(restNorms[v]);
               if (hitData)
                  skinnedTangents[v] = blend.mulV(entry.restTangents[v].asPoint3F());
               continue;
            }
            for (S32 t = 0; t < bv.transformCount; t++)
            {
               const TSSkinMesh::BatchData::TransformOp& op = bv.transform[t];
               if (op.transformIndex < 0 || op.transformIndex >= bones.size())
                  continue;
               bones[op.transformIndex].mulP(restVerts[v], &p);
               bones[op.transformIndex].mulV(restNorms[v], &n);
               entry.positions[v] += p * op.weight;
               entry.normals[v] += n * op.weight;
               if (hitData)
               {
                  bones[op.transformIndex].mulV(entry.restTangents[v].asPoint3F(), &tan);
                  skinnedTangents[v] += tan * op.weight;
               }
            }
         }
      }, 256);
      for (U32 v = 0; v < vertCount; v++)
      {
         entry.normals[v].normalizeSafe();
         if (hitData)
         {
            skinnedTangents[v].normalizeSafe();
            entry.tangents[v].set(skinnedTangents[v].x, skinnedTangents[v].y, skinnedTangents[v].z,
                                  entry.restTangents[v].w);
         }
      }
      entry.bones = bones;
   }

   GFXAccelGeometryDesc geoms[2];
   U32 split = 0;
   const U32 geomCount = meshGeometries(geoms, entry.positions.address(), vertCount, entry.indices, entry.alphaTris,
                                        entry.alphaTest, split);
   entry.hit.split = split;
   // skinned on the GPU: the structure is built from the positions the compute shader wrote
   for (U32 g = 0; entry.gpu && g < geomCount; g++)
   {
      geoms[g].positions = NULL;
      geoms[g].positionAddress = entry.gpuOutput->getAddress();
      geoms[g].positionStride = sizeof(Point3F);
   }
   if (!entry.blas)
   {
      entry.blas = GFX->createBottomAccel(geoms, geomCount, false, true);
      mBuildsThisFrame++;
      if (!entry.blas)
      {
         entry.failed = true;
         return NULL;
      }
      entry.refits = 0;
   }
   else if (skin)
   {
      const bool rebuild = ++entry.refits >= (U32)getMax(smSkinRebuildInterval, 1);
      if (rebuild)
         entry.refits = 0;
      GFX->updateBottomAccel(entry.blas, geoms, geomCount, rebuild);
      mStats.skinUpdates++;
   }

   // This frame's vertex attributes for hit shading, once per frame (the compute shader wrote them beside
   // the positions).
   if (hitData && entry.gpu)
      entry.vertexAddress = entry.gpuOutput->getAddress() + entry.gpuAttrOffset;
   else if (hitData && entry.vertexFrame != mFrame)
   {
      entry.vertexFrame = mFrame;
      static Vector<U8> attrs;
      attrs.setSize(vertCount * VertexStride);
      for (U32 v = 0; v < vertCount; v++)
         packHitVertex(attrs.address() + v * VertexStride, entry.normals[v], entry.uvs[v], entry.tangents[v]);
      entry.vertexAddress = GFX->allocFrameStorage(attrs.address(), attrs.size());
   }
   return &entry;
}

bool RTSceneManager::_initSkinShader()
{
   return TSComputeSkin::initShader();
}

bool RTSceneManager::_gpuSkin(SkinEntry& entry, TSSkinMesh* mesh, const Vector<MatrixF>& bones,
                              const Vector<Point3F>* restVerts, const Vector<Point3F>* restNorms)
{
   PROFILE_SCOPE(RTSceneManager_gpuSkin);
   const U32 vertCount = mesh->batchData.initialVerts.size();
   if (!vertCount)
      return false;

   // Where it writes: positions, then the hit vertices.
   if (!entry.gpuOutput)
   {
      entry.gpuAttrOffset = (vertCount * sizeof(Point3F) + 15) & ~15u;
      Vector<U8> zeros;
      zeros.setSize(entry.gpuAttrOffset + vertCount * VertexStride);
      dMemset(zeros.address(), 0, zeros.size());
      entry.gpuOutput = GFX->createStorageBuffer(zeros.address(), zeros.size());
      if (!entry.gpuOutput)
         return false;
   }

   TSComputeSkin::Output out;
   out.rt = entry.gpuOutput->getAddress();
   out.rtAttrOffset = entry.gpuAttrOffset;
   if (!TSComputeSkin::dispatch(mesh, bones, restVerts, restNorms, out))
      return false;
   mStats.gpuSkins++;
   return true;
}

//-----------------------------------------------------------------------------
// Terrain
//-----------------------------------------------------------------------------

void RTSceneManager::_addTerrain(TerrainBlock* terrain, const Point3F& camera, U32 objectIndex)
{
   if (!terrain->getFile())
      return;
   const U32 blockSize = terrain->getBlockSize();
   TerrainEntry& entry = mTerrains[terrain->getId()];
   const U32 cell = terrainCellSize();
   if (entry.blockSize != blockSize || entry.cellSize != cell)
   {
      entry.blockSize = blockSize;
      entry.cellSize = cell;
      entry.tilesPerSide = (blockSize + cell - 1) / cell;
      entry.tiles.clear();
      entry.tiles.setSize(entry.tilesPerSide * entry.tilesPerSide);
      for (U32 i = 0; i < entry.tiles.size(); i++)
         constructInPlace(&entry.tiles[i]);
   }
   entry.lastSeenFrame = mFrame;

   // One material: the layers blended into the base texture, and their
   // detail maps added near the camera.
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
   {
      _updateTerrainDetail(terrain, entry);
      mSlots.push_back(_addTextureMaterial(terrain->getBaseTexture(),
                                           entry.detail ? entry.detail->getAddress() : 0));
   }

   const MatrixF& xfm = terrain->getRenderTransform();
   const F32 uvPerMetre = 1.0f / getMax(terrain->getBlockSize() * terrain->getSquareSize() * xfm.getScale().x, 0.001f);
   const bool upright = xfm.getUpVector().z > 0.9999f && mFabs(xfm.getScale().z - xfm.getScale().x) < 1e-4f;
   const U32 tps = entry.tilesPerSide;

   // Detail by distance: full within terrainLodDistance, then a coarser step
   // at each doubling. Far cells are seen by few rays, and shadow and AO rays
   // starting just under a coarser surface meet back faces, which they cull.
   // A cell keeps its level until the distance passes the boundary by a
   // tenth, so cells on a boundary don't rebuild as the camera wobbles.
   const U32 baseStep = (U32)mClamp(smTerrainStep, 1, (S32)cell);
   U32 maxLevel = 0;
   if (smTerrainLodDistance > 0.0f)
      while (maxLevel < 3 && (baseStep << (maxLevel + 1)) <= cell)
         maxLevel++;
   MatrixF worldToObj = xfm;
   worldToObj.inverse();
   Point3F local = camera;
   worldToObj.mulP(local);
   const F32 metersPerUnit = xfm.getScale().x;
   const F32 cellUnits = cell * terrain->getSquareSize();
   auto levelAt = [&](F32 dist) -> U32
   {
      U32 level = 0;
      for (F32 edge = smTerrainLodDistance; level < maxLevel && dist >= edge; edge *= 2.0f)
         level++;
      return level;
   };
   for (U32 ty = 0; ty < tps; ty++)
      for (U32 tx = 0; tx < tps; tx++)
      {
         TerrainTile& tile = entry.tiles[ty * tps + tx];
         if (maxLevel == 0)
         {
            tile.level = 0;
            continue;
         }
         // Across the ground to the cell's square: a camera high above still
         // sees the terrain under it at full detail.
         const F32 dx = getMax(getMax(tx * cellUnits - local.x, local.x - (tx + 1) * cellUnits), 0.0f);
         const F32 dy = getMax(getMax(ty * cellUnits - local.y, local.y - (ty + 1) * cellUnits), 0.0f);
         const F32 dist = mSqrt(dx * dx + dy * dy) * metersPerUnit;
         if (tile.level < levelAt(dist / 1.1f) || tile.level > levelAt(dist * 1.1f))
            tile.level = levelAt(dist);
      }

   for (U32 ty = 0; ty < tps; ty++)
   {
      for (U32 tx = 0; tx < tps; tx++)
      {
         TerrainTile& tile = entry.tiles[ty * tps + tx];
         // A shared edge takes the coarser of its two cells' steps, so both
         // build the same line and the seam has no cracks.
         const U32 step = baseStep << tile.level;
         const S32 nx[4] = { (S32)tx - 1, (S32)tx + 1, (S32)tx, (S32)tx };
         const S32 ny[4] = { (S32)ty, (S32)ty, (S32)ty - 1, (S32)ty + 1 };
         U32 edgeStep[4];
         bool changed = !tile.blas || tile.builtLevel != tile.level;
         for (U32 e = 0; e < 4; e++)
         {
            edgeStep[e] = step;
            if (nx[e] >= 0 && ny[e] >= 0 && nx[e] < (S32)tps && ny[e] < (S32)tps)
               edgeStep[e] = getMax(step, baseStep << entry.tiles[ny[e] * tps + nx[e]].level);
            changed |= tile.builtEdge[e] != edgeStep[e];
         }
         if ((tile.dirty || changed) && _canBuild())
         {
            _buildTerrainTile(terrain, tx, ty, entry.cellSize, step, edgeStep, tile);
            tile.dirty = false;
            tile.builtLevel = tile.level;
            for (U32 e = 0; e < 4; e++)
               tile.builtEdge[e] = (U16)edgeStep[e];
            mBuildsThisFrame++;
         }
         else if (tile.dirty || changed)
            mStats.pendingBuilds++;

         // An edited or re-detailed tile keeps tracing its old shape until rebuilt.
         if (!tile.blas)
            continue;
         GFXAccelInstance inst;
         inst.transform = xfm;
         inst.bottom = tile.blas;
         inst.customIndex = objectIndex;
         // Only its slope class: rays that can't reach it leave that bit out.
         // Slopes are measured upright; a tilted terrain is always traced.
         inst.mask = upright && smTerrainSlopeCull ? tile.slopeMask : (U8)GFXAccelInstance::MaskTerrainSlope3;
         // Its uvs span the block: texture detail by the uvs a metre covers.
         _pushInstance(inst, &tile.hit, materialBase, KindMesh, Point2F(uvPerMetre, uvPerMetre));
      }
   }
}

void RTSceneManager::_updateTerrainDetail(TerrainBlock* terrain, TerrainEntry& entry)
{
   // What the detail depends on: the layers' materials and their settings.
   const U32 count = getMin(terrain->getMaterialCount(), (U32)64);
   U32 hash = count * 0x9E3779B9u ^ entry.blockSize;
   for (U32 i = 0; i < count; i++)
   {
      TerrainMaterial* mat = terrain->getMaterial(i);
      GFXTextureObject* tex = mat ? mat->getDetailMap().getPointer() : NULL;
      const F32 vals[4] = { mat ? mat->getDetailSize() : 0.0f, mat ? mat->getDetailStrength() : 0.0f,
                            mat ? mat->getDetailDistance() : 0.0f, TerrainBlock::getDetailScale() };
      hash = hash * 31u + (U32)(uintptr_t)tex;
      for (U32 k = 0; k < 4; k++)
         hash = hash * 31u + *(const U32*)&vals[k];
   }
   if (entry.detail && !entry.layersDirty && hash == entry.detailHash)
      return;
   entry.layersDirty = false;
   entry.detailHash = hash;
   const Vector<U8>& layers = terrain->getLayerMap();
   const U32 size = entry.blockSize;
   if (layers.size() < size * size || count == 0)
   {
      entry.detail = NULL;
      return;
   }

   // Header: block size, layers. Each layer: detail texture (U32_MAX none),
   // detail repeats across the block, strength, fade distance (0 none).
   const U32 header = 4, record = 4;
   Vector<U32> words;
   words.setSize(header + count * record + (size * size + 3) / 4);
   dMemset(words.address(), 0, words.memSize());
   words[0] = size;
   words[1] = count;
   bool any = false;
   for (U32 i = 0; i < count; i++)
   {
      TerrainMaterial* mat = terrain->getMaterial(i);
      U32* r = &words[header + i * record];
      r[0] = U32_MAX;
      if (!mat || !mat->getDetailMap() || mat->getDetailSize() <= 0.0f || mat->getDetailDistance() <= 0.0f)
         continue;
      r[0] = GFX->getBindlessIndex(mat->getDetailMap().getPointer());
      const F32 scale = terrain->getWorldBlockSize() / mat->getDetailSize();
      const F32 strength = mat->getDetailStrength();
      const F32 distance = TerrainBlock::getDetailScale() * mat->getDetailDistance();
      dMemcpy(&r[1], &scale, 4);
      dMemcpy(&r[2], &strength, 4);
      dMemcpy(&r[3], &distance, 4);
      any |= r[0] != U32_MAX;
   }
   if (!any)
   {
      entry.detail = NULL;
      return;
   }
   U8* layerBytes = (U8*)&words[header + count * record];
   dMemcpy(layerBytes, layers.address(), size * size);
   entry.detail = GFX->createStorageBuffer(words.address(), words.memSize());
}

void RTSceneManager::_buildTerrainTile(TerrainBlock* terrain, U32 tileX, U32 tileY, U32 cell, U32 step,
                                       const U32 edgeStep[4], TerrainTile& outTile)
{
   outTile.blas = NULL;
   outTile.hit = HitData();
   outTile.slopeMask = GFXAccelInstance::MaskTerrainSlope3;
   const TerrainFile* file = terrain->getFile();
   const U32 blockSize = terrain->getBlockSize();
   const F32 squareSize = terrain->getSquareSize();

   const U32 x0 = tileX * cell, y0 = tileY * cell;
   const U32 squares = getMin(cell, blockSize - getMin(blockSize, x0));
   const U32 squaresY = getMin(cell, blockSize - getMin(blockSize, y0));
   const U32 cols = squares / step + 1, rows = squaresY / step + 1;
   if (squares == 0 || squaresY == 0)
      return;

   // Vertices as TerrCell places them: clamped to the last row and column,
   // so the far edges don't reach across the heightmap and make walls.
   Vector<Point3F> positions;
   positions.setSize(cols * rows);
   for (U32 y = 0; y < rows; y++)
      for (U32 x = 0; x < cols; x++)
      {
         const U32 gx = getMin(x0 + x * step, blockSize - 1), gy = getMin(y0 + y * step, blockSize - 1);
         positions[y * cols + x].set(gx * squareSize, gy * squareSize, fixedToFloat(file->getHeight(gx, gy)));
      }

   // Edges shared with a coarser cell: the vertices between its samples go
   // onto the line between them, as the coarser cell draws that edge.
   for (U32 e = 0; e < 4; e++)
   {
      const U32 coarse = edgeStep[e];
      if (coarse <= step)
         continue;
      const bool alongY = e < 2; // the -x and +x edges run along y
      const U32 count = alongY ? rows : cols;
      const U32 fixedIndex = e == 0 || e == 2 ? 0 : (alongY ? cols : rows) - 1;
      for (U32 i = 0; i < count; i++)
      {
         const U32 g = (alongY ? y0 : x0) + i * step;
         const U32 a = g / coarse * coarse;
         if (a == g)
            continue;
         const U32 fixedG = getMin((alongY ? x0 : y0) + fixedIndex * step, blockSize - 1);
         const U32 ga = getMin(a, blockSize - 1), gb = getMin(a + coarse, blockSize - 1);
         const F32 ha = fixedToFloat(alongY ? file->getHeight(fixedG, ga) : file->getHeight(ga, fixedG));
         const F32 hb = fixedToFloat(alongY ? file->getHeight(fixedG, gb) : file->getHeight(gb, fixedG));
         const U32 v = alongY ? i * cols + fixedIndex : fixedIndex * cols + i;
         positions[v].z = ha + (hb - ha) * ((F32)(g - a) / (F32)coarse);
      }
   }

   // Two triangles a square, split the way TerrCell splits them, holes left out.
   Vector<U32> indices;
   indices.reserve((cols - 1) * (rows - 1) * 6);
   for (U32 y = 0; y + 1 < rows; y++)
   {
      for (U32 x = 0; x + 1 < cols; x++)
      {
         const U32 gx = x0 + x * step, gy = y0 + y * step;
         if (file->isEmptyAt(getMin(gx, blockSize - 1), getMin(gy, blockSize - 1)))
            continue;
         const U32 i = y * cols + x;
         const bool even = ((gx / step) % 2) == ((gy / step) % 2);
         if (even)
         {
            const U32 tri[6] = { i, i + cols, i + cols + 1, i, i + cols + 1, i + 1 };
            for (U32 k = 0; k < 6; k++) indices.push_back(tri[k]);
         }
         else
         {
            const U32 tri[6] = { i + 1, i, i + cols, i + 1, i + cols, i + cols + 1 };
            for (U32 k = 0; k < 6; k++) indices.push_back(tri[k]);
         }
      }
   }
   if (indices.empty())
      return;

   // The cell's class is its steepest triangle's slope (rise over run). A
   // ray from above can only cross a triangle steeper than the ray climbs,
   // and one from below meets back faces, which shadow and AO rays cull; so
   // those rays leave out every class they outclimb and the hardware never
   // visits those cells (rtTerrainMask in the shaders). One structure a cell,
   // so cells never overlap and rays that keep every class pay nothing extra.
   F32 slope = 0.0f;
   for (U32 t = 0; t + 2 < (U32)indices.size(); t += 3)
   {
      const Point3F& a = positions[indices[t]];
      const Point3F n = mCross(positions[indices[t + 1]] - a, positions[indices[t + 2]] - a);
      const F32 run = mFabs(n.z);
      const F32 rise = mSqrt(n.x * n.x + n.y * n.y);
      slope = getMax(slope, run > 1e-6f * rise ? rise / run : 1e6f);
   }
   outTile.slopeMask = GFXAccelInstance::terrainSlopeMask(slope);

   GFXAccelGeometryDesc geom;
   geom.positions = positions.address();
   geom.vertexCount = positions.size();
   geom.indices = indices.address();
   geom.indexCount = indices.size();
   GFXAccelStructure* blas = GFX->createBottomAccel(&geom, 1);
   if (!blas)
      return;
   if (!_wantsHitData())
   {
      outTile.blas = blas;
      return;
   }

   // Normals from the heightmap's slopes; uvs over the whole block, as the
   // base texture covers it.
   Vector<Point3F> normals;
   Vector<Point2F> uvs;
   normals.setSize(positions.size());
   uvs.setSize(positions.size());
   const F32 invBlock = 1.0f / (F32)blockSize;
   for (U32 y = 0; y < rows; y++)
      for (U32 x = 0; x < cols; x++)
      {
         const S32 gx = getMin(x0 + x * step, blockSize - 1), gy = getMin(y0 + y * step, blockSize - 1);
         const S32 xl = getMax(gx - 1, 0), xr = getMin(gx + 1, (S32)blockSize - 1);
         const S32 yd = getMax(gy - 1, 0), yu = getMin(gy + 1, (S32)blockSize - 1);
         const F32 dx = (fixedToFloat(file->getHeight(xr, gy)) - fixedToFloat(file->getHeight(xl, gy))) /
                        (getMax(xr - xl, 1) * squareSize);
         const F32 dy = (fixedToFloat(file->getHeight(gx, yu)) - fixedToFloat(file->getHeight(gx, yd))) /
                        (getMax(yu - yd, 1) * squareSize);
         Point3F n(-dx, -dy, 1.0f);
         n.normalize();
         normals[y * cols + x] = n;
         uvs[y * cols + x].set((gx + 0.5f) * invBlock, (gy + 0.5f) * invBlock);
      }
   Vector<U32> triMaterials;
   triMaterials.setSize(indices.size() / 3);
   dMemset(triMaterials.address(), 0, triMaterials.memSize());
   // Terrain hits take no normal map, so no tangents.
   outTile.hit = _makeHitData(indices, triMaterials, normals, uvs, Vector<Point4F>());
   if (!outTile.hit.buffer)
   {
      delete blas;
      return;
   }
   outTile.blas = blas;
}

//-----------------------------------------------------------------------------
// Ground plane
//-----------------------------------------------------------------------------

void RTSceneManager::_addGroundPlane(SceneObject* plane, const Point3F& camera, U32 objectIndex)
{
   // The plane is infinite; trace a square of it around the camera reaching
   // past the far plane (rays stop there, as raster does).
   if (!mGroundQuad)
   {
      const Point3F corners[4] = { Point3F(-1, -1, 0), Point3F(1, -1, 0), Point3F(1, 1, 0), Point3F(-1, 1, 0) };
      // Clockwise seen from above: the front faces up, as Torque winds them.
      const U32 tris[6] = { 0, 2, 1, 0, 3, 2 };
      GFXAccelGeometryDesc geom;
      geom.positions = corners;
      geom.vertexCount = 4;
      geom.indices = tris;
      geom.indexCount = 6;
      mGroundQuad = GFX->createBottomAccel(&geom, 1, false);
      if (!mGroundQuad)
         return;
   }

   const F32 extent = getMax(smRadius, 100000.0f);
   GFXAccelInstance inst;
   inst.transform.identity();
   inst.transform.scale(Point3F(extent, extent, 1.0f));
   inst.transform.setPosition(Point3F(camera.x, camera.y, plane->getPosition().z));
   inst.bottom = mGroundQuad;
   inst.customIndex = objectIndex;
   inst.mask = GFXAccelInstance::terrainSlopeMask(0.0f);

   GroundPlane* ground = static_cast<GroundPlane*>(plane);
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
      mSlots.push_back(_addMaterial(ground->getMaterialInst()));
   const F32 square = getMax(ground->getSquareSize(), 0.001f);
   _pushInstance(inst, NULL, materialBase, KindPlane,
                 Point2F(ground->getScaleU() / square, -ground->getScaleV() / square));
}

void RTSceneManager::_addDecalRoad(DecalRoad* road, U32 objectIndex)
{
   const DecalRoad::RTGeometry& geo = road->getRTGeometry();
   if (geo.indices.empty() || !road->getMaterialInst())
      return;
   RoadEntry& entry = mRoads[road->getId()];
   entry.lastSeenFrame = mFrame;
   if (entry.version != geo.version || !entry.blas)
   {
      if (!_canBuild())
      {
         mStats.pendingBuilds++;
         if (!entry.blas)
            return;
      }
      else
      {
         // Lifted off the terrain along its normals, so rays meet it first.
         // Where it runs just under water (shore waves at the waterline),
         // onto the water: the raster draws it over the water there.
         Vector<SceneObject*> waters;
         road->getContainer()->findObjectList(road->getWorldBox(), WaterObjectType, &waters);
         Vector<Point3F> lifted;
         lifted.setSize(geo.positions.size());
         for (U32 i = 0; i < lifted.size(); i++)
         {
            lifted[i] = geo.positions[i] + geo.normals[i] * 0.03f;
            for (U32 w = 0; w < waters.size(); w++)
            {
               WaterObject* water = dynamic_cast<WaterObject*>(waters[w]);
               if (!water || !water->isClientObject() || !water->getWorldBox().isContained(
                      Point3F(lifted[i].x, lifted[i].y, water->getWorldBox().minExtents.z)))
                  continue;
               const F32 level = water->getSurfaceHeight(Point2F(lifted[i].x, lifted[i].y)) + 0.03f;
               if (lifted[i].z < level && level - lifted[i].z < 1.0f)
                  lifted[i].z = level;
            }
         }
         // Decals are blended (or cut out): non-opaque, so each pass decides
         // by the material whether a ray stops there.
         GFXAccelGeometryDesc geom;
         geom.positions = lifted.address();
         geom.vertexCount = lifted.size();
         geom.indices = geo.indices.address();
         geom.indexCount = geo.indices.size();
         geom.opaque = !_wantsHitData();
         entry.blas = GFX->createBottomAccel(&geom, 1);
         entry.hit = HitData();
         if (entry.blas && _wantsHitData())
         {
            Vector<U32> triMaterials;
            triMaterials.setSize(geo.indices.size() / 3);
            dMemset(triMaterials.address(), 0, triMaterials.memSize());
            entry.hit = _makeHitData(geo.indices, triMaterials, geo.normals, geo.uvs, geo.tangents, &geo.fades);
            entry.hit.uvPerMetre = _uvPerMetre(geo.positions, geo.indices, geo.uvs);
            if (!entry.hit.buffer)
               entry.blas = NULL;
         }
         entry.version = geo.version;
         mBuildsThisFrame++;
         if (!entry.blas)
            return;
      }
   }

   GFXAccelInstance inst;
   inst.transform.identity();
   inst.bottom = entry.blas;
   inst.customIndex = objectIndex;
   // Seen and reflected; a decal casts no shadow of its own.
   inst.mask = GFXAccelInstance::MaskAlphaTest | GFXAccelInstance::MaskReflection;
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
      mSlots.push_back(_addMaterial(road->getMaterialInst()));
   _pushInstance(inst, entry.hit.buffer ? &entry.hit : NULL, materialBase, KindMesh);
}

void RTSceneManager::_addDecals(DecalManager* decals, const Point3F& camera, F32 radius, U32 objectIndex)
{
   // Which decals, and how faded (to 1/32): rebuilt only when that changes.
   static Vector<DecalInstance*> nearDecals;
   nearDecals.clear();
   U32 hash = 2166136261u;
   const auto mix = [&hash](U32 v) { hash = (hash ^ v) * 16777619u; };
   for (U32 i = 0; i < decals->mDecalInstanceVec.size(); i++)
   {
      DecalInstance* d = decals->mDecalInstanceVec[i];
      if (!d || !d->mVerts || d->mIndxCount < 3 || !d->mDataBlock || d->mVisibility <= 0.0f ||
          (d->mPosition - camera).len() > radius + d->mSize)
         continue;
      nearDecals.push_back(d);
      mix((U32)(uintptr_t)d);
      mix(d->mVertCount);
      mix(d->mIndxCount);
      mix((U32)mFloor(d->mVisibility * 32.0f));
      const F32 p[3] = { d->mPosition.x, d->mPosition.y, d->mPosition.z };
      for (U32 k = 0; k < 3; k++)
      {
         U32 bits;
         dMemcpy(&bits, &p[k], sizeof(bits));
         mix(bits);
      }
   }
   if (nearDecals.empty())
      return;
   RoadEntry& entry = mDecals;
   if (hash != mDecalsHash || entry.version == U32_MAX)
   {
      mDecalsHash = hash;
      entry.version = entry.version == U32_MAX ? 0 : entry.version + 1;
   }
   entry.lastSeenFrame = mFrame;

   if (mDecalsBuilt != entry.version || !entry.blas)
   {
      if (!_canBuild())
      {
         mStats.pendingBuilds++;
         if (!entry.blas)
            return;
      }
      else
      {
         // Gathered only to build.
         static Vector<Point3F> positions, normals;
         static Vector<Point4F> tangents;
         static Vector<Point2F> uvs;
         static Vector<U32> indices, triMaterials;
         static Vector<F32> fades;
         Vector<BaseMatInstance*> materials;
         positions.clear(); normals.clear(); tangents.clear(); uvs.clear(); indices.clear(); triMaterials.clear();
         fades.clear();
         for (U32 i = 0; i < nearDecals.size(); i++)
         {
            DecalInstance* d = nearDecals[i];
            BaseMatInstance* mat = d->mDataBlock->getMaterialInstance();
            if (!mat)
               continue;
            U32 m = 0;
            while (m < materials.size() && materials[m] != mat)
               m++;
            if (m == materials.size())
               materials.push_back(mat);
            const U32 base = positions.size();
            for (U32 v = 0; v < d->mVertCount; v++)
            {
               const DecalVertex& dv = d->mVerts[v];
               // Lifted off what it lies on, so rays meet it first.
               positions.push_back(dv.point + dv.normal * 0.02f);
               normals.push_back(dv.normal);
               tangents.push_back(Point4F(dv.tangent.x, dv.tangent.y, dv.tangent.z, 1.0f));
               uvs.push_back(dv.texCoord);
               fades.push_back(d->mVisibility);
            }
            for (U32 k = 0; k + 2 < d->mIndxCount; k += 3)
            {
               indices.push_back(base + d->mIndices[k]);
               indices.push_back(base + d->mIndices[k + 1]);
               indices.push_back(base + d->mIndices[k + 2]);
               triMaterials.push_back(m);
            }
         }
         mDecalsBuilt = entry.version;
         entry.blas = NULL;
         entry.hit = HitData();
         mDecalMaterials = materials;
         if (indices.empty())
            return;
         // Blended (or cut out): non-opaque, so each pass decides by the
         // material whether a ray stops there.
         GFXAccelGeometryDesc geom;
         geom.positions = positions.address();
         geom.vertexCount = positions.size();
         geom.indices = indices.address();
         geom.indexCount = indices.size();
         geom.opaque = !_wantsHitData();
         entry.blas = GFX->createBottomAccel(&geom, 1);
         if (entry.blas && _wantsHitData())
         {
            entry.hit = _makeHitData(indices, triMaterials, normals, uvs, tangents, &fades);
            entry.hit.uvPerMetre = _uvPerMetre(positions, indices, uvs);
            if (!entry.hit.buffer)
               entry.blas = NULL;
         }
         mBuildsThisFrame++;
         if (!entry.blas)
            return;
      }
   }

   GFXAccelInstance inst;
   inst.transform.identity();
   inst.bottom = entry.blas;
   inst.customIndex = objectIndex;
   // Seen and reflected; a decal casts no shadow of its own.
   inst.mask = GFXAccelInstance::MaskAlphaTest | GFXAccelInstance::MaskReflection;
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
      for (U32 m = 0; m < mDecalMaterials.size(); m++)
         mSlots.push_back(_addMaterial(mDecalMaterials[m]));
   _pushInstance(inst, entry.hit.buffer ? &entry.hit : NULL, materialBase, KindMesh);
}

void RTSceneManager::_addBuiltGeometry(RoadEntry& entry, U32 version, const Vector<Point3F>& positions,
                                       const Vector<Point3F>& normals, const Vector<Point4F>& tangents,
                                       const Vector<Point2F>& uvs, const Vector<U32>& indices,
                                       const Vector<U32>& triMaterials, const Vector<BaseMatInstance*>& materials,
                                       const MatrixF& transform, U32 objectIndex)
{
   entry.lastSeenFrame = mFrame;
   if (entry.version != version || !entry.blas)
   {
      if (!_canBuild())
      {
         mStats.pendingBuilds++;
         if (!entry.blas)
            return;
      }
      else
      {
         entry.version = version;
         entry.blas = NULL;
         entry.hit = HitData();
         if (indices.empty())
            return;
         // Cut-out or blended materials make it non-opaque, each pass then
         // deciding by the material (with hit data to read it).
         entry.alphaTest = false;
         for (U32 m = 0; m < materials.size(); m++)
         {
            Material* mat = materials[m] ? dynamic_cast<Material*>(materials[m]->getMaterial()) : NULL;
            entry.alphaTest |= mat && (mat->mAlphaTest || mat->isTranslucent());
         }
         entry.alphaTest &= _wantsHitData();
         GFXAccelGeometryDesc geom;
         geom.positions = positions.address();
         geom.vertexCount = positions.size();
         geom.indices = indices.address();
         geom.indexCount = indices.size();
         geom.opaque = !entry.alphaTest;
         entry.blas = GFX->createBottomAccel(&geom, 1);
         if (entry.blas && _wantsHitData())
         {
            entry.hit = _makeHitData(indices, triMaterials, normals, uvs, tangents);
            entry.hit.uvPerMetre = _uvPerMetre(positions, indices, uvs);
            if (!entry.hit.buffer)
               entry.blas = NULL;
         }
         mBuildsThisFrame++;
         if (!entry.blas)
            return;
      }
   }

   GFXAccelInstance inst;
   inst.transform = transform;
   inst.bottom = entry.blas;
   inst.customIndex = objectIndex;
   inst.mask = (entry.alphaTest ? GFXAccelInstance::MaskAlphaTest : GFXAccelInstance::MaskOpaque) |
               GFXAccelInstance::MaskShadow | GFXAccelInstance::MaskReflection;
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
      for (U32 m = 0; m < materials.size(); m++)
         mSlots.push_back(_addMaterial(materials[m]));
   _pushInstance(inst, entry.hit.buffer ? &entry.hit : NULL, materialBase, KindMesh);
}

void RTSceneManager::_addConvexShape(ConvexShape* brush, U32 objectIndex)
{
   if (!brush->getRTMaterial(0))
      return;
   RoadEntry& entry = mBrushes[brush->getId()];
   // The geometry is gathered only to build.
   static Vector<Point3F> positions, normals;
   static Vector<Point4F> tangents;
   static Vector<Point2F> uvs;
   static Vector<U32> indices, triMaterials;
   positions.clear(); normals.clear(); tangents.clear(); uvs.clear(); indices.clear(); triMaterials.clear();
   if (entry.version != brush->getRTVersion() || !entry.blas)
      brush->getRTGeometry(positions, normals, tangents, uvs, indices, triMaterials);
   Vector<BaseMatInstance*> materials;
   for (U32 m = 0; m < brush->getRTMaterialCount(); m++)
      materials.push_back(brush->getRTMaterial(m));
   MatrixF transform = brush->getRenderTransform();
   transform.scale(brush->getScale());
   _addBuiltGeometry(entry, brush->getRTVersion(), positions, normals, tangents, uvs, indices, triMaterials,
                     materials, transform, objectIndex);
}

void RTSceneManager::_addMeshRoad(MeshRoad* road, U32 objectIndex)
{
   const MeshRoad::RTGeometry& geo = road->getRTGeometry();
   if (geo.indices.empty())
      return;
   Vector<BaseMatInstance*> materials;
   for (U32 m = 0; m < road->getRTMaterialCount(); m++)
      materials.push_back(road->getRTMaterial(m) ? road->getRTMaterial(m) : road->getRTMaterial(0));
   if (!materials[0])
      return;
   // In world space, as drawn.
   _addBuiltGeometry(mBrushes[road->getId()], geo.version, geo.positions, geo.normals, geo.tangents, geo.uvs,
                     geo.indices, geo.triMaterials, materials, MatrixF::Identity, objectIndex);
}

// Strands with one segment for each @a step of theirs: every step'th point
// and each strand's last, the segments between them.
/// A strand point's colour for the hit records: RGB as the square roots of
/// its linear values (finer in the darks, as hair mostly is), 8 bits each,
/// alpha 255 so that a coloured point never packs to 0 (no colour).
/// A strand point's word in its segment's hit record: RGB8 of its colour's
/// square roots, then a bit for "has a colour" and 7 bits of transparency
/// (0 opaque). 0: the material's colour, opaque.
static U32 packHairColor(const LinearColorF* c, F32 transparency)
{
   const auto enc = [](F32 v) { return (U32)mClamp((S32)mFloor(mSqrt(mClampF(v, 0.0f, 1.0f)) * 255.0f + 0.5f), 0, 255); };
   const U32 t = (U32)mClamp((S32)mFloor(mClampF(transparency, 0.0f, 1.0f) * 127.0f + 0.5f), 0, 127);
   if (!c)
      return t << 24;
   return enc(c->red) | (enc(c->green) << 8) | (enc(c->blue) << 16) | ((128u | t) << 24);
}

static void coarsenHair(const HairStrands::Curves& in, U32 step, HairStrands::Curves& out)
{
   out.points.clear();
   out.radii.clear();
   out.colors.clear();
   out.transparency.clear();
   out.segments.clear();
   const bool colored = in.colors.size() == in.points.size();
   const bool transparent = in.transparency.size() == in.points.size();
   const Vector<U32>& segs = in.segments;
   for (U32 s = 0; s < segs.size();)
   {
      // A strand: the run of segments whose points follow on.
      U32 e = s + 1;
      while (e < segs.size() && segs[e] == segs[e - 1] + 1)
         e++;
      const U32 first = segs[s], last = segs[e - 1] + 1;
      for (U32 p = first; ; p = getMin(p + step, last))
      {
         if (p != first)
            out.segments.push_back(out.points.size() - 1);
         out.points.push_back(in.points[p]);
         out.radii.push_back(in.radii[p]);
         if (colored)
            out.colors.push_back(in.colors[p]);
         if (transparent)
            out.transparency.push_back(in.transparency[p]);
         if (p == last)
            break;
      }
      s = e;
   }
   out.version = in.version;
}

void RTSceneManager::_addHair(HairStrands* hair, U32 objectIndex)
{
   // As the device's curves where it has them and they're wanted; on every
   // device else as triangles: each segment two ribbons through its axis,
   // square to each other. Both keep the same hit data (a record a
   // primitive naming its segment's first point; the points with their
   // radii), and the shaders find where a ray crossed the round strand
   // from it, whichever it hit.
   const bool asCurves = smHairCurves && GFX->getRayTracingCaps().curves;
   RoadEntry& entry = mHair[hair->getId()];
   entry.lastSeenFrame = mFrame;
   hair->markSeen();
   const HairStrands::Curves& full = hair->getCurves();
   if (full.segments.empty())
      return;
   mObjectPosed = full.pose != 0 && entry.motionPose != full.pose;
   entry.motionPose = full.pose;
   // Skinned strands move every frame: their structure is refit to the new
   // points (rebuilt now and then), and the points go up again for shading;
   // skinned on the GPU, both are read where its compute shader wrote them
   // (at full detail: it skins every point).
   const bool deforming = full.pose != 0;
   U64 gpuRibbons = 0, gpuPoints = 0;
   const bool gpu = deforming && hair->getGpuSkin(gpuRibbons, gpuPoints);
   const U32 step = asCurves || gpu ? 1 : (U32)mClamp(smHairRibbonStep, 1, 8);
   // Strands that start to move (the wind) need a structure that refits:
   // built again as deforming.
   const U32 version = ((full.version * 2 + (asCurves ? 1 : 0)) * 8 + (step - 1)) * 2 + (deforming ? 1 : 0);
   const bool hitData = _wantsHitData();
   const bool build = entry.version != version || !entry.blas;
   if (build && !_canBuild())
   {
      mStats.pendingBuilds++;
      if (!entry.blas)
         return;
   }
   else if (build || (deforming && entry.pose != full.pose))
   {
      // Fewer, longer segments for ribbons when asked: every step'th
      // point of each strand, and its tip.
      HairStrands::Curves coarse;
      if (step > 1)
         coarsenHair(full, step, coarse);
      const HairStrands::Curves& curves = step > 1 ? coarse : full;
      // Primitives a segment: one curve, or four ribbon triangles.
      const U32 perSeg = asCurves ? 1 : 4;
      Vector<Point3F> ribbon;
      Vector<U32> tris;
      GFXAccelGeometryDesc geom;
      if (asCurves)
      {
         geom.type = GFXAccelGeometryDesc::Curves;
         geom.positions = curves.points.address();
         if (gpu)
         {
            geom.positions = NULL;
            geom.positionAddress = gpuPoints;
            geom.positionStride = 16;
         }
         geom.radii = curves.radii.address();
         geom.vertexCount = curves.points.size();
         geom.indices = curves.segments.address();
         geom.indexCount = curves.segments.size();
         // See-through strands, as the ribbons below. A swept sphere's
         // candidate is neither a triangle nor a procedural box to a ray
         // query, its primitive the segment: RT_RESOLVE_ALPHA_TEST passes
         // such candidates by the strand's opacity.
         geom.opaque = !(hitData && full.isTransparent());
      }
      else
      {
         // The hair's own ribbons (the raster draws them too), or ones of
         // the coarser strands.
         const Vector<Point3F>* pos = &ribbon;
         const Vector<U32>* idx = &tris;
         if (step > 1)
            HairStrands::buildRibbons(curves, ribbon, tris);
         else
         {
            pos = &hair->getRibbonPositions();
            idx = &hair->getRibbonIndices();
         }
         geom.positions = pos->address();
         geom.vertexCount = pos->size();
         if (gpu)
         {
            geom.positions = NULL;
            geom.positionAddress = gpuRibbons;
            geom.vertexCount = curves.points.size() * 4;
         }
         geom.indices = idx->address();
         geom.indexCount = idx->size();
         // See-through strands: each ray's candidate hits on them pass by
         // their opacity (rtAlphaTestPasses), so it needs their records.
         geom.opaque = !(hitData && full.isTransparent());
      }
      if (!build)
      {
         const bool rebuild = ++entry.refits >= (U32)getMax(smSkinRebuildInterval, 1);
         if (rebuild)
            entry.refits = 0;
         GFX->updateBottomAccel(entry.blas, &geom, 1, rebuild);
         mStats.skinUpdates++;
      }
      else
      {
         entry.version = version;
         entry.blas = NULL;
         entry.hit = HitData();
         entry.refits = 0;
         mBuildsThisFrame++;
         entry.blas = deforming ? GFX->createBottomAccel(&geom, 1, false, true) : GFX->createBottomAccel(&geom, 1);
         if (entry.blas && hitData)
         {
            // Primitives: uint4 (segment's first point, its two points'
            // colours (packHairColor; 0: the material's), material slot).
            // Points: float4 (position, radius).
            const bool colored = curves.colors.size() == curves.points.size();
            const bool transparent = curves.transparency.size() == curves.points.size();
            const U32 prims = curves.segments.size() * perSeg;
            const U32 segBytes = prims * 16;
            Vector<U8> data;
            data.setSize(segBytes + curves.points.size() * 16);
            U32* seg = (U32*)data.address();
            for (U32 i = 0; i < prims; i++)
            {
               const U32 first = curves.segments[i / perSeg];
               seg[i * 4 + 0] = first;
               seg[i * 4 + 1] = packHairColor(colored ? &curves.colors[first] : NULL,
                                              transparent ? curves.transparency[first] : 0.0f);
               seg[i * 4 + 2] = packHairColor(colored ? &curves.colors[first + 1] : NULL,
                                              transparent ? curves.transparency[first + 1] : 0.0f);
               seg[i * 4 + 3] = 0;
            }
            F32* pt = (F32*)(data.address() + segBytes);
            for (U32 i = 0; i < curves.points.size(); i++)
            {
               pt[i * 4 + 0] = curves.points[i].x;
               pt[i * 4 + 1] = curves.points[i].y;
               pt[i * 4 + 2] = curves.points[i].z;
               pt[i * 4 + 3] = curves.radii[i];
            }
            entry.hit.buffer = GFX->createStorageBuffer(data.address(), data.size());
            entry.hit.vertexOffset = segBytes;
            if (!entry.hit.buffer)
               entry.blas = NULL;
         }
         if (!entry.blas)
            return;
      }
      entry.pose = full.pose;
   }
   // Skinned: this pose's points for shading, each frame (frame storage
   // lasts the frame), as the structure was built from them.
   U64 vertexAddress = 0;
   if (gpu && hitData)
      vertexAddress = gpuPoints;
   else if (deforming && hitData)
   {
      if (entry.vertexFrame != mFrame)
      {
         HairStrands::Curves coarse;
         if (step > 1)
            coarsenHair(full, step, coarse);
         const HairStrands::Curves& curves = step > 1 ? coarse : full;
         static Vector<F32> pts;
         pts.setSize(curves.points.size() * 4);
         for (U32 i = 0; i < curves.points.size(); i++)
         {
            pts[i * 4 + 0] = curves.points[i].x;
            pts[i * 4 + 1] = curves.points[i].y;
            pts[i * 4 + 2] = curves.points[i].z;
            pts[i * 4 + 3] = curves.radii[i];
         }
         entry.vertexAddress = GFX->allocFrameStorage(pts.address(), pts.size() * sizeof(F32));
         entry.vertexFrame = mFrame;
      }
      vertexAddress = entry.vertexAddress;
   }

   GFXAccelInstance inst;
   inst.transform = hair->getRenderTransform();
   inst.transform.scale(hair->getScale());
   inst.bottom = entry.blas;
   inst.customIndex = objectIndex;
   inst.mask = GFXAccelInstance::MaskOpaque | GFXAccelInstance::MaskShadow | GFXAccelInstance::MaskReflection;
   // Ribbons have no outside: every ray meets them from either face.
   inst.cullDisable = true;
   const U32 materialBase = mSlots.size();
   if (hitData)
      mSlots.push_back(_addPlainMaterial(hair->getHairColor(), hair->getRoughness(),
                                           hair->getAzimuthalRoughness(), MatHair));
   _pushInstance(inst, entry.hit.buffer ? &entry.hit : NULL, materialBase, KindCurve, Point2F(0.0f, 0.0f),
                 vertexAddress);
}

void RTSceneManager::_addGroundCover(GroundCover* cover, U32 objectIndex)
{
   if (!cover->getMaterialInst())
      return;
   // Cells out of view too, for the path tracer (its bounces and reflections
   // see them): in the TLAS they slow every ray near the ground a little.
   if (smGroundCoverUnseen || RTPathTrace::smEnabled)
      cover->setRTWanted(RTPathTrace::smEnabled);
   const bool hitData = _wantsHitData();
   U32 materialBase = U32_MAX;
   for (U32 i = 0; i < cover->getRTCellCount(); i++)
   {
      const void* key;
      U32 generation;
      if (!cover->getRTCell(i, key, generation))
         continue;
      CoverEntry& entry = mCovers[key];
      entry.lastSeenFrame = mFrame;
      if (entry.generation != generation || !entry.blas)
      {
         if (!_canBuild())
         {
            mStats.pendingBuilds++;
            // A refilled cell's old quads stand elsewhere: leave it out.
            if (entry.generation != generation)
               continue;
         }
         else
         {
            Vector<Point3F> positions;
            Vector<Point2F> uvs;
            Vector<U32> indices;
            cover->buildRTCell(i, positions, uvs, indices);
            entry.generation = generation;
            entry.blas = NULL;
            entry.hit = HitData();
            mBuildsThisFrame++;
            if (indices.empty())
               continue;
            // Cut out by the material's alpha.
            GFXAccelGeometryDesc geom;
            geom.positions = positions.address();
            geom.vertexCount = positions.size();
            geom.indices = indices.address();
            geom.indexCount = indices.size();
            geom.opaque = !hitData;
            entry.blas = GFX->createBottomAccel(&geom, 1);
            if (entry.blas && hitData)
            {
               // Lit as the raster lights them: facing up, like the ground.
               Vector<Point3F> normals;
               Vector<Point4F> tangents;
               normals.setSize(positions.size());
               tangents.setSize(positions.size());
               for (U32 v = 0; v < positions.size(); v++)
               {
                  normals[v].set(0, 0, 1);
                  tangents[v].set(1, 0, 0, 1);
               }
               Vector<U32> triMaterials;
               triMaterials.setSize(indices.size() / 3);
               dMemset(triMaterials.address(), 0, triMaterials.memSize());
               entry.hit = _makeHitData(indices, triMaterials, normals, uvs, tangents);
               entry.hit.uvPerMetre = _uvPerMetre(positions, indices, uvs);
               if (!entry.hit.buffer)
                  entry.blas = NULL;
            }
         }
      }
      if (!entry.blas)
         continue;
      if (materialBase == U32_MAX)
      {
         materialBase = mSlots.size();
         if (hitData)
         {
            const U32 index = _addMaterial(cover->getMaterialInst());
            if (index != U32_MAX)
               mGpuMaterials[index].flags |= MatGroundCover;
            mSlots.push_back(index);
         }
      }
      GFXAccelInstance inst;
      inst.transform.identity();
      inst.bottom = entry.blas;
      inst.customIndex = objectIndex;
      inst.cullDisable = true;
      // Not MaskShadow: point and spot lights' shadow rays leave grass out
      // (dense cut-outs cost them most and show least). The sun's still meet it.
      inst.mask = GFXAccelInstance::MaskAlphaTest | GFXAccelInstance::MaskReflection;
      _pushInstance(inst, entry.hit.buffer ? &entry.hit : NULL, materialBase, KindMesh);
   }
}

void RTSceneManager::_addPrecipitation(Precipitation* precip, const Point3F& camera, U32 objectIndex)
{
   // One downpour: a level with two Precipitations traces the first.
   if (mStats.precipDrops)
      return;
   PrecipEntry& e = mPrecip;
   F32 snow = 0.0f;
   const U32 most = (U32)mClamp(smPrecipMax, 0, 65536);
   if (!precip->getRTDrops(camera, most, getMax(smPrecipWidth, 0.01f), e.corners, e.opacity, snow))
      return;
   const U32 count = e.corners.size() / 8;
   if (!count)
      return;
   const bool hitData = _wantsHitData();

   // Room for the most drops wanted (a power of two past 256), so a changing downpour doesn't rebuild the
   // triangles; the drops not falling are collapsed to a point.
   U32 capacity = 256;
   while (capacity < count)
      capacity <<= 1;
   const bool fresh = !e.blas || capacity != e.capacity;
   e.corners.setSize(capacity * 8);
   for (U32 v = count * 8; v < capacity * 8; v++)
      e.corners[v] = camera;

   if (fresh)
   {
      if (!_canBuild())
      {
         mStats.pendingBuilds++;
         return;
      }
      e.blas = NULL;
      e.hit = HitData();
      e.capacity = 0;
      e.indices.setSize(capacity * 12);
      for (U32 q = 0; q < capacity * 2; q++)
      {
         const U32 b = q * 4;
         const U32 tri[6] = { b, b + 1, b + 2, b + 2, b + 1, b + 3 };
         dMemcpy(e.indices.address() + q * 6, tri, sizeof(tri));
      }
   }
   GFXAccelGeometryDesc geom;
   geom.positions = e.corners.address();
   geom.vertexCount = e.corners.size();
   geom.indices = e.indices.address();
   geom.indexCount = e.indices.size();
   // Each drop passes a ray by its opacity (rtAlphaTestPasses), which needs the hit data to read.
   geom.opaque = !hitData;
   if (fresh)
   {
      e.blas = GFX->createBottomAccel(&geom, 1, false, true);
      mBuildsThisFrame++;
      if (!e.blas)
         return;
      if (hitData)
      {
         // The triangles alone: the vertices go up each frame (frame storage).
         Vector<U32> triMaterials;
         triMaterials.setSize(capacity * 4);
         dMemset(triMaterials.address(), 0, triMaterials.memSize());
         Vector<Point3F> normals;
         Vector<Point2F> uvs;
         normals.push_back(Point3F(0, 0, 1));
         uvs.push_back(Point2F(0, 0));
         e.hit = _makeHitData(e.indices, triMaterials, normals, uvs, Vector<Point4F>());
         if (!e.hit.buffer)
         {
            e.blas = NULL;
            return;
         }
      }
      e.capacity = capacity;
   }
   // Every drop moves and wraps round the box: built anew in place, not refit.
   else if (!GFX->updateBottomAccel(e.blas, &geom, 1, true))
   {
      e.blas = NULL;
      return;
   }

   U64 vertexAddress = 0;
   U32 materialBase = mSlots.size();
   if (hitData)
   {
      // Lit as the ground is, from either side (as grass): a streak's own facing is the eye's, which
      // reflections and the sun don't share. The fade is the drop's opacity.
      e.attrs.setSize(capacity * 8 * VertexStride);
      const Point2F uv(0.0f, 0.0f);
      const Point4F tangent(1.0f, 0.0f, 0.0f, 1.0f);
      for (U32 v = 0; v < capacity * 8; v++)
         packHitVertex(e.attrs.address() + v * VertexStride, Point3F(0, 0, 1), uv, tangent,
                       v < count * 8 ? e.opacity[v] : 0.0f);
      vertexAddress = GFX->allocFrameStorage(e.attrs.address(), e.attrs.size());
      if (!vertexAddress)
         return;
      // Rain: clear water, glossy, the sky's colour as it catches it; snow: white and matt.
      const F32 s = mClampF(snow, 0.0f, 1.0f);
      const LinearColorF rain(0.72f, 0.76f, 0.82f), flake(0.9f, 0.91f, 0.93f);
      const LinearColorF color = rain + (flake - rain) * s;
      mSlots.push_back(_addPlainMaterial(color, 0.15f + 0.65f * s, 0.0f,
                                         MatPrecip | MatGroundCover | MatDoubleSided));
   }

   GFXAccelInstance inst;
   inst.transform.identity();
   inst.bottom = e.blas;
   inst.customIndex = objectIndex;
   inst.cullDisable = true;
   // Seen in reflections and by the sun's shadow rays; not point and spot lights' (as grass).
   inst.mask = GFXAccelInstance::MaskAlphaTest | GFXAccelInstance::MaskReflection;
   _pushInstance(inst, e.hit.buffer ? &e.hit : NULL, materialBase, KindMesh, Point2F(0.0f, 0.0f), vertexAddress);
   mStats.precipDrops = count;
}

//-----------------------------------------------------------------------------
// Hit shading tables
//-----------------------------------------------------------------------------

void RTSceneManager::packHitVertex(U8* out, const Point3F& normal, const Point2F& uv, const Point4F& tangent,
                                   F32 fade)
{
   const F32 attrs[5] = { normal.x, normal.y, normal.z, uv.x, uv.y };
   dMemcpy(out, attrs, sizeof(attrs));
   // snorm8: -127..127 for -1..1. w's size is the fade, at least one step
   // so its sign stays.
   const F32 size = mClampF(fade, 1.0f / 127.0f, 1.0f);
   const F32 t[4] = { tangent.x, tangent.y, tangent.z, tangent.w < 0.0f ? -size : size };
   const bool none = tangent.x == 0.0f && tangent.y == 0.0f && tangent.z == 0.0f;
   for (U32 i = 0; i < 4; i++)
      out[20 + i] = none ? 0 : (U8)(S8)mRound(mClampF(t[i], -1.0f, 1.0f) * 127.0f);
}

F32 RTSceneManager::_uvPerMetre(const Vector<Point3F>& positions, const Vector<U32>& indices,
                                const Vector<Point2F>& uvs)
{
   F64 uvArea = 0.0, area = 0.0;
   for (U32 t = 0; t + 2 < indices.size(); t += 3)
   {
      const U32 a = indices[t], b = indices[t + 1], c = indices[t + 2];
      if (a >= positions.size() || b >= positions.size() || c >= positions.size() ||
          a >= uvs.size() || b >= uvs.size() || c >= uvs.size())
         continue;
      area += mCross(positions[b] - positions[a], positions[c] - positions[a]).len();
      const Point2F du = uvs[b] - uvs[a], dv = uvs[c] - uvs[a];
      uvArea += mFabs(du.x * dv.y - du.y * dv.x);
   }
   return area > 1e-8 && uvArea > 1e-12 ? (F32)mSqrt(uvArea / area) : 0.0f;
}

RTSceneManager::HitData RTSceneManager::_makeHitData(const Vector<U32>& indices, const Vector<U32>& triMaterials,
                                                     const Vector<Point3F>& normals, const Vector<Point2F>& uvs,
                                                     const Vector<Point4F>& tangents, const Vector<F32>* fades)
{
   HitData hit;
   const U32 tris = indices.size() / 3;
   if (!tris || triMaterials.size() < tris || normals.size() != uvs.size())
      return hit;

   // Triangles: uint4 (indices, material). Vertices: packHitVertex.
   const U32 triBytes = tris * 16;
   const U32 vertBytes = normals.size() * VertexStride;
   Vector<U8> data;
   data.setSize(triBytes + vertBytes);
   U32* tri = (U32*)data.address();
   for (U32 t = 0; t < tris; t++)
   {
      tri[t * 4 + 0] = indices[t * 3 + 0];
      tri[t * 4 + 1] = indices[t * 3 + 1];
      tri[t * 4 + 2] = indices[t * 3 + 2];
      tri[t * 4 + 3] = triMaterials[t];
   }
   const bool hasTangents = tangents.size() == normals.size();
   const bool hasFades = hasTangents && fades && fades->size() == normals.size();
   for (U32 v = 0; v < normals.size(); v++)
      packHitVertex(data.address() + triBytes + v * VertexStride, normals[v], uvs[v],
                    hasTangents ? tangents[v] : Point4F(0, 0, 0, 0), hasFades ? (*fades)[v] : 1.0f);
   hit.buffer = GFX->createStorageBuffer(data.address(), data.size());
   hit.vertexOffset = triBytes;
   return hit;
}

void RTSceneManager::_pushInstance(const GFXAccelInstance& inst, const HitData* hit, U32 materialBase, U32 kind,
                                   const Point2F& uvScale, U64 vertexAddress)
{
   // Its index in the hit tables, which hold the static TLAS's instances first.
   mInstances.push_back(inst);
   mInstances.last().hitGroupOffset = mGpuInstances.size();
   if (!_wantsHitData())
      return;
   if (mGatheringStatic && hit && hit->buffer)
      mStatic.buffers.push_back(hit->buffer);
   GPUInstance gpu;
   dMemset(&gpu, 0, sizeof(gpu));
   if (hit && hit->buffer)
   {
      const U64 tris = hit->buffer->getAddress();
      const U64 verts = vertexAddress ? vertexAddress : tris + hit->vertexOffset;
      gpu.triangles[0] = (U32)tris;
      gpu.triangles[1] = (U32)(tris >> 32);
      gpu.vertices[0] = (U32)verts;
      gpu.vertices[1] = (U32)(verts >> 32);
   }
   gpu.materialBase = materialBase;
   if (mShapeCoat && materialBase <= SlotMask)
      gpu.materialBase |= mShapeCoat;
   // The second geometry's first triangle, for a mesh split in two.
   gpu.kind = kind | ((hit ? hit->split : 0) << 8);
   Point2F scale = uvScale;
   // A mesh's uvs a metre, in the world: its own over the instance's scale.
   if (scale.x == 0.0f && hit && hit->uvPerMetre > 0.0f)
   {
      const Point3F s = inst.transform.getScale();
      const F32 size = getMax(getMax(mFabs(s.x), mFabs(s.y)), getMax(mFabs(s.z), 1e-4f));
      scale.set(hit->uvPerMetre / size, hit->uvPerMetre / size);
   }
   gpu.uvScale[0] = scale.x;
   gpu.uvScale[1] = scale.y;
   mGpuInstances.push_back(gpu);
}

static void initGpuMaterial(RTSceneManager::GPUMaterial& m)
{
   dMemset(&m, 0, sizeof(m));
   m.baseColor[0] = m.baseColor[1] = m.baseColor[2] = m.baseColor[3] = 1.0f;
   m.roughness = 1.0f;
   m.metalness = 0.0f;
   m.diffuseTex = m.ormTex = m.normalTex = m.glowTex = U32_MAX;
   m.normalStrength = 1.0f;
   m.aoStrength = 1.0f;
   m.skinScatter = 0.0f;
   m.skinMapTex = U32_MAX;
   m.pad[0] = 0;
}
// rtScene.hlsl's rtLoadMaterial and rtLocalShadow.hlsl read them this size apart.
static_assert(sizeof(RTSceneManager::GPUMaterial) == 96, "GPUMaterial must match rtLoadMaterial's stride");

U32 RTSceneManager::_addMaterial(BaseMatInstance* matInst)
{
   if (!matInst)
      return U32_MAX;
   Map<BaseMatInstance*, U32>::Iterator it = mMaterialIndex.find(matInst);
   if (it != mMaterialIndex.end())
      return it->value;

   GPUMaterial m;
   initGpuMaterial(m);
   if (Material* mat = dynamic_cast<Material*>(matInst->getMaterial()))
   {
      const LinearColorF& diffuse = mat->mDiffuse[0];
      m.baseColor[0] = diffuse.red;
      m.baseColor[1] = diffuse.green;
      m.baseColor[2] = diffuse.blue;
      m.baseColor[3] = diffuse.alpha;
      m.roughness = mat->mRoughness[0];
      m.metalness = mat->mMetalness[0];
      m.alphaRef = mat->mAlphaRef / 255.0f;
      m.glowMul = mat->mGlowMul[0];
      m.normalStrength = mat->mNormalStrength[0];
      m.aoStrength = mat->mAOStrength[0];
      if (mat->hasEmissiveColor(0))
      {
         const LinearColorF& e = mat->mEmissiveColor[0];
         const F32 s = mat->mEmissiveStrength[0];
         m.emissive[0] = e.red * s;
         m.emissive[1] = e.green * s;
         m.emissive[2] = e.blue * s;
      }
      m.flags = (mat->mInvertRoughness[0] ? MatInvertRoughness : 0) | (mat->mAlphaTest ? MatAlphaTest : 0) |
                (mat->mGlow[0] ? MatGlow : 0) | (mat->isDoubleSided() ? MatDoubleSided : 0) |
                // As the raster bins it: translucent with blend op None draws as an opaque cut-out (foliage).
                (mat->isTranslucent() ? MatTranslucent : 0);
      // As the deferred SkinScatter feature marks it (hair shading wins).
      if (!mat->mHairShading && mat->mSubSurfaceScatter[0] > 0.0f)
      {
         m.flags |= MatSkin;
         m.skinScatter = mat->mSubSurfaceScatter[0];
      }
      // The weather on it, as the deferred pass picks it (ProcessedDeferredMaterial)
      const FeatureSet& requested = matInst->getRequestedFeatures();
      if (mat->takesSeason(requested) && Con::getBoolVariable("$pref::Weather::seasonColours", true))
         m.flags |= MatSeasonal;
      if (mat->takesSnow(0, requested) && Con::getBoolVariable("$pref::Weather::snowCover", true))
         m.flags |= MatSnow;
   }
   // The textures the material renders with, once it has been processed.
   if (MatInstance* inst = dynamic_cast<MatInstance*>(matInst))
   {
      if (ProcessedMaterial* pm = inst->getProcessedMaterial())
      {
         GFXTextureObject* diffuse = pm->getStageTexture(0, MFT_DiffuseMap);
         m.diffuseTex = GFX->getBindlessIndex(diffuse);
         // The alpha test passes where baseColor.a * texture alpha >= alphaRef.
         if (m.flags & MatAlphaTest)
            mStats.alphaTested++;
         if ((m.flags & MatAlphaTest) && diffuse && m.baseColor[3] > 0.0f)
         {
            if (const AlphaMask* mask = _alphaMask(diffuse, m.alphaRef / m.baseColor[3]))
            {
               const U64 address = mask->buffer->getAddress();
               m.maskAddress[0] = (U32)address;
               m.maskAddress[1] = (U32)(address >> 32);
               m.maskSize = mask->size;
               mStats.maskedMaterials++;
            }
         }
         m.ormTex = GFX->getBindlessIndex(pm->getStageTexture(0, MFT_OrmMap));
         GFXTextureObject* normalMap = pm->getStageTexture(0, MFT_NormalMap);
         m.normalTex = GFX->getBindlessIndex(normalMap);
         // As ProcessedShaderMaterial picks the normal map's channels.
         if (normalMap && !normalMap->mHasTransparency)
            m.flags |= normalMap->mFormat == GFXFormatBC3 ? MatNormalBC3 :
                       normalMap->mFormat == GFXFormatBC5 ? MatNormalBC5 : 0;
         m.glowTex = GFX->getBindlessIndex(pm->getStageTexture(0, MFT_GlowMap));
         if (m.flags & MatSkin)
            m.skinMapTex = GFX->getBindlessIndex(pm->getStageTexture(0, MFT_SkinScatterMap));
      }
   }
   const U32 index = mGpuMaterials.size();
   mGpuMaterials.push_back(m);
   mMaterialIndex.insert(matInst, index);
   MaterialKey key;
   key.material = matInst;
   mMaterialKeys.push_back(key);
   return index;
}

static U32 floorLog2(U32 v)
{
   U32 l = 0;
   while ((2u << l) <= v)
      l++;
   return l;
}

const RTSceneManager::AlphaMask* RTSceneManager::_alphaMask(GFXTextureObject* texture, F32 threshold)
{
   if (smAlphaMaskSize <= 0 || mMaskShaderFailed || !texture || texture->getWidth() < 1 || texture->getHeight() < 1)
      return NULL;
   // Pointers leave the top 16 bits free for the threshold.
   const U16 quantized = (U16)(mClampF(threshold, 0.0f, 1.0f) * 65535.0f + 0.5f);
   const U64 key = ((U64)(uintptr_t)texture & 0x0000FFFFFFFFFFFFull) | ((U64)quantized << 48);
   Map<U64, AlphaMask>::Iterator it = mAlphaMasks.find(key);
   if (it != mAlphaMasks.end())
   {
      it->value.lastUsedFrame = mFrame;
      return it->value.baked ? &it->value : NULL;
   }

   const U32 maxLog = floorLog2((U32)getMax(smAlphaMaskSize, 32));
   const U32 w = getMax(getMin(floorLog2(texture->getWidth()), maxLog), 3u);
   const U32 h = getMax(getMin(floorLog2(texture->getHeight()), maxLog), 2u);
   static Vector<U8> zeros;
   zeros.setSize((1u << (w + h)) / 8);
   dMemset(zeros.address(), 0, zeros.size());
   AlphaMask mask;
   mask.buffer = GFX->createStorageBuffer(zeros.address(), zeros.size());
   if (!mask.buffer)
      return NULL;
   mask.texture = texture;
   mask.size = w | (h << 8);
   mask.threshold = threshold;
   mask.lastUsedFrame = mFrame;
   mAlphaMasks.insert(key, mask);
   mMasksToBake.push_back(key);
   return NULL;
}

bool RTSceneManager::_initMaskShader()
{
   if (mMaskShader)
      return true;
   if (mMaskShaderFailed)
      return false;
   ShaderData* data = NULL;
   if (Sim::findObject("RTAlphaMaskShader", data))
      mMaskShader = data->getShader();
   if (!mMaskShader || !mMaskShader->isComputeShader())
   {
      Con::errorf("RTSceneManager - RTAlphaMaskShader didn't compile as a compute shader; alpha tests sample textures");
      mMaskShader = NULL;
      mMaskShaderFailed = true;
      return false;
   }
   mMaskConsts = mMaskShader->allocConstBuffer();
   GFXStateBlockDesc desc;
   desc.samplersDefined = true;
   desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
   mMaskState = GFX->createStateBlock(desc);
   return true;
}

void RTSceneManager::_bakeAlphaMasks()
{
   PROFILE_SCOPE(RTSceneManager_bakeAlphaMasks);
   // Masks unused for a while go, with their hold on the texture.
   if ((mFrame & 63) == 0)
   {
      for (Map<U64, AlphaMask>::Iterator it = mAlphaMasks.begin(); it != mAlphaMasks.end();)
      {
         Map<U64, AlphaMask>::Iterator next = it;
         ++next;
         if (mFrame - it->value.lastUsedFrame > 600)
         {
            if (it->value.baked)
               mStats.alphaMasks--;
            mAlphaMasks.erase(it);
         }
         it = next;
      }
   }
   if (mMasksToBake.empty())
      return;
   if (!_initMaskShader())
   {
      mMasksToBake.clear();
      mAlphaMasks.clear();
      return;
   }

   GFX->setStateBlock(mMaskState);
   GFX->setShader(mMaskShader);
   GFXShaderConstHandle* addressConst = mMaskShader->getShaderConstHandle("$maskAddress");
   GFXShaderConstHandle* sizeConst = mMaskShader->getShaderConstHandle("$maskSize");
   GFXShaderConstHandle* thresholdConst = mMaskShader->getShaderConstHandle("$maskThreshold");
   GFXShaderConstHandle* mipConst = mMaskShader->getShaderConstHandle("$maskMip");
   bool baked = false;
   for (U32 i = 0; i < mMasksToBake.size(); i++)
   {
      Map<U64, AlphaMask>::Iterator it = mAlphaMasks.find(mMasksToBake[i]);
      if (it == mAlphaMasks.end())
         continue;
      AlphaMask& mask = it->value;
      const U32 w = 1u << (mask.size & 0xFF), h = 1u << (mask.size >> 8);
      const U64 address = mask.buffer->getAddress();
      mMaskConsts->setSafe(addressConst, Point2I((S32)(U32)address, (S32)(U32)(address >> 32)));
      mMaskConsts->setSafe(sizeConst, Point2I(w, h));
      mMaskConsts->setSafe(thresholdConst, mask.threshold);
      // The top mip: lower ones blur the alpha and shrink the cut-out.
      mMaskConsts->setSafe(mipConst, 0.0f);
      GFX->setShaderConstBuffer(mMaskConsts);
      GFX->setTexture(0, mask.texture);
      GFX->dispatch((w * h / 32 + 63) / 64, 1, 1);
      mask.baked = true;
      baked = true;
      mStats.alphaMasks++;
   }
   mMasksToBake.clear();
   GFX->setTexture(0, NULL);
   if (baked)
      GFX->storageBufferBarrier();
}

U32 RTSceneManager::_addTextureMaterial(GFXTextureObject* diffuse, U64 terrainDetail)
{
   Map<GFXTextureObject*, U32>::Iterator it = mTextureMaterialIndex.find(diffuse);
   if (it != mTextureMaterialIndex.end())
   {
      // A terrain's detail buffer may have been rebuilt since.
      if (terrainDetail)
      {
         GPUMaterial& m = mGpuMaterials[it->value];
         m.flags |= MatTerrain;
         m.maskAddress[0] = (U32)terrainDetail;
         m.maskAddress[1] = (U32)(terrainDetail >> 32);
      }
      return it->value;
   }
   GPUMaterial m;
   initGpuMaterial(m);
   m.diffuseTex = GFX->getBindlessIndex(diffuse);
   if (terrainDetail)
   {
      m.flags |= MatTerrain;
      m.maskAddress[0] = (U32)terrainDetail;
      m.maskAddress[1] = (U32)(terrainDetail >> 32);
   }
   const U32 index = mGpuMaterials.size();
   mGpuMaterials.push_back(m);
   mTextureMaterialIndex.insert(diffuse, index);
   MaterialKey key;
   key.texture = diffuse;
   mMaterialKeys.push_back(key);
   return index;
}

U32 RTSceneManager::_addPlainMaterial(const LinearColorF& color, F32 roughness, F32 metalness, U32 flags)
{
   GPUMaterial m;
   initGpuMaterial(m);
   m.baseColor[0] = color.red;
   m.baseColor[1] = color.green;
   m.baseColor[2] = color.blue;
   m.baseColor[3] = 1.0f;
   m.roughness = mClampF(roughness, 0.0f, 1.0f);
   m.metalness = mClampF(metalness, 0.0f, 1.0f);
   m.flags = flags;
   const U32 index = mGpuMaterials.size();
   mGpuMaterials.push_back(m);
   // Not kept by the static scene, which holds no hair.
   mMaterialKeys.push_back(MaterialKey());
   return index;
}

void RTSceneManager::_uploadHitTables()
{
   mHitTables = HitTables();
   const U32 staticCount = mStatic.valid ? mStatic.instances.size() : 0;
   if (!_wantsHitData() || mGpuInstances.empty() || mGpuInstances.size() != staticCount + mInstances.size())
      return;
   // An empty table still gets an address, so the shader's reads stay in bounds.
   const U32 noMaterial = 0;
   mHitTables.instances = GFX->allocFrameStorage(mGpuInstances.address(), mGpuInstances.memSize());
   mHitTables.slots = mSlots.empty() ? GFX->allocFrameStorage(&noMaterial, sizeof(U32))
                                     : GFX->allocFrameStorage(mSlots.address(), mSlots.memSize());
   GPUMaterial fallback;
   initGpuMaterial(fallback);
   mHitTables.materials = mGpuMaterials.empty() ? GFX->allocFrameStorage(&fallback, sizeof(fallback))
                                                : GFX->allocFrameStorage(mGpuMaterials.address(), mGpuMaterials.memSize());
   if (!mObjectMotion.empty())
      mHitTables.objectMotion = GFX->allocFrameStorage(mObjectMotion.address(), mObjectMotion.memSize());
   if (!mMovingBoxes.empty() && mMovingObjects <= MaxMovingBoxes)
      mHitTables.movingBoxes = GFX->allocFrameStorage(mMovingBoxes.address(), mMovingBoxes.memSize());
   if (!mHitTables.instances || !mHitTables.slots || !mHitTables.materials ||
       (!mObjectMotion.empty() && !mHitTables.objectMotion))
   {
      mHitTables = HitTables();
      return;
   }
   mHitTables.instanceCount = mGpuInstances.size();
   mHitTables.slotCount = mSlots.size();
   mHitTables.materialCount = mGpuMaterials.size();
   mHitTables.objectCount = mObjectMotion.size() / 12;
   if (mMovingObjects > MaxMovingBoxes)
      mHitTables.movingCount = -1;
   else if (mHitTables.movingBoxes)
      mHitTables.movingCount = mMovingBoxes.size() / 8;
}

static void setAddressConst(GFXShader* shader, GFXShaderConstBuffer* consts, const char* name, U64 address)
{
   consts->setSafe(shader->getShaderConstHandle(name), Point2I((S32)(U32)address, (S32)(U32)(address >> 32)));
}

bool RTSceneManager::setHitTableConsts(GFXShader* shader, GFXShaderConstBuffer* consts) const
{
   const bool valid = mHitTables.instances != 0;
   setAddressConst(shader, consts, "$rtInstances", mHitTables.instances);
   setAddressConst(shader, consts, "$rtMaterialSlots", mHitTables.slots);
   setAddressConst(shader, consts, "$rtMaterials", mHitTables.materials);
   setAddressConst(shader, consts, "$rtObjectMotion", mHitTables.objectMotion);
   consts->setSafe(shader->getShaderConstHandle("$rtObjectCount"), (S32)mHitTables.objectCount);
   setAddressConst(shader, consts, "$rtMovingBoxes", mHitTables.movingBoxes);
   consts->setSafe(shader->getShaderConstHandle("$rtMovingCount"), mHitTables.movingCount);
   consts->setSafe(shader->getShaderConstHandle("$rtInstanceCount"), (S32)mHitTables.instanceCount);
   consts->setSafe(shader->getShaderConstHandle("$rtSlotCount"), (S32)mHitTables.slotCount);
   consts->setSafe(shader->getShaderConstHandle("$rtMaterialCount"), (S32)mHitTables.materialCount);
   consts->setSafe(shader->getShaderConstHandle("$rtTablesValid"), (S32)valid);
   // The weather, as the raster's surfaces have it (rtScene.hlsl's rtWeatherSurface)
   const WeatherState* ws = WeatherState::getClient();
   const Point2F cover = ws ? ws->getSnowCover() : Point2F::Zero;
   consts->setSafe(shader->getShaderConstHandle("$rtWeather"),
                   Point4F(MATMGR->getDampnessClamped(), ws ? ws->getWetness() : 0.0f, cover.x, cover.y));
   // The season's colours (vegetation's and the terrain's green), unless they're off
   consts->setSafe(shader->getShaderConstHandle("$rtSeason"),
                   ws && Con::getBoolVariable("$pref::Weather::seasonColours", true) ? ws->getSeasonTint() : Point4F::Zero);
   return valid;
}

//-----------------------------------------------------------------------------
// Console
//-----------------------------------------------------------------------------

DefineEngineFunction( getRTStats, String, (), ,
   "Ray tracing scene and acceleration structure statistics, as tab-separated name value pairs.\n"
   "@ingroup Rendering" )
{
   if (!GFX)
      return String();
   const GFXDevice::AccelStats& accel = GFX->getAccelStats();
   RTSceneManager::Stats scene;
   if (RTSceneManager::isActive())
      scene = RTSceneManager::get()->getStats();
   return String::ToString(
      "active\t%d\tobjects\t%u\tinstances\t%u\tmeshBlas\t%u\tterrainBlas\t%u\tskinnedBlas\t%u\tskinUpdates\t%u\tgpuSkins\t%u\t"
      "pendingBuilds\t%u\tmovingObjects\t%u\ttriangles\t%llu\tterrainSlopeTriangles\t%llu/%llu/%llu/%llu\t"
      "terrainLevelCells\t%u/%u/%u/%u\t"
      "blasCount\t%u\tblasMB\t%.2f\ttlasMB\t%.2f\tscratchMB\t%.2f\tcompactionSavedMB\t%.2f\t"
      "blasBuilds\t%u\tbuildGpuMs\t%.3f\tbuildCpuMs\t%.3f\talphaMasks\t%u\talphaTested\t%u\tmaskedMaterials\t%u\t"
      "updateMs\t%.3f\tstaticInstances\t%u\tstaticObjects\t%u\tstaticRebuilds\t%u\tstaticBuildMs\t%.3f\t"
      "farInstances\t%u\tposedSelf\t%u\tposeDriftMm\t%.3f\tprecipDrops\t%u",
      RTSceneManager::isActive(), scene.objects, scene.instances, scene.meshBlas, scene.terrainBlas, scene.skinnedBlas,
      scene.skinUpdates, scene.gpuSkins, scene.pendingBuilds, scene.movingObjects,
      (unsigned long long)scene.triangles, (unsigned long long)scene.terrainSlopeClass[0],
      (unsigned long long)scene.terrainSlopeClass[1], (unsigned long long)scene.terrainSlopeClass[2],
      (unsigned long long)scene.terrainSlopeClass[3], scene.terrainLevelTiles[0], scene.terrainLevelTiles[1],
      scene.terrainLevelTiles[2], scene.terrainLevelTiles[3], accel.bottomCount, accel.bottomBytes / 1048576.0, accel.topBytes / 1048576.0,
      accel.scratchBytes / 1048576.0, accel.compactionSaved / 1048576.0, accel.bottomBuildsLastFrame,
      accel.buildGpuMsLastFrame, accel.buildCpuMsLastFrame, scene.alphaMasks, scene.alphaTested, scene.maskedMaterials,
      scene.updateMs, scene.staticInstances, scene.staticObjects, scene.staticRebuilds, scene.staticBuildMs,
      scene.farInstances, scene.posedSelf, scene.poseDrift * 1000.0f, scene.precipDrops);
}

DefineEngineFunction( getRTInstanceObject, S32, (S32 customIndex), ,
   "The scene object behind a ray tracing instance index (the debug view's colours).\n"
   "@ingroup Rendering" )
{
   return RTSceneManager::isActive() ? (S32)RTSceneManager::get()->getInstanceObject((U32)customIndex) : 0;
}

DefineEngineFunction( clearRTScene, void, (), ,
   "Drops every ray tracing acceleration structure; they are rebuilt as needed.\n"
   "@ingroup Rendering" )
{
   if (RTSceneManager::isActive())
      RTSceneManager::get()->clear();
}

DefineEngineFunction( isRayTracingSupported, bool, (), ,
   "True if the graphics device can build acceleration structures and trace rays "
   "(Vulkan, D3D12 or Metal on hardware with ray tracing; D3D11 and OpenGL never).\n"
   "@ingroup Rendering" )
{
   return GFX && GFX->getRayTracingCaps().accelerationStructures && GFX->getRayTracingCaps().rayQuery;
}

DefineEngineFunction( rtRebuildStaticScene, void, (), ,
   "Gathers the static part of the ray tracing scene again next frame, for changes it doesn't notice by "
   "itself (forest item datablocks, a shape's mesh visibility).\n"
   "@ingroup Rendering" )
{
   if (RTSceneManager::isActive())
      RTSceneManager::get()->invalidateStatic();
}
