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

class SceneManager;
class SceneRenderState;
class SceneObject;
class TSMesh;
class TSShapeInstance;
class TerrainBlock;

/// Keeps the ray tracing acceleration structures for the client scene.
///
/// Each static mesh gets one bottom-level structure (BLAS), built the first
/// time an instance of it comes within range and shared by every instance.
/// Terrain gets one BLAS per 64x64-square tile, rebuilt when edited. Each
/// frame, on the first diffuse pass, the objects within the RT radius of the
/// camera are gathered into a top-level structure (TLAS), which is bound to
/// register t0 for shaders that trace (GFXDevice::setAccelStructure).
///
/// Not covered yet: skinned meshes (they need GPU skinning), billboards,
/// forest items and alpha testing (everything is opaque).
class RTSceneManager
{
public:
   /// @name Preferences ($pref::Video::RT::*)
   /// @{
   static bool smEnabled;       ///< Master switch.
   static F32 smRadius;         ///< Objects within this distance are traced.
   static S32 smLodDrop;        ///< Detail levels below the highest to trace.
   static S32 smBuildBudget;    ///< BLAS builds per frame; the rest wait.
   static S32 smTerrainStep;    ///< Terrain squares per triangle edge (1 = full).
   /// @}

   static RTSceneManager* get();
   static void shutdown();

   /// True if the device can trace and the master switch is on.
   static bool isActive();

   /// The TLAS of the last frame, or NULL.
   GFXAccelStructure* getTop() const { return mTop; }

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
      U32 pendingBuilds = 0; ///< Instances skipped last frame for want of a BLAS.
      U64 triangles = 0;     ///< In all cached BLAS.
   };
   const Stats& getStats() const { return mStats; }

   /// Drops every structure (they are rebuilt as needed).
   void clear();

private:
   RTSceneManager();
   ~RTSceneManager();

   struct MeshEntry
   {
      GFXAccelStructureRef blas;
      bool failed = false;   ///< No triangles; don't try again.
   };

   struct TerrainTile
   {
      GFXAccelStructureRef blas;
      bool dirty = true;
      bool empty = false;
   };

   struct TerrainEntry
   {
      Vector<TerrainTile> tiles;
      U32 tilesPerSide = 0;
      U32 blockSize = 0;
      U32 lastSeenFrame = 0;
   };

   void _onPreRender(SceneManager* scene, const SceneRenderState* state);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _onMeshDestroyed(TSMesh* mesh);
   void _onTerrainUpdate(U32 flags, TerrainBlock* terrain, const Point2I& min, const Point2I& max);

   void _update(SceneManager* scene, const SceneRenderState* state);
   void _addShape(SceneObject* obj, TSShapeInstance* shape, U32 objectIndex);
   void _addTerrain(TerrainBlock* terrain, U32 objectIndex);
   void _addGroundPlane(SceneObject* plane, const Point3F& camera, U32 objectIndex);

   GFXAccelStructure* _getMeshBlas(TSMesh* mesh, S32 frame);
   GFXAccelStructure* _buildTerrainTile(TerrainBlock* terrain, U32 tileX, U32 tileY, bool& outEmpty);
   bool _canBuild() { return mBuildsThisFrame < (U32)getMax(smBuildBudget, 1); }

   Map<TSMesh*, MeshEntry> mMeshes;
   Map<SimObjectId, TerrainEntry> mTerrains;
   GFXAccelStructureRef mGroundQuad;
   GFXAccelStructureRef mTop;

   Vector<GFXAccelInstance> mInstances;
   Vector<SimObjectId> mInstanceObjects;  ///< By custom index.

   bool mBuiltThisFrame;
   Point3F mTracedCamera;   ///< Camera of the view gathered this frame.
   U32 mFrame;
   U32 mBuildsThisFrame;
   Stats mStats;

   static RTSceneManager* smInstance;
};

#endif // _RTSCENEMANAGER_H_
