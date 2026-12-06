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

#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneContainer.h"
#include "ts/tsShapeInstance.h"
#include "ts/tsMesh.h"
#include "T3D/tsStatic.h"
#include "T3D/shapeBase.h"
#include "T3D/groundPlane.h"
#include "terrain/terrData.h"
#include "terrain/terrFile.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/module.h"

bool RTSceneManager::smEnabled = false;
F32 RTSceneManager::smRadius = 500.0f;
S32 RTSceneManager::smLodDrop = 0;
S32 RTSceneManager::smBuildBudget = 32;
S32 RTSceneManager::smTerrainStep = 1;
RTSceneManager* RTSceneManager::smInstance = NULL;

static const U32 kTerrainTile = 64; ///< Squares per tile side, as a leaf TerrCell.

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
      Con::addVariable( "$pref::Video::RT::terrainStep", TypeS32, &RTSceneManager::smTerrainStep,
         "Terrain squares per ray tracing triangle edge (1 is full resolution).\n"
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
     mBuildsThisFrame(0)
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
   mGroundQuad = NULL;
   mTop = NULL;
   mInstances.clear();
   mInstanceObjects.clear();
   mStats = Stats();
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
   const S32 x0 = mClamp(min.x - 1, 0, (S32)entry.blockSize - 1) / kTerrainTile;
   const S32 y0 = mClamp(min.y - 1, 0, (S32)entry.blockSize - 1) / kTerrainTile;
   const S32 x1 = mClamp(max.x + 1, 0, (S32)entry.blockSize - 1) / kTerrainTile;
   const S32 y1 = mClamp(max.y + 1, 0, (S32)entry.blockSize - 1) / kTerrainTile;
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
   _update(scene, state);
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
   mStats.instances = mStats.objects = mStats.pendingBuilds = 0;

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

      if (TSStatic* ts = dynamic_cast<TSStatic*>(obj))
         _addShape(obj, ts->getShapeInstance(), objectIndex);
      else if (ShapeBase* sb = dynamic_cast<ShapeBase*>(obj))
         _addShape(obj, sb->getShapeInstance(), objectIndex);
      else if (TerrainBlock* terrain = dynamic_cast<TerrainBlock*>(obj))
         _addTerrain(terrain, objectIndex);
      else if (dynamic_cast<GroundPlane*>(obj))
         _addGroundPlane(obj, camera, objectIndex);

      if (mInstances.size() > before)
      {
         mInstanceObjects.push_back(obj->getId());
         mStats.objects++;
      }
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

   mStats.instances = mInstances.size();
   mStats.meshBlas = 0;
   mStats.triangles = 0;
   for (Map<TSMesh*, MeshEntry>::Iterator it = mMeshes.begin(); it != mMeshes.end(); ++it)
      if (it->value.blas)
      {
         mStats.meshBlas++;
         mStats.triangles += it->value.blas->getPrimitiveCount();
      }
   mStats.terrainBlas = 0;
   for (Map<SimObjectId, TerrainEntry>::Iterator it = mTerrains.begin(); it != mTerrains.end(); ++it)
      for (U32 t = 0; t < it->value.tiles.size(); t++)
         if (it->value.tiles[t].blas)
         {
            mStats.terrainBlas++;
            mStats.triangles += it->value.tiles[t].blas->getPrimitiveCount();
         }
}

//-----------------------------------------------------------------------------
// Shapes
//-----------------------------------------------------------------------------

void RTSceneManager::_addShape(SceneObject* obj, TSShapeInstance* shape, U32 objectIndex)
{
   if (!shape || !shape->getShape())
      return;
   const TSShape* tsShape = shape->getShape();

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

   const TSShape::Detail& detail = tsShape->details[dl];
   const S32 ss = detail.subShapeNum;
   const S32 od = detail.objectDetailNum;
   const S32 start = tsShape->subShapeFirstObject[ss];
   const S32 end = start + tsShape->subShapeNumObjects[ss];

   MatrixF objToWorld = obj->getRenderTransform();
   objToWorld.scale(obj->getScale());

   for (S32 i = start; i < end; i++)
   {
      const TSShapeInstance::MeshObjectInstance& meshObj = shape->mMeshObjects[i];
      if (od >= meshObj.object->numMeshes || meshObj.forceHidden || meshObj.visible <= 0.01f)
         continue;
      TSMesh* mesh = meshObj.getMesh(od);
      if (!mesh || mesh->getMeshType() != TSMesh::StandardMeshType ||
          mesh->getFlags(TSMesh::Billboard | TSMesh::BillboardZAxis))
         continue;

      GFXAccelStructure* blas = _getMeshBlas(mesh, meshObj.frame);
      if (!blas)
         continue;

      GFXAccelInstance inst;
      inst.transform.mul(objToWorld, meshObj.getTransform());
      inst.bottom = blas;
      inst.customIndex = objectIndex;
      inst.mask = GFXAccelInstance::MaskOpaque | GFXAccelInstance::MaskShadow | GFXAccelInstance::MaskReflection;
      mInstances.push_back(inst);
   }
}

GFXAccelStructure* RTSceneManager::_getMeshBlas(TSMesh* mesh, S32 frame)
{
   Map<TSMesh*, MeshEntry>::Iterator it = mMeshes.find(mesh);
   if (it != mMeshes.end())
   {
      if (it->value.blas || it->value.failed)
         return it->value.blas;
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
   Vector<Point3F> positions;
   Vector<U32> indices;
   if (vertsPerFrame > 0)
   {
      positions.setSize(vertsPerFrame);
      if (mesh->mVertexData.isReady())
      {
         for (S32 v = 0; v < vertsPerFrame; v++)
            positions[v] = mesh->mVertexData.getBase(v + firstVert).vert();
      }
      else if (firstVert + vertsPerFrame <= (S32)mesh->mVerts.size())
      {
         for (S32 v = 0; v < vertsPerFrame; v++)
            positions[v] = mesh->mVerts[v + firstVert];
      }
      else
         positions.clear();
   }

   const U32 vertCount = positions.size();
   for (S32 p = 0; vertCount && p < mesh->mPrimitives.size(); p++)
   {
      const TSDrawPrimitive& draw = mesh->mPrimitives[p];
      if (!(draw.matIndex & TSDrawPrimitive::Indexed))
         continue;
      const U32 start = draw.start;
      if (start + draw.numElements > (U32)mesh->mIndices.size())
         continue;
      const U32* idx = mesh->mIndices.address() + start;

      if ((draw.matIndex & TSDrawPrimitive::TypeMask) == TSDrawPrimitive::Triangles)
      {
         for (S32 j = 0; j + 2 < draw.numElements; j += 3)
            if (idx[j] < vertCount && idx[j + 1] < vertCount && idx[j + 2] < vertCount)
            {
               indices.push_back(idx[j]);
               indices.push_back(idx[j + 1]);
               indices.push_back(idx[j + 2]);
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
            indices.push_back(a);
            indices.push_back((j & 1) ? c : b);
            indices.push_back((j & 1) ? b : c);
         }
      }
   }

   MeshEntry& entry = mMeshes[mesh];
   if (indices.empty())
   {
      entry.failed = true;
      return NULL;
   }

   GFXAccelGeometryDesc geom;
   geom.positions = positions.address();
   geom.vertexCount = positions.size();
   geom.indices = indices.address();
   geom.indexCount = indices.size();
   entry.blas = GFX->createBottomAccel(&geom, 1);
   entry.failed = entry.blas.isNull();
   mBuildsThisFrame++;
   return entry.blas;
}

//-----------------------------------------------------------------------------
// Terrain
//-----------------------------------------------------------------------------

void RTSceneManager::_addTerrain(TerrainBlock* terrain, U32 objectIndex)
{
   if (!terrain->getFile())
      return;
   const U32 blockSize = terrain->getBlockSize();
   TerrainEntry& entry = mTerrains[terrain->getId()];
   if (entry.blockSize != blockSize)
   {
      entry.blockSize = blockSize;
      entry.tilesPerSide = (blockSize + kTerrainTile - 1) / kTerrainTile;
      entry.tiles.clear();
      entry.tiles.setSize(entry.tilesPerSide * entry.tilesPerSide);
      for (U32 i = 0; i < entry.tiles.size(); i++)
         constructInPlace(&entry.tiles[i]);
   }
   entry.lastSeenFrame = mFrame;

   const MatrixF& xfm = terrain->getRenderTransform();
   for (U32 ty = 0; ty < entry.tilesPerSide; ty++)
   {
      for (U32 tx = 0; tx < entry.tilesPerSide; tx++)
      {
         TerrainTile& tile = entry.tiles[ty * entry.tilesPerSide + tx];
         if (tile.dirty && _canBuild())
         {
            tile.blas = _buildTerrainTile(terrain, tx, ty, tile.empty);
            tile.dirty = false;
            mBuildsThisFrame++;
         }
         else if (tile.dirty)
            mStats.pendingBuilds++;
         // An edited tile keeps tracing its old shape until rebuilt.
         if (!tile.blas)
            continue;

         GFXAccelInstance inst;
         inst.transform = xfm;
         inst.bottom = tile.blas;
         inst.customIndex = objectIndex;
         inst.mask = GFXAccelInstance::MaskOpaque | GFXAccelInstance::MaskShadow |
                     GFXAccelInstance::MaskReflection | GFXAccelInstance::MaskTerrain;
         mInstances.push_back(inst);
      }
   }
}

GFXAccelStructure* RTSceneManager::_buildTerrainTile(TerrainBlock* terrain, U32 tileX, U32 tileY, bool& outEmpty)
{
   outEmpty = true;
   const TerrainFile* file = terrain->getFile();
   const U32 blockSize = terrain->getBlockSize();
   const F32 squareSize = terrain->getSquareSize();
   const U32 step = (U32)mClamp(smTerrainStep, 1, (S32)kTerrainTile);

   const U32 x0 = tileX * kTerrainTile, y0 = tileY * kTerrainTile;
   const U32 squares = getMin(kTerrainTile, blockSize - getMin(blockSize, x0));
   const U32 squaresY = getMin(kTerrainTile, blockSize - getMin(blockSize, y0));
   const U32 cols = squares / step + 1, rows = squaresY / step + 1;
   if (squares == 0 || squaresY == 0)
      return NULL;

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
      return NULL;
   outEmpty = false;

   GFXAccelGeometryDesc geom;
   geom.positions = positions.address();
   geom.vertexCount = positions.size();
   geom.indices = indices.address();
   geom.indexCount = indices.size();
   return GFX->createBottomAccel(&geom, 1);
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
   inst.mask = GFXAccelInstance::MaskOpaque | GFXAccelInstance::MaskShadow |
               GFXAccelInstance::MaskReflection | GFXAccelInstance::MaskTerrain;
   mInstances.push_back(inst);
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
      "active\t%d\tobjects\t%u\tinstances\t%u\tmeshBlas\t%u\tterrainBlas\t%u\tpendingBuilds\t%u\ttriangles\t%llu\t"
      "blasCount\t%u\tblasMB\t%.2f\ttlasMB\t%.2f\tscratchMB\t%.2f\tcompactionSavedMB\t%.2f\t"
      "blasBuilds\t%u\tbuildGpuMs\t%.3f\tbuildCpuMs\t%.3f",
      RTSceneManager::isActive(), scene.objects, scene.instances, scene.meshBlas, scene.terrainBlas, scene.pendingBuilds,
      (unsigned long long)scene.triangles, accel.bottomCount, accel.bottomBytes / 1048576.0, accel.topBytes / 1048576.0,
      accel.scratchBytes / 1048576.0, accel.compactionSaved / 1048576.0, accel.bottomBuildsLastFrame,
      accel.buildGpuMsLastFrame, accel.buildCpuMsLastFrame);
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
