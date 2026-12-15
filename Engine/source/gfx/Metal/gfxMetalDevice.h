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

#ifndef _GFXMETALDEVICE_H_
#define _GFXMETALDEVICE_H_

#include "gfx/gfxDevice.h"
#include "gfx/gfxInit.h"
#include "gfx/gfxFence.h"
#include "gfx/gfxAccelStructure.h"
#include "core/util/tDictionary.h"

struct GFXMetalNative;
class GFXMetalWindowTarget;
class GFXMetalTextureObject;
class GFXMetalStateBlock;
class GFXMetalVertexDecl;

/// Metal GFX device, in progress (STATUS.md lists the milestones, ending
/// with Metal ray tracing).
///
/// A frame records into one command buffer: render passes on the window and
/// on texture targets, with draws from HLSL shaders that DXC and SPIRV-Cross
/// turn into Metal (gfxMetalShader.mm). Copies into textures being loaded go
/// into a command buffer committed before the frame's. Two frames may be in
/// flight; memory for a frame (constants, volatile vertices) comes from
/// per-frame chunks reused when that frame's slot comes round again.
///
/// The Metal objects live in GFXMetalNative (gfxMetalNative.h), which only
/// the backend's Objective-C++ files (.mm, built with ARC) include; this
/// header stays plain C++.
///
/// Automatic adapter selection (GFXInit::getBestAdapterChoice) never picks
/// this device; it runs only when asked for by name ("Metal").
class GFXMetalDevice : public GFXDevice
{
   typedef GFXDevice Parent;

public:
   GFXMetalDevice(U32 adapterIndex);
   virtual ~GFXMetalDevice();

   static GFXDevice* createInstance(U32 adapterIndex);
   static void enumerateAdapters(Vector<GFXAdapter*>& adapterList);

   // GFXDevice: lifecycle
   void init(const GFXVideoMode& mode, PlatformWindow* window = NULL) override;
   void preDestroy() override;
   GFXAdapterType getAdapterType() override { return Metal; }
   void enumerateVideoModes() override;

   // Debug groups, for Xcode's frame capture
   void enterDebugEvent(ColorI color, const char* name) override;
   void leaveDebugEvent() override;
   void setDebugMarker(ColorI color, const char* name) override;

   GFXFormat selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                   bool texture, bool mustblend, bool mustfilter) override;

   // Resources
   GFXCubemap* createCubemap() override;
   GFXCubemapArray* createCubemapArray() override;
   GFXTextureArray* createTextureArray() override;
   GFXTextureTarget* allocRenderToTextureTarget(bool genMips = true) override;
   GFXWindowTarget* allocWindowTarget(PlatformWindow* window) override;
   GFXShader* createShader() override;
   GFXFence* createFence() override;
   GFXOcclusionQuery* createOcclusionQuery() override;

   // Shaders
   void setShader(GFXShader* shader, bool force = false) override;
   void setupGenericShaders(GenericShaderType type = GSColor) override;

   // Capabilities
   F32 getPixelShaderVersion() const override { return mPixVersion; }
   void setPixelShaderVersion(F32 version) override { mPixVersion = version; }
   U32 getNumSamplers() const override { return GFX_TEXTURE_STAGE_COUNT; }
   U32 getNumRenderTargets() const override { return 8; }
   F32 getFillConventionOffset() const override { return 0.0f; }
   U32 getMaxDynamicVerts() override { return GFX_MAX_DYNAMIC_VERTS; }
   U32 getMaxDynamicIndices() override { return GFX_MAX_DYNAMIC_INDICES; }

   // Drawing
   void copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face) override;
   void clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil) override;
   void clearColorAttachment(const U32 attachment, const LinearColorF& color) override;
   void drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount) override;
   void drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                             U32 startIndex, U32 primitiveCount) override;
   void setClipRect(const RectI& rect) override;
   const RectI& getClipRect() const override { return mClipRect; }

   /// The device's Metal objects (gfxMetalNative.h).
   GFXMetalNative* getNative() const { return mNative; }

   /// @name Frames
   /// @{

   /// Makes a command buffer for this frame's commands if there is none,
   /// first starting the frame (waiting for a frame in flight to finish if
   /// both are busy) if none is open.
   void ensureCommandBuffer();
   /// Ends the render pass being recorded, if any; clears asked for but not
   /// yet drawn under are done.
   void endRenderPass();
   /// Commits the copies for textures being loaded (GFXMetalUploadEncoder).
   void flushUploads();
   /// Commits everything recorded so far and waits for the GPU to finish
   /// it; the frame goes on in a new command buffer (for readbacks).
   void submitAndWait();
   /// Presents the window target's drawable with this frame's commands and
   /// commits them: the frame ends here.
   void presentWindow(GFXMetalWindowTarget* target);
   /// Counts frames started; the frame being recorded is the latest.
   U64 getFrameNumber() const { return mFrameNumber; }
   /// The latest frame the GPU has finished.
   U64 getCompletedFrame() const;
   /// Counts submissions (command buffers committed with the frame's
   /// commands); the one being recorded is the latest.
   U64 getRecordingSerial() const { return mSubmitSerial; }
   /// The latest submission the GPU has finished.
   U64 getCompletedSerial() const;
   /// Waits until the GPU has finished a submission, committing what is
   /// being recorded first if that is the one.
   void waitForSerial(U64 serial);
   /// @}

   /// @name Occlusion queries, in the visibility result buffer
   /// @{
   static const U32 MaxQueries = 8192;
   /// A query's slot, or -1 if all are taken.
   S32 allocQuerySlot();
   void freeQuerySlot(S32 slot);
   /// Counts samples into a slot until endQuery, in this and later render
   /// passes.
   void beginQuery(S32 slot);
   void endQuery();
   /// The slots' sample counts, as the GPU wrote them.
   U64* getQueryResults() const;
   /// @}

   /// Binds a texture (or nothing) to a texture unit, as setTextureInternal
   /// and cube maps do.
   void setTextureUnit(U32 unit, GFXMetalTextureObject* texture);

   /// @name Compute
   /// @{
   bool supportsCompute() const override { return true; }
   void setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip = 0) override;
   void dispatch(U32 groupsX, U32 groupsY, U32 groupsZ) override;
   const RayTracingCaps& getRayTracingCaps() const override { return mRayTracingCaps; }
   GFXStorageBuffer* createStorageBuffer(const void* data, U32 size) override;
   GFXVertexBuffer* allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                             const void* data) override;
   /// Encoders after a dispatch wait for it (GFXMetalNative::addressFence),
   /// and dispatches for the render work before them, so both barriers
   /// are already in place.
   void storageBufferBarrier() override {}
   void storageBufferWriteBarrier() override {}
   U64 allocFrameStorage(const void* data, U32 size) override;

   /// Keeps an MTLBuffer (bridged) resident for shaders that reach it by
   /// address; retireResident lets it go once frames in flight are done.
   void makeResident(void* allocation);
   void retireResident(void* allocation);
   /// Commits residency changes, and lets go of what retired frames used.
   void updateResidency();

   /// The bindless table: a slot for a 2D or cube texture (an
   /// id<MTLTexture>, bridged), or U32_MAX if it is full.
   U32 registerBindless(void* texture, bool cube);
   /// Frees a slot once frames in flight are done with it.
   void releaseBindless(U32 index, bool cube, void* texture);
   U32 getBindlessIndex(GFXTextureObject* texture) const override;
   U32 getBindlessIndex(GFXCubemap* cubemap) const override;

   /// The resident buffer (an id<MTLBuffer>, bridged) holding a GPU
   /// address, and the address's offset in it; NULL if none does.
   void* findBufferByAddress(U64 address, U64& outOffset) const;
   /// @}

   /// @name Acceleration structures (gfxMetalAccel.mm)
   /// @{
   GFXAccelStructure* createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count,
                                        bool allowCompaction = true, bool allowUpdate = false) override;
   bool updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                          bool rebuild = false) override;
   GFXAccelStructure* createTopAccel() override;
   void buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count) override;
   void setAccelStructure(U32 slot, GFXAccelStructure* top) override;
   const AccelStats& getAccelStats() const override { return mAccelStats; }

   /// The top-level structure bound at a slot, or an empty one (an
   /// id<MTLAccelerationStructure>, bridged).
   void* getBoundAccel(U32 slot);
   /// Rows of the instance table for a top-level build; released rows are
   /// reused once frames in flight are done.
   U32 allocInstanceRows(U32 count);
   void releaseInstanceRows(U32 start, U32 count);
   /// A structure is going: it leaves the pending compactions and stats.
   void forgetAccel(class GFXMetalAccelStructure* accel);
   /// @}

protected:
   static GFXAdapter::CreateDeviceInstanceDelegate mCreateDeviceInstance;

   GFXStateBlockRef createStateBlockInternal(const GFXStateBlockDesc& desc) override;
   void setStateBlockInternal(GFXStateBlock* block, bool force) override;
   void setShaderConstBufferInternal(GFXShaderConstBuffer* buffer) override;
   void setTextureInternal(U32 textureUnit, const GFXTextureObject* texture) override;
   bool beginSceneInternal() override;
   void endSceneInternal() override;
   void initStates() override {}
   void _updateRenderTargets() override;

   GFXVertexBuffer* allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                      GFXBufferType bufferType, void* data = NULL) override;
   GFXPrimitiveBuffer* allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives,
                                            GFXBufferType bufferType, void* data = NULL) override;
   GFXVertexDecl* allocVertexDecl(const GFXVertexFormat* vertexFormat) override;
   void setVertexDecl(const GFXVertexDecl* decl) override;
   void setVertexStream(U32 stream, GFXVertexBuffer* buffer) override {}
   void setVertexStreamFrequency(U32 stream, U32 frequency) override;

private:
   /// The render pass on the current target, begun if none is open; nil
   /// (void*) if the target has nothing to draw to.
   void* _beginRenderPass();
   /// Sets everything a draw needs on the render pass; false to skip it.
   bool _prepareDraw(GFXPrimitiveType primType);
   /// The frame's open acceleration structure encoder (bridged), begun if
   /// none is.
   void* _accelEncoder();
   /// Compacts bottom-level structures whose sizes the GPU has written.
   void _processCompactions();
   void _freeRetiredRows();
   /// Binds what ray tracing shaders read (structures, instance table,
   /// bindless table) for the stages that read them: a render or compute
   /// encoder, bridged.
   void _bindRayTracing(void* encoder, bool compute);

   /// The pipeline state for the current shader, vertex layout, blending
   /// and target (an id<MTLRenderPipelineState>, bridged), made once.
   void* _getPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream);
   void _initDefaults();

   GFXMetalNative* mNative;
   /// A GPU error has been reported; later ones aren't.
   bool mReportedGpuError;
   U32 mAdapterIndex;
   F32 mPixVersion;
   RectI mClipRect;

   U64 mFrameNumber;
   U64 mSubmitSerial;
   /// The query counting samples, or -1.
   S32 mActiveQuery;
   Vector<S32> mFreeQuerySlots;
   /// A frame has started and not yet been presented.
   bool mFrameOpen;

   /// @name What the next draw uses
   /// @{
   GFXShaderRef mCurrentShader;
   GFXMetalStateBlock* mCurrentState;
   const GFXMetalVertexDecl* mCurrentDecl;
   GFXMetalTextureObject* mUnitTextures[GFX_TEXTURE_STAGE_COUNT];
   U32 mDrawInstances;
   GFXTexHandle mStorageTextures[8];
   U32 mStorageMips[8];
   /// @}

   RayTracingCaps mRayTracingCaps;
   AccelStats mAccelStats;
   /// This frame's build counts, moved into mAccelStats when it ends.
   AccelStats mAccelFrameStats;
   GFXAccelStructureRef mAccelUnits[2];
   GFXAccelStructureRef mEmptyTop;
   struct PendingCompaction
   {
      class GFXMetalAccelStructure* accel;
      U64 frame;
   };
   Vector<PendingCompaction> mPendingCompactions;

   GFXShaderRef mGenericShader[GS_COUNT];
   GFXShaderConstBufferRef mGenericShaderBuffer[GS_COUNT];
   GFXShaderConstHandle* mModelViewProjSC[GS_COUNT];

   /// One declaration per vertex format, keyed by its description; owned.
   typedef Map<String, GFXVertexDecl*> VertexDeclMap;
   VertexDeclMap mVertexDecls;
};

#endif // _GFXMETALDEVICE_H_
