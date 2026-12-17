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

#ifndef _GFXD3D12DEVICE_H_
#define _GFXD3D12DEVICE_H_

#include "gfx/gfxDevice.h"
#include "gfx/gfxInit.h"
#include "gfx/gfxFence.h"
#include "core/util/tDictionary.h"

// The interfaces the device keeps; gfxD3D12Api.h has the real headers.
struct ID3D12Device;
struct ID3D12Device5;
struct ID3D12CommandQueue;
struct ID3D12CommandAllocator;
struct ID3D12GraphicsCommandList;
struct ID3D12GraphicsCommandList4;
struct ID3D12Fence;
struct ID3D12QueryHeap;
struct ID3D12DescriptorHeap;
struct ID3D12Resource;
struct ID3D12RootSignature;
struct ID3D12PipelineState;
struct IDXGIFactory4;
struct IUnknown;

/// Direct3D 12 GFX device, in progress (STATUS.md).
///
/// Milestone 1 is real: the device (with the debug layer and DRED when
/// TORQUE_D3D12_DEBUG is set), the direct queue, frames in flight, and the
/// window's flip-model swap chain, which clears and presents. The other
/// overrides keep the bookkeeping GFXDevice needs and return safe defaults
/// (see GFXD3D12_NOT_IMPLEMENTED) until their milestone lands.
///
/// Automatic adapter selection (GFXInit::getBestAdapterChoice) never picks
/// this device; it runs only when asked for by name ("D3D12").
class GFXD3D12Device : public GFXDevice
{
   typedef GFXDevice Parent;

public:
   enum
   {
      FramesInFlight = 2,  ///< as on Vulkan
      MaxRtvs = 4096,      ///< render target views in the CPU-only RTV heap (mips and faces each take one)
      MaxDsvs = 1024,      ///< depth-stencil views in the CPU-only DSV heap
      MaxSrvs = 65536,     ///< texture views in the CPU-only SRV heap
      ViewPageSize = 65536, ///< shader-visible CBV/SRV/UAV descriptors per page; a frame slot adds pages as it needs
      // The persistent range at the start of every view page: raw views of
      // addressable memory in pairs (view, UAV), then the bindless tables.
      PersistentRawViews = 4096,
      Bindless2DBase = 4096,     ///< Texture2D bindless table (HLSL space2 t0)
      Bindless2DCount = 16384,
      BindlessCubeBase = 20480,  ///< TextureCube bindless table (space2 t1)
      BindlessCubeCount = 1024,
      PersistentViews = 21504,
      ArenaChunkBytes = 64 << 20,
      AccelChunkBytes = 16 << 20,  ///< bottom-level acceleration structure memory
      MaxAccelUnits = 2,   ///< RaytracingAccelerationStructure t0 and t1, space1
      SamplerHeapSize = 2048, ///< shader-visible samplers (the D3D12 limit), shared by all frames
      TableSize = GFX_TEXTURE_STAGE_COUNT, ///< t0..t15 and s0..s15

      // Root parameters: b0..b3 for the vertex, pixel and geometry stages,
      // then the texture and sampler tables (visible to every stage), and on
      // ray tracing devices the acceleration structures (root SRVs).
      RootCbvFirst = 0,
      RootSrvTable = 12,
      RootSamplerTable = 13,
      RootAccelFirst = 14,
      RootParamCount = 16,
      // The compute root signature: b0-b3, then the t, s and u tables, and the
      // acceleration structures.
      ComputeSrvTable = 4,
      ComputeSamplerTable = 5,
      ComputeUavTable = 6,
      ComputeAccelFirst = 7,
      ComputeParamCount = 9,
      StorageUnits = 8,    ///< u0-u7
   };

   // Upload memory: pages of 8 MB per frame slot; a slot keeps 64 MB of
   // pages between frames; past 256 MB in one frame (a level loading),
   // static uploads submit and wait so the memory is reused.
   static const U64 UploadPageBytes = 8ull << 20;
   static const U64 UploadKeepBytes = 64ull << 20;
   static const U64 UploadFlushBytes = 256ull << 20;

   GFXD3D12Device(U32 adapterIndex);
   virtual ~GFXD3D12Device();

   static GFXDevice* createInstance(U32 adapterIndex);
   static void enumerateAdapters(Vector<GFXAdapter*>& adapterList);

   // GFXDevice: lifecycle
   void init(const GFXVideoMode& mode, PlatformWindow* window = NULL) override;
   void preDestroy() override;
   GFXAdapterType getAdapterType() override { return Direct3D12; }
   void enumerateVideoModes() override;

   // Debug events: PIX events and markers on the command list (PIX, RenderDoc and Nsight read them)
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
   void setShader(GFXShader* shader, bool force = false) override;
   void setupGenericShaders(GenericShaderType type = GSColor) override;
   void drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount) override;
   void drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                             U32 startIndex, U32 primitiveCount) override;
   void setClipRect(const RectI& rect) override;
   const RectI& getClipRect() const override { return mClipRect; }

   // For the backend's resources
   /// The device while it exists, NULL once it is gone (resources outliving
   /// the device check this before touching it).
   static GFXD3D12Device* getInstance() { return smInstance; }
   ID3D12Device* getD3DDevice() const { return mD3DDevice; }
   ID3D12CommandQueue* getQueue() const { return mQueue; }
   IDXGIFactory4* getFactory() const { return mFactory; }
   ID3D12GraphicsCommandList* getCommandList() const { return mCmdList; }
   /// Changes each time the command list is reopened. Buffers decay to
   /// COMMON when a submitted list finishes, so a state a buffer recorded
   /// under an older serial is COMMON now.
   U64 getListSerial() const { return mListSerial; }
   /// The frame slot being recorded, and how many times a slot's upload
   /// memory has been recycled (data written there is gone once it changes).
   U32 getFrameSlot() const { return mFrameSlot; }
   U64 getSlotEpoch(U32 slot) const { return mSlotEpoch[slot]; }
   bool allowsTearing() const { return mAllowTearing; }
   static bool vsyncEnabled() { return smEnableVSync; }
   /// The fence value the command list being recorded signals once it is
   /// submitted, and the last value the GPU has reached.
   U64 getRecordingFenceValue() const { return mFenceValue + 1; }
   U64 getCompletedFenceValue() const;
   bool isCommandListOpen() const { return mCmdListOpen; }

   /// A slot in the RTV heap, or U32_MAX when it is full.
   U32 allocRtv();
   void freeRtv(U32 index);
   /// The CPU descriptor handle (D3D12_CPU_DESCRIPTOR_HANDLE::ptr) of a slot.
   U64 getRtvHandle(U32 index) const;
   /// The same for the DSV heap.
   U32 allocDsv();
   void freeDsv(U32 index);
   U64 getDsvHandle(U32 index) const;
   /// A slot in the CPU-only SRV heap (textures' views, copied into the
   /// shader-visible heap at draw time), or U32_MAX when it is full.
   U32 allocSrv();
   void freeSrv(U32 index);
   U64 getSrvHandle(U32 index) const;
   /// The view a texture unit samples; U32_MAX for none.
   void setTextureSrv(U32 unit, U32 srv);
   /// Records the dimension (D3D12_SRV_DIMENSION) of the view in an SRV
   /// slot, so no unit gets a view of another kind than its shader reads.
   void noteSrvDimension(U32 index, U32 dim) { if (index < MaxSrvs) mSrvDims[index] = (U8)dim; }
   /// D3D12_FORMAT_SUPPORT1 flags of a DXGI format.
   U32 getFormatSupport(U32 dxgiFormat) const;

   /// The render target views the next clears and draws go to, with their
   /// DXGI formats (pipeline states are built for them), and the depth view
   /// (0 for none). images and depthImage, when given, are moved to the
   /// render target and depth write states; the images the last call bound
   /// go back to the shader-read state. While bound, units sampling them
   /// read nothing, as D3D11 unbinds them.
   void setRenderTargetViews(const U64* rtvs, const U32* formats, U32 count, U64 dsv = 0, U32 dsvFormat = 0,
                             class GFXD3D12Image* const* images = NULL, class GFXD3D12Image* depthImage = NULL);
   /// Called when an image goes away: a binding naming it is dropped.
   void forgetTargetImage(class GFXD3D12Image* image);
   /// The window's depth buffer, for texture targets that attach the default
   /// depth stencil; set by the first window target.
   class GFXD3D12Image* getDefaultDepth() const { return mDefaultDepth; }
   void setDefaultDepth(class GFXD3D12Image* image) { mDefaultDepth = image; }

   /// Closes the frame's command list and submits it.
   void executeCommandList();
   /// After present: fences the frame, moves to the next slot, waits until the
   /// GPU is done with that slot's previous use and reopens the command list.
   void advanceFrame();
   /// Submits what is recorded, waits for the GPU to finish everything and
   /// reopens the command list (resizes, shutdown).
   void flushAndWait();

   /// Memory in the frame's upload heap: written by the CPU, read by the GPU
   /// until this frame slot comes round again.
   struct UploadAlloc
   {
      U8* cpu;
      U64 gpu;                   ///< GPU virtual address
      ID3D12Resource* resource;  ///< the upload buffer it is in
      U64 offset;                ///< from the start of resource
      U32 view;                  ///< the page's persistent raw view
   };
   bool allocUpload(U64 size, U64 align, UploadAlloc& out);
   /// Before a big upload outside drawing (textures, static buffers while a
   /// level loads, with no present for a while): submits and waits when the
   /// frame's upload memory has grown past a limit, so it is reused.
   void maybeFlushUploads();
   /// Volatile vertex data was written for a draw to come: no flush until it is drawn.
   void noteVolatileUpload() { mVolatilePending = true; }

   /// Releases a D3D12 object once the GPU is done with the frames that may use it.
   void releaseLater(IUnknown* object);

   /// The root constant buffer view for a shader stage's b# (GFXD3D12Shader::Stage).
   void setConstantBuffer(U32 stage, U32 slot, U64 gpuAddress);

   // Compute
   bool supportsCompute() const override { return true; }
   void setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip = 0) override;
   void dispatch(U32 groupsX, U32 groupsY, U32 groupsZ) override;

   // Addressable memory: storage buffers and compute vertex buffers are
   // parts of a few big buffers (the arena), which shaders read and write by
   // address through ResourceDescriptorHeap (gfxVulkanShaderCompiler.cpp,
   // rewriteRawBufferAccess). An address is a persistent raw view's index
   // (high word; bit 31: no UAV) and a byte offset (low word).
   const RayTracingCaps& getRayTracingCaps() const override { return mRayTracingCaps; }
   U32 getBindlessIndex(GFXTextureObject* texture) const override;
   U32 getBindlessIndex(GFXCubemap* cubemap) const override;
   /// A slot in a bindless table for an image's view (the CPU SRV heap's
   /// slot srv); BindlessCubeBit marks the cube table. U32_MAX when full.
   U32 registerBindless(U32 srv, bool cube);
   void releaseBindless(U32 index);
   static const U32 BindlessCubeBit = 0x80000000u;
   GFXStorageBuffer* createStorageBuffer(const void* data, U32 size) override;
   GFXVertexBuffer* allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                             const void* data) override;
   void storageBufferBarrier() override;
   void storageBufferWriteBarrier() override;
   U64 allocFrameStorage(const void* data, U32 size) override;

   struct ArenaAlloc
   {
      U32 chunk;
      U32 offset;
      U32 size;
   };
   bool allocArena(U32 size, ArenaAlloc& out);
   /// Given back once the frames that may use it are done.
   void freeArena(const ArenaAlloc& alloc);
   ID3D12Resource* getArenaResource(U32 chunk) const { return mArena[chunk].resource; }
   U64 getArenaGpuAddress(const ArenaAlloc& a) const { return mArena[a.chunk].gpu + a.offset; }
   /// The address shaders use.
   U64 getArenaShaderAddress(const ArenaAlloc& a) const { return ((U64)mArena[a.chunk].view << 32) | a.offset; }
   /// Every arena buffer to one state (D3D12_RESOURCE_STATES) in the open
   /// command list: unordered access for dispatches, ArenaReadState for
   /// draws, copy destination for uploads.
   void setArenaState(U32 state);
   /// VERTEX_AND_CONSTANT_BUFFER | NON_PIXEL_SHADER_RESOURCE | PIXEL_SHADER_RESOURCE
   static const U32 ArenaReadState = 0x1 | 0x40 | 0x80;
   /// The GPU virtual address behind a shader address (an arena or upload
   /// page view and an offset); 0 if it names none.
   U64 shaderAddressToGpu(U64 address);

   // Acceleration structures (gfxD3D12AccelStructure.cpp)
   GFXAccelStructure* createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count, bool allowCompaction = true,
                                        bool allowUpdate = false) override;
   bool updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                          bool rebuild = false) override;
   GFXAccelStructure* createTopAccel() override;
   void buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count) override;
   void setAccelStructure(U32 slot, GFXAccelStructure* top) override;
   const AccelStats& getAccelStats() const override { return mAccelStats; }

   // GPU timers (gfxD3D12GpuTimer.cpp)
   void beginGpuTimer(const char* name) override;
   void endGpuTimer() override;
   F32 getGpuTimerMs(const char* name) const override;
   void getGpuTimerNames(Vector<StringTableEntry>& names) const override;
   bool getFrameTiming(F32& cpuFrame, F32& cpuWait, F32& gpuFrame) const override;
   /// The frame's work is recorded: ends its timers (present calls this before its last submit).
   void endFrameTimers() { _endGpuTimerFrame(); }
   /// Bottom-level structure memory, from a pool of buffers that stay in the
   /// acceleration structure state.
   struct AccelAlloc
   {
      U32 chunk;
      U32 offset;
      U32 size;
      U64 gpu;
   };
   bool allocAccel(U64 size, AccelAlloc& out);
   /// Given back once the frames that may use it are done.
   void freeAccel(const AccelAlloc& alloc);
   void onAccelMemory(bool bottom, S64 bytesDelta, S32 countDelta);

   /// Fills mips 1 and on of every layer of a render target image from mip 0,
   /// each drawn from the level above with a linear filter (D3D12 has no
   /// GenerateMips).
   void generateMips(class GFXD3D12Image& image);
   /// The index buffer the next indexed draws use (GFXPrimitiveBuffer::prepare).
   void setIndexBuffer(class GFXD3D12PrimitiveBuffer* buffer) { mCurrentIB = buffer; }

   /// True when hr succeeded. Logs failures; reports a removed device once
   /// and asks the game to quit.
   static bool checkResult(S32 hr, const char* expr, const char* file, int line);
   static bool isDeviceLost() { return smDeviceLost; }

protected:
   static GFXAdapter::CreateDeviceInstanceDelegate mCreateDeviceInstance;

   GFXStateBlockRef createStateBlockInternal(const GFXStateBlockDesc& desc) override;
   void setStateBlockInternal(GFXStateBlock* block, bool force) override;
   void setShaderConstBufferInternal(GFXShaderConstBuffer* buffer) override;
   void setTextureInternal(U32 textureUnit, const GFXTextureObject* texture) override;
   bool beginSceneInternal() override;
   void endSceneInternal() override;
   void initStates() override;
   void _updateRenderTargets() override;

   GFXVertexBuffer* allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                      GFXBufferType bufferType, void* data = NULL) override;
   GFXPrimitiveBuffer* allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives,
                                            GFXBufferType bufferType, void* data = NULL) override;
   GFXVertexDecl* allocVertexDecl(const GFXVertexFormat* vertexFormat) override;
   void setVertexDecl(const GFXVertexDecl* decl) override;
   void setVertexStream(U32 stream, GFXVertexBuffer* buffer) override;
   void setVertexStreamFrequency(U32 stream, U32 frequency) override;

private:
   bool _createDevice();
   void _logCapabilities();
   void _waitForFence(U64 value);
   void _reportDeviceRemoved();
   void _releaseAll();
   /// The GPU is done with slot's last frame: its deferred releases go and
   /// its upload memory is reused.
   void _recycleFrame(U32 slot);
   void _releaseUploadPages();
   /// A new command list holds no state: everything is set again.
   void _invalidateCommandListState();

   // Drawing
   bool _createDrawResources();
   /// Everything a draw needs recorded; false when it can't draw.
   bool _prepareDraw(GFXPrimitiveType primType, bool indexed);
   ID3D12PipelineState* _getPipeline(GFXPrimitiveType primType);
   /// count descriptors in the frame slot's shader-visible heap; a full page
   /// moves to a new one (and the heaps are bound again).
   void _allocViews(U32 count, U64& cpu, U64& gpu);
   /// The first slot of the block's 16 samplers in the sampler heap.
   U32 _getSamplerTable(class GFXD3D12StateBlock* block);
   /// A raw view (and its UAV, or a null one) of a buffer in the persistent
   /// range every view page starts with; returns the view's index.
   U32 _allocPersistentView(ID3D12Resource* buffer, U64 size, bool withUav);
   void _freePersistentView(U32 index);
   void _syncPersistentViews();
   U32 _arenaCurrentState();
   void _reclaimArena(U32 slot);

   void _createAccel();
   void _destroyAccel();
   /// Compactions whose sizes are back; stats roll over.
   void _beginAccelFrame();
   void _recycleAccel(U32 slot);
   /// Copies the compacted sizes out before the list closes.
   void _flushAccelReadback();
   U64 _allocScratch(U64 size);
   void _accelBarrier();
   U64 _boundAccelAddress(U32 unit) const;
   struct ArenaRange
   {
      U32 offset;
      U32 size;
   };
   struct ArenaChunk
   {
      ID3D12Resource* resource;
      U64 gpu;
      U32 size;
      U32 view;
      Vector<ArenaRange> free;   ///< sorted by offset
   };
   struct ArenaFree
   {
      ArenaAlloc alloc;
      U32 slot;
      U64 epoch;
   };
   Vector<ArenaChunk> mArena;
   Vector<ArenaFree> mArenaPending;
   U32 mArenaState;                    ///< as recorded in mArenaStateSerial's list
   U64 mArenaStateSerial;
   ID3D12DescriptorHeap* mPersistentHeap;   ///< CPU-only staging copy of the persistent range
   U32 mPersistentGen;
   U32 mPersistentHigh;                ///< views in use are below this
   Vector<U32> mFreePersistent;
   U32 mBindlessNext;
   U32 mBindlessCubeNext;
   Vector<U32> mBindlessFree;
   Vector<U32> mBindlessCubeFree;
   struct BindlessFree
   {
      U32 index;
      U32 slot;
      U64 epoch;
   };
   Vector<BindlessFree> mBindlessPending;
   RayTracingCaps mRayTracingCaps;

   ID3D12Device5* mDevice5;
   ID3D12GraphicsCommandList4* mCmdList4;
   struct AccelChunk
   {
      ID3D12Resource* resource;
      U64 gpu;
      U32 size;
      Vector<ArenaRange> free;   ///< sorted by offset
   };
   struct AccelFree
   {
      AccelAlloc alloc;
      U32 slot;
      U64 epoch;
   };
   Vector<AccelChunk> mAccelPool;
   Vector<AccelFree> mAccelPending;
   struct ScratchSlot
   {
      ID3D12Resource* buffer;
      U64 gpu;
      U64 size;
      U64 used;
      U64 serial;                      ///< list it was moved to unordered access in
   };
   ScratchSlot mScratch[FramesInFlight];
   ID3D12Resource* mCompactInfo;       ///< compacted sizes, written by builds
   ID3D12Resource* mCompactReadback;
   const U64* mCompactMapped;
   U64 mCompactInfoSerial;
   bool mCompactCopyPending;
   Vector<U32> mCompactFree;
   struct PendingCompaction
   {
      GFXAccelStructureRef accel;
      U64 fence;                       ///< done once the fence reaches this
      U32 query;
   };
   Vector<PendingCompaction> mPendingCompactions;
   GFXAccelStructureRef mAccelUnits[MaxAccelUnits];
   GFXAccelStructureRef mEmptyTop;
   U64 mBoundAccel[MaxAccelUnits];     ///< as set in the graphics root signature
   U64 mAccelUpdateBarrierSerial;
   AccelStats mAccelStats;
   AccelStats mAccelFrameStats;

   /// @name GPU timers (gfxD3D12GpuTimer.cpp)
   /// Timestamps in a query heap per frame slot: named sections, the whole
   /// frame, and the acceleration structure builds. The frame resolves the
   /// ones it wrote into the slot's readback buffer as it ends; they are read
   /// once the slot's fence has passed, when the slot comes round again.
   /// @{
   struct GpuTimerSection
   {
      StringTableEntry name;
      U32 begin;
      U32 end;                             ///< U32_MAX while open
   };
   struct TimerSlot
   {
      ID3D12QueryHeap* heap = NULL;
      ID3D12Resource* readback = NULL;
      Vector<GpuTimerSection> sections;
      U32 sectionsUsed = 0;
      U32 accelUsed = 0;                   ///< build timestamps, in pairs
      bool frameTimed = false;             ///< the frame's end was written and resolved
      bool resolved = false;               ///< the readback holds this slot's last frame
   };
   TimerSlot mTimers[FramesInFlight];
   enum { GpuTimerWindow = 16 };
   /// The last GpuTimerWindow samples, for their mean.
   struct GpuTimerHistory
   {
      F32 ms[GpuTimerWindow];
      U32 count;
      U32 next;
      F32 mean;
   };
   Map<StringTableEntry, GpuTimerHistory> mGpuTimerMs;  ///< By section name.
   GpuTimerHistory mGpuFrameMs = {};
   GpuTimerHistory mCpuFrameMs = {};
   GpuTimerHistory mCpuWaitMs = {};
   Vector<U32> mGpuTimerStack;             ///< Open sections, innermost last; U32_MAX for one not timed.
   Vector<U8> mGpuTimerEvents;             ///< per open section: 1 when it opened a debug event of its name
   F64 mMsPerTick = 0.0;                   ///< 0 without timestamps
   F64 mCpuWaitThisFrame = 0.0;
   F64 mLastSubmitMs = 0.0;
   bool mAccelTimingSkipped = false;
   bool mGpuFrameEnded = false;            ///< _endGpuTimerFrame ran for this frame       ///< a build's start found no room: so does its end
   static void _addTimerSample(GpuTimerHistory& history, F32 ms);
   static F64 _cpuNowMs();
   void _createGpuTimers();
   void _destroyGpuTimers();
   /// After the slot's fence wait: reads its last frame and starts this one.
   void _beginGpuTimerFrame();
   /// Before the frame's last list is closed: ends it and resolves its timestamps.
   void _endGpuTimerFrame();
   /// Around each acceleration structure build: start, then end.
   void _accelTimestamp(bool start);
   /// @}
   /// The source of each texture unit's view for a draw or dispatch: the
   /// unit's view, or the null view of the kind the shader declares (dim,
   /// a D3D12_SRV_DIMENSION; 0 for unknown) when it has none, names an
   /// image being written (a bound target or storage texture) or is a view
   /// of another kind.
   U32 _unitSrv(U32 unit, U32 dim) const;
   ID3D12PipelineState* _getComputePipeline(class GFXD3D12Shader* shader);

   ID3D12RootSignature* mComputeRootSignature;
   U32 mNullUav;                       ///< CPU SRV-heap slot: a null RWTexture2D
   class GFXD3D12Image* mStorageImages[StorageUnits];
   U32 mStorageUavs[StorageUnits];
   GFXStateBlockRef mDefaultStateBlock; ///< samplers for dispatches with no state block set
   GFXShaderRef mMipShader;            ///< d3d12MipDown V/P
   GFXStateBlockRef mMipStateBlock;    ///< its linear clamp sampler
   bool mMipShaderFailed;
   void _bindHeaps();

   static GFXD3D12Device* smInstance;
   static bool smDeviceLost;

   U32 mAdapterIndex;
   F32 mPixVersion;
   RectI mClipRect;

   ID3D12Device* mD3DDevice;
   IDXGIFactory4* mFactory;
   ID3D12CommandQueue* mQueue;
   ID3D12CommandAllocator* mAllocators[FramesInFlight];
   ID3D12GraphicsCommandList* mCmdList;
   bool mCmdListOpen;
   /// Debug events open now, outermost first. A list closes with all of them
   /// ended, and the next list begins them again, so every list is balanced.
   struct DebugEvent { String name; ColorI color; };
   Vector<DebugEvent> mDebugEvents;
   void _beginListEvent(const char* name, ColorI color);
   void _endListEvents();
   void _restartListEvents();
   ID3D12Fence* mFence;
   void* mFenceEvent;                  ///< HANDLE
   U64 mFenceValue;                    ///< last value signalled
   U64 mFrameFence[FramesInFlight];    ///< value that ends each slot's last frame
   U32 mFrameSlot;
   U64 mSlotEpoch[FramesInFlight];

   struct UploadPage
   {
      ID3D12Resource* resource;
      U8* cpu;
      U64 gpu;
      U64 size;
      U64 used;
      U32 view;            ///< its persistent raw view (allocFrameStorage addresses)
   };
   Vector<UploadPage> mUploadPages[FramesInFlight];
   U32 mUploadPage;                    ///< page being filled in the current slot
   U64 mUploadBytes;                   ///< handed out since the slot was recycled
   bool mVolatilePending;
   Vector<IUnknown*> mDeferredRelease[FramesInFlight];

   U64 mCbvAddress[4][4];              ///< [GFXD3D12Shader::Stage][b#]
   U32 mCbvDirty;                      ///< bit per stage

   /// Bound buffers: GFXDevice holds the references; their GPU addresses are
   /// read at draw time (a volatile buffer moves with every lock).
   class GFXD3D12VertexBuffer* mCurrentVB[VERTEX_STREAM_COUNT];
   U32 mVBFrequency[VERTEX_STREAM_COUNT];
   class GFXD3D12PrimitiveBuffer* mCurrentIB;
   U64 mListSerial;

   // Drawing state
   GFXShaderRef mCurrentShader;
   GFXShaderRef mGenericShader[GS_COUNT];
   GFXShaderConstBufferRef mGenericShaderBuffer[GS_COUNT];
   GFXShaderConstHandle* mModelViewProjSC[GS_COUNT];
   class GFXD3D12StateBlock* mStateBlock;
   const class GFXD3D12VertexDecl* mVertexDecl;
   U32 mCurrentRtvFormats[8];

   ID3D12RootSignature* mRootSignature;
   struct ViewPage
   {
      ID3D12DescriptorHeap* heap;
      U32 used;
      U32 persistentGen;   ///< mPersistentGen when the persistent views were copied in
   };
   Vector<ViewPage> mViewPages[FramesInFlight];
   U32 mViewPage;                      ///< page in use in the current slot
   U32 mViewDescSize;
   ID3D12DescriptorHeap* mSamplerHeap; ///< shader visible
   U32 mSamplerUsed;
   U32 mSamplerDescSize;
   U32 mSamplerGeneration;             ///< changes when the sampler heap is replaced
   Map<U64, U32> mSamplerTables;       ///< sampler key -> first slot
   Map<U64, ID3D12PipelineState*> mPipelines;
   U32 mNullSrv;                       ///< CPU SRV slot for texture units with nothing bound (2D)
   U32 mNullSrvs[11];                  ///< null views by D3D12_SRV_DIMENSION (TEXTURECUBEARRAY is 10)
   U8 mSrvDims[MaxSrvs];               ///< each SRV slot's view dimension
   U64 mTableDimKey;                   ///< texture kinds of the shader the table was written for
   ID3D12Resource* mNullCbvBuffer;     ///< zeros, for root CBVs nothing was set to
   U64 mNullCbv;

   // What the open command list has bound
   bool mHeapsBound;
   bool mRootSignatureBound;
   ID3D12PipelineState* mBoundPipeline;
   U32 mBoundTopology;
   U32 mBoundSamplerTable;
   U32 mBoundStencilRef;
   bool mScissorSet;

   ID3D12DescriptorHeap* mRtvHeap;
   U32 mRtvDescSize;
   Vector<U32> mFreeRtvs;
   U64 mCurrentRtvs[8];
   U32 mCurrentRtvCount;
   U64 mCurrentDsv;
   U32 mCurrentDsvFormat;
   bool mCurrentDsvStencil;
   /// Images bound by the last setRenderTargetViews (colour, then depth).
   class GFXD3D12Image* mTargetImages[9];
   U32 mTargetImageCount;
   class GFXD3D12Image* mDefaultDepth;
   /// Puts the bound images back in the read state and forgets them.
   void _releaseTargetImages();

   ID3D12DescriptorHeap* mDsvHeap;
   U32 mDsvDescSize;
   Vector<U32> mFreeDsvs;

   ID3D12DescriptorHeap* mSrvHeap;     ///< CPU only
   U32 mSrvDescSize;
   Vector<U32> mFreeSrvs;
   U32 mCurrentSrv[GFX_TEXTURE_STAGE_COUNT];
   bool mSrvDirty;

   bool mDebugLayer;
   bool mAllowTearing;
   U32 mDebugCallbackCookie;
   U32 mDebugMessages;                 ///< errors and warnings the debug layer sent
   U32 mVideoMemoryMB;                 ///< the adapter's dedicated video memory, for the card profiler
   String mDriverVersion;              ///< the user-mode driver's version, a.b.c.d

   // The capability gate (WORKLIST.md, decision 1), logged at start.
   U32 mFeatureLevel;
   U32 mRaytracingTier;
   U32 mShaderModel;
   U32 mBindingTier;
   bool mPassesRtGate;

public:
   /// The debug layer's message callback counts what it logs here.
   void noteDebugMessage() { mDebugMessages++; }

   /// One declaration per vertex format, keyed by its description; owned.
   typedef Map<String, GFXVertexDecl*> VertexDeclMap;
   VertexDeclMap mVertexDecls;
};

#endif // _GFXD3D12DEVICE_H_
