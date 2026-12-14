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
#include "core/util/tDictionary.h"

struct GFXMetalNative;
class GFXMetalWindowTarget;

/// Metal GFX device, in progress (STATUS.md lists the milestones, ending
/// with Metal ray tracing).
///
/// The device, its command queue, frames in flight and the window targets'
/// CAMetalLayers are real: the window is cleared and presented each frame.
/// Drawing, shaders and resources still keep only the bookkeeping GFXDevice
/// needs and return safe defaults (see GFXMETAL_NOT_IMPLEMENTED).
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

   // Debug events (encoder debug groups later)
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
   void drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount) override;
   void drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                             U32 startIndex, U32 primitiveCount) override;
   void setClipRect(const RectI& rect) override;
   const RectI& getClipRect() const override { return mClipRect; }

   /// The device's Metal objects (gfxMetalNative.h).
   GFXMetalNative* getNative() const { return mNative; }

   /// Makes this frame's command buffer (GFXMetalNative::commands) if it
   /// has none yet, first waiting for a frame in flight to finish if both
   /// are busy.
   void ensureCommandBuffer();
   /// Presents the window target's drawable with this frame's commands and
   /// commits them: the frame ends here.
   void presentWindow(GFXMetalWindowTarget* target);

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
   /// Clears the window target's drawable (a render pass that only loads
   /// the clear colour and stores it).
   void _clearWindow(GFXMetalWindowTarget* target, const LinearColorF& color);

   GFXMetalNative* mNative;
   /// A GPU error has been reported; later ones aren't.
   bool mReportedGpuError;
   U32 mAdapterIndex;
   F32 mPixVersion;
   RectI mClipRect;

   /// One declaration per vertex format, keyed by its description; owned.
   typedef Map<String, GFXVertexDecl*> VertexDeclMap;
   VertexDeclMap mVertexDecls;
};

#endif // _GFXMETALDEVICE_H_
