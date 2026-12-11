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
#include "ts/tsDualQuat.h"

#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneContainer.h"
#include "ts/tsShapeInstance.h"
#include "ts/tsMesh.h"
#include "T3D/tsStatic.h"
#include "T3D/shapeBase.h"
#include "T3D/groundPlane.h"
#include "terrain/terrData.h"
#include "forest/forest.h"
#include "forest/forestDataFile.h"
#include "forest/ts/tsForestItemData.h"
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
S32 RTSceneManager::smSkinRebuildInterval = 30;
S32 RTSceneManager::smTerrainStep = 1;
bool RTSceneManager::smTerrainSlopeCull = true;
bool RTSceneManager::smGpuSkinning = true;
S32 RTSceneManager::smTerrainCell = 32;
F32 RTSceneManager::smTerrainLodDistance = 64.0f;
S32 RTSceneManager::smAlphaMaskSize = 512;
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
         "Ray tracing master switch (Vulkan devices with acceleration structures only).\n"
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
      Con::addVariable( "$pref::Video::RT::skinRebuildInterval", TypeS32, &RTSceneManager::smSkinRebuildInterval,
         "Refits of a skinned mesh's acceleration structure between full rebuilds; refits get slower "
         "to trace as the pose strays from the one built.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::gpuSkinning", TypeBool, &RTSceneManager::smGpuSkinning,
         "Skin the ray traced copies of skinned meshes with a compute shader (RTSkinShader) that writes the "
         "positions their acceleration structures are built from, instead of on the CPU.\n"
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
         "the texture. 0 samples the texture.\n"
         "@ingroup Rendering" );

      // Listens from the start; it does nothing until RT is switched on.
      RTSceneManager::get();
   }

   MODULE_SHUTDOWN
   {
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
     mMovingObjects(0)
{
   SceneManager::getPreRenderSignal().notify(this, &RTSceneManager::_onPreRender);
   GFXDevice::getDeviceEventSignal().notify(this, &RTSceneManager::_onDeviceEvent);
   TSMesh::getDestroySignal().notify(this, &RTSceneManager::_onMeshDestroyed);
   TerrainBlock::smUpdateSignal.notify(this, &RTSceneManager::_onTerrainUpdate);
}

RTSceneManager::~RTSceneManager()
{
   SceneManager::getPreRenderSignal().remove(this, &RTSceneManager::_onPreRender);
   GFXDevice::getDeviceEventSignal().remove(this, &RTSceneManager::_onDeviceEvent);
   TSMesh::getDestroySignal().remove(this, &RTSceneManager::_onMeshDestroyed);
   TerrainBlock::smUpdateSignal.remove(this, &RTSceneManager::_onTerrainUpdate);
   clear();
}

void RTSceneManager::clear()
{
   if (GFX)
      GFX->setAccelStructure(0, NULL);
   mMeshes.clear();
   mTerrains.clear();
   mSkins.clear();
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
   mSkinInputs.clear();
   mSkinShader = NULL;
   mSkinConsts = NULL;
   mSkinShaderFailed = false;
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
   mMeshes.erase(mesh);
   mSkinInputs.erase(mesh);
   for (Map<TSShapeInstance*, SkinMeshes>::Iterator it = mSkins.begin(); it != mSkins.end(); ++it)
      it->value.erase(mesh);
}

void RTSceneManager::_onTerrainUpdate(U32 flags, TerrainBlock* terrain, const Point2I& min, const Point2I& max)
{
   if (!(flags & (TerrainBlock::HeightmapUpdate | TerrainBlock::EmptyUpdate)))
      return;
   Map<SimObjectId, TerrainEntry>::Iterator it = mTerrains.find(terrain->getId());
   if (it == mTerrains.end())
      return;
   TerrainEntry& entry = it->value;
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
   mObjectTransforms.clear();
   mStats.instances = mStats.objects = mStats.pendingBuilds = mStats.skinUpdates = mStats.gpuSkins = 0;
   mStats.alphaTested = mStats.maskedMaterials = 0;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   const bool hitData = caps.bufferDeviceAddress && caps.int64;
   if (hitData != mHitDataSupported)
   {
      // Structures built without hit data are of no use to hit shading.
      mMeshes.clear();
      mTerrains.clear();
      mSkins.clear();
      mHitDataSupported = hitData;
   }

   const Point3F camera = state->getCameraPosition();
   const F32 radius = getMax(smRadius, 1.0f);
   Box3F box(camera - Point3F(radius, radius, radius), camera + Point3F(radius, radius, radius));

   Vector<SceneObject*> found;
   scene->getContainer()->findObjectList(box, 0xFFFFFFFF, &found);

   for (U32 i = 0; i < found.size(); i++)
   {
      SceneObject* obj = found[i];
      if (obj->isHidden() || !obj->isClientObject())
         continue;
      const U32 before = mInstances.size();
      const U32 objectIndex = mInstanceObjects.size();
      mObjectGeometryBox = Box3F::Invalid;

      if (TSStatic* ts = dynamic_cast<TSStatic*>(obj))
         _addShape(obj, ts->getShapeInstance(), objectIndex);
      else if (ShapeBase* sb = dynamic_cast<ShapeBase*>(obj))
         _addShape(obj, sb->getShapeInstance(), objectIndex);
      else if (TerrainBlock* terrain = dynamic_cast<TerrainBlock*>(obj))
         _addTerrain(terrain, camera, objectIndex);
      else if (dynamic_cast<GroundPlane*>(obj))
         _addGroundPlane(obj, camera, objectIndex);
      else if (Forest* forest = dynamic_cast<Forest*>(obj))
         _addForest(forest, box, camera, radius, objectIndex);

      if (mInstances.size() > before)
      {
         mInstanceObjects.push_back(obj->getId());
         mStats.objects++;
         _addObjectMotion(obj);
      }
   }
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

   if (!mTop)
      mTop = GFX->createTopAccel();
   if (!mTop)
      return;
   GFX->buildTopAccel(mTop, mInstances.address(), mInstances.size());
   GFX->setAccelStructure(0, mTop);
   _bakeAlphaMasks();
   _uploadHitTables();

   mStats.instances = mInstances.size();
   mStats.movingObjects = mMovingObjects;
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
   bool moved = false;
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
   }
   mObjectTransforms.insert(obj->getId(), objToWorld);
   const F32* m = motion;
   const U32 objectIndex = mObjectMotion.size() / 12;
   for (U32 i = 0; i < 12; i++)
      mObjectMotion.push_back(m[i]);

   // The denoisers look for the object under a pixel only inside the boxes of objects that moved.
   if (!moved)
      return;
   mMovingObjects++;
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

//-----------------------------------------------------------------------------
// Shapes
//-----------------------------------------------------------------------------

void RTSceneManager::_addShape(SceneObject* obj, TSShapeInstance* shape, U32 objectIndex)
{
   if (!shape || !shape->getShape())
      return;
   MatrixF objToWorld = obj->getRenderTransform();
   objToWorld.scale(obj->getScale());
   _addShapeInstance(objToWorld, shape, _addShapeMaterials(shape), objectIndex);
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

void RTSceneManager::_addForest(Forest* forest, const Box3F& box, const Point3F& camera, F32 radius,
                                U32 objectIndex)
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
      if (!itemData || (item.getPosition() - camera).lenSquared() > radiusSq)
         continue;
      TSShapeInstance* shape = itemData->getShapeInstance();
      if (!shape || !shape->getShape())
         continue;
      Map<ForestItemData*, U32>::Iterator it = shapeSlots.find(itemData);
      if (it == shapeSlots.end())
         it = shapeSlots.insert(itemData, _addShapeMaterials(shape));

      // As TSForestItemData::render places it.
      MatrixF objToWorld = item.getTransform();
      objToWorld.scale(item.getScale());
      _addShapeInstance(objToWorld, shape, it->value, objectIndex);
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
                                       U32 objectIndex)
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
   dl = mClamp(smLodDrop, 0, visibleCount - 1);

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
      _pushInstance(inst, &entry->hit, materialBase, KindMesh);
   }
}

static bool isAlphaTested(TSMaterialList* materials, U32 slot)
{
   if (!materials || slot >= materials->size())
      return false;
   BaseMatInstance* inst = materials->getMaterialInst(slot);
   Material* mat = inst ? dynamic_cast<Material*>(inst->getMaterial()) : NULL;
   return mat && mat->mAlphaTest;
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
      Point3F p, n, tan;
      // dual quaternion skinning, as the renderer does it for this shape (TSShape::setDualQuatSkinning)
      static Vector<TSDualQuat> dualQuats;
      const bool dualQuat = mesh->usesDualQuatSkinning();
      if (dualQuat)
      {
         dualQuats.setSize(bones.size());
         for (U32 b = 0; b < bones.size(); b++)
            dualQuats[b].set(bones[b]);
      }
      for (U32 i = 0; dualQuat && i < batch.vertexBatchOperations.size(); i++)
      {
         const TSSkinMesh::BatchData::BatchedVertex& bv = batch.vertexBatchOperations[i];
         const U32 v = bv.vertexIndex;
         if (v >= vertCount)
            continue;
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
      }
      for (U32 i = 0; !dualQuat && i < batch.vertexBatchOperations.size(); i++)
      {
         const TSSkinMesh::BatchData::BatchedVertex& bv = batch.vertexBatchOperations[i];
         const U32 v = bv.vertexIndex;
         if (v >= vertCount)
            continue;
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
   if (mSkinShader)
      return true;
   if (mSkinShaderFailed)
      return false;
   mSkinShaderFailed = true;
   if (!GFX->supportsCompute() || !GFX->getRayTracingCaps().bufferDeviceAddress)
      return false;
   ShaderData* data = NULL;
   if (Sim::findObject("RTSkinShader", data))
      mSkinShader = data->getShader();
   if (!mSkinShader || !mSkinShader->isComputeShader())
   {
      Con::errorf("RTSceneManager - RTSkinShader didn't compile as a compute shader; skinned meshes are skinned on the CPU");
      mSkinShader = NULL;
      return false;
   }
   mSkinConsts = mSkinShader->allocConstBuffer();
   mSkinShaderFailed = false;
   return true;
}

static Point2I addressConst(U64 address)
{
   return Point2I((S32)(U32)address, (S32)(U32)(address >> 32));
}

bool RTSceneManager::_gpuSkin(SkinEntry& entry, TSSkinMesh* mesh, const Vector<MatrixF>& bones,
                              const Vector<Point3F>* restVerts, const Vector<Point3F>* restNorms)
{
   PROFILE_SCOPE(RTSceneManager_gpuSkin);
   const TSSkinMesh::BatchData& batch = mesh->batchData;
   const U32 vertCount = batch.initialVerts.size();
   if (!vertCount || entry.restTangents.size() != vertCount || entry.uvs.size() != vertCount ||
       batch.initialNorms.size() != vertCount)
      return false;

   // The rest pose and the influences, once for the mesh.
   Map<TSMesh*, SkinInput>::Iterator found = mSkinInputs.find(mesh);
   if (found == mSkinInputs.end())
   {
      found = mSkinInputs.insert(mesh, SkinInput());
      SkinInput& input = found->value;
      Vector<U32> header;
      header.setSize(vertCount * 2);
      dMemset(header.address(), 0, header.memSize());
      Vector<U32> influences;
      for (U32 i = 0; i < batch.vertexBatchOperations.size(); i++)
      {
         const TSSkinMesh::BatchData::BatchedVertex& bv = batch.vertexBatchOperations[i];
         if (bv.vertexIndex < 0 || (U32)bv.vertexIndex >= vertCount)
            continue;
         header[bv.vertexIndex * 2] = influences.size() / 2;
         U32 count = 0;
         for (S32 t = 0; t < bv.transformCount; t++)
         {
            const TSSkinMesh::BatchData::TransformOp& op = bv.transform[t];
            if (op.transformIndex < 0 || op.transformIndex >= bones.size())
               continue;
            influences.push_back((U32)op.transformIndex);
            U32 w;
            dMemcpy(&w, &op.weight, sizeof(w));
            influences.push_back(w);
            count++;
         }
         header[bv.vertexIndex * 2 + 1] = count;
      }
      input.headerOffset = vertCount * 48;
      input.influenceOffset = input.headerOffset + header.memSize();
      Vector<U8> data;
      data.setSize(input.influenceOffset + getMax(influences.memSize(), (dsize_t)8));
      dMemset(data.address(), 0, data.size());
      for (U32 v = 0; v < vertCount; v++)
      {
         F32* rec = (F32*)(data.address() + v * 48);
         const Point3F& p = batch.initialVerts[v];
         const Point3F& n = batch.initialNorms[v];
         const Point4F& t = entry.restTangents[v];
         const Point2F& uv = entry.uvs[v];
         const F32 values[12] = { p.x, p.y, p.z, n.x, n.y, n.z, t.x, t.y, t.z, t.w, uv.x, uv.y };
         dMemcpy(rec, values, sizeof(values));
      }
      dMemcpy(data.address() + input.headerOffset, header.address(), header.memSize());
      if (!influences.empty())
         dMemcpy(data.address() + input.influenceOffset, influences.address(), influences.memSize());
      input.buffer = GFX->createStorageBuffer(data.address(), data.size());
   }
   const SkinInput& input = found->value;
   if (!input.buffer)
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

   // This frame's bones (the rows of each matrix, or dual quaternions packed as the vertex shaders take them),
   // and the morphed rest pose.
   static Vector<F32> boneData;
   boneData.setSize(getMax(bones.size(), 1) * 12);
   const bool dualQuat = mesh->usesDualQuatSkinning();
   for (U32 b = 0; b < bones.size(); b++)
   {
      MatrixF m = bones[b];
      if (dualQuat)
      {
         TSDualQuat dq;
         dq.set(bones[b]);
         dq.pack(m);
      }
      dMemcpy(boneData.address() + b * 12, (const F32*)m, 12 * sizeof(F32));
   }
   const U64 boneAddress = GFX->allocFrameStorage(boneData.address(), boneData.memSize());
   U64 restAddress = 0;
   if (restVerts && restNorms && restVerts->size() == vertCount && restNorms->size() == vertCount)
   {
      static Vector<F32> rest;
      rest.setSize(vertCount * 6);
      for (U32 v = 0; v < vertCount; v++)
      {
         const Point3F& p = (*restVerts)[v];
         const Point3F& n = (*restNorms)[v];
         F32* r = rest.address() + v * 6;
         r[0] = p.x; r[1] = p.y; r[2] = p.z; r[3] = n.x; r[4] = n.y; r[5] = n.z;
      }
      restAddress = GFX->allocFrameStorage(rest.address(), rest.memSize());
      if (!restAddress)
         return false;
   }
   if (!boneAddress)
      return false;

   // Rays of earlier work may still read the hit vertices being rewritten.
   if (mSkinWriteFrame != mFrame + 1)
   {
      GFX->storageBufferWriteBarrier();
      mSkinWriteFrame = mFrame + 1;
   }
   GFX->setShader(mSkinShader);
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinInput"), addressConst(input.buffer->getAddress()));
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinRest"), addressConst(restAddress));
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinBones"), addressConst(boneAddress));
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinOutput"), addressConst(entry.gpuOutput->getAddress()));
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinLayout"),
                        Point4I(vertCount, input.headerOffset, input.influenceOffset, entry.gpuAttrOffset));
   mSkinConsts->setSafe(mSkinShader->getShaderConstHandle("$skinDualQuat"), dualQuat ? 1 : 0);
   GFX->setShaderConstBuffer(mSkinConsts);
   GFX->dispatch((vertCount + 63) / 64, 1, 1);
   // the positions, for the structure's build, and the hit vertices, for rays
   GFX->storageBufferBarrier();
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

   // One material: the layers blended into the base texture.
   const U32 materialBase = mSlots.size();
   if (_wantsHitData())
      mSlots.push_back(_addTextureMaterial(terrain->getBaseTexture()));

   const MatrixF& xfm = terrain->getRenderTransform();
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
         _pushInstance(inst, &tile.hit, materialBase, KindMesh);
      }
   }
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

//-----------------------------------------------------------------------------
// Hit shading tables
//-----------------------------------------------------------------------------

void RTSceneManager::packHitVertex(U8* out, const Point3F& normal, const Point2F& uv, const Point4F& tangent)
{
   const F32 attrs[5] = { normal.x, normal.y, normal.z, uv.x, uv.y };
   dMemcpy(out, attrs, sizeof(attrs));
   // snorm8: -127..127 for -1..1.
   const F32 t[4] = { tangent.x, tangent.y, tangent.z, tangent.w < 0.0f ? -1.0f : 1.0f };
   const bool none = tangent.x == 0.0f && tangent.y == 0.0f && tangent.z == 0.0f;
   for (U32 i = 0; i < 4; i++)
      out[20 + i] = none ? 0 : (U8)(S8)mRound(mClampF(t[i], -1.0f, 1.0f) * 127.0f);
}

RTSceneManager::HitData RTSceneManager::_makeHitData(const Vector<U32>& indices, const Vector<U32>& triMaterials,
                                                     const Vector<Point3F>& normals, const Vector<Point2F>& uvs,
                                                     const Vector<Point4F>& tangents)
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
   for (U32 v = 0; v < normals.size(); v++)
      packHitVertex(data.address() + triBytes + v * VertexStride, normals[v], uvs[v],
                    hasTangents ? tangents[v] : Point4F(0, 0, 0, 0));
   hit.buffer = GFX->createStorageBuffer(data.address(), data.size());
   hit.vertexOffset = triBytes;
   return hit;
}

void RTSceneManager::_pushInstance(const GFXAccelInstance& inst, const HitData* hit, U32 materialBase, U32 kind,
                                   const Point2F& uvScale, U64 vertexAddress)
{
   mInstances.push_back(inst);
   if (!_wantsHitData())
      return;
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
   // The second geometry's first triangle, for a mesh split in two.
   gpu.kind = kind | ((hit ? hit->split : 0) << 8);
   gpu.uvScale[0] = uvScale.x;
   gpu.uvScale[1] = uvScale.y;
   mGpuInstances.push_back(gpu);
}

static void initGpuMaterial(RTSceneManager::GPUMaterial& m)
{
   dMemset(&m, 0, sizeof(m));
   m.baseColor[0] = m.baseColor[1] = m.baseColor[2] = m.baseColor[3] = 1.0f;
   m.roughness = 1.0f;
   m.metalness = 0.0f;
   m.diffuseTex = m.ormTex = m.normalTex = m.glowTex = U32_MAX;
}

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
      m.flags = (mat->mInvertRoughness[0] ? MatInvertRoughness : 0) | (mat->mAlphaTest ? MatAlphaTest : 0) |
                (mat->mGlow[0] ? MatGlow : 0) | (mat->mTranslucent ? MatTranslucent : 0);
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
      }
   }
   const U32 index = mGpuMaterials.size();
   mGpuMaterials.push_back(m);
   mMaterialIndex.insert(matInst, index);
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
      // The top mip at each cell's middle: lower mips blur the alpha and
      // shrink the cut-out.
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

U32 RTSceneManager::_addTextureMaterial(GFXTextureObject* diffuse)
{
   Map<GFXTextureObject*, U32>::Iterator it = mTextureMaterialIndex.find(diffuse);
   if (it != mTextureMaterialIndex.end())
      return it->value;
   GPUMaterial m;
   initGpuMaterial(m);
   m.diffuseTex = GFX->getBindlessIndex(diffuse);
   const U32 index = mGpuMaterials.size();
   mGpuMaterials.push_back(m);
   mTextureMaterialIndex.insert(diffuse, index);
   return index;
}

void RTSceneManager::_uploadHitTables()
{
   mHitTables = HitTables();
   if (!_wantsHitData() || mGpuInstances.empty() || mGpuInstances.size() != mInstances.size())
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
      "blasBuilds\t%u\tbuildGpuMs\t%.3f\tbuildCpuMs\t%.3f\talphaMasks\t%u\talphaTested\t%u\tmaskedMaterials\t%u",
      RTSceneManager::isActive(), scene.objects, scene.instances, scene.meshBlas, scene.terrainBlas, scene.skinnedBlas,
      scene.skinUpdates, scene.gpuSkins, scene.pendingBuilds, scene.movingObjects,
      (unsigned long long)scene.triangles, (unsigned long long)scene.terrainSlopeClass[0],
      (unsigned long long)scene.terrainSlopeClass[1], (unsigned long long)scene.terrainSlopeClass[2],
      (unsigned long long)scene.terrainSlopeClass[3], scene.terrainLevelTiles[0], scene.terrainLevelTiles[1],
      scene.terrainLevelTiles[2], scene.terrainLevelTiles[3], accel.bottomCount, accel.bottomBytes / 1048576.0, accel.topBytes / 1048576.0,
      accel.scratchBytes / 1048576.0, accel.compactionSaved / 1048576.0, accel.bottomBuildsLastFrame,
      accel.buildGpuMsLastFrame, accel.buildCpuMsLastFrame, scene.alphaMasks, scene.alphaTested, scene.maskedMaterials);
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
   "(Vulkan on hardware with ray tracing).\n"
   "@ingroup Rendering" )
{
   return GFX && GFX->getRayTracingCaps().accelerationStructures && GFX->getRayTracingCaps().rayQuery;
}
