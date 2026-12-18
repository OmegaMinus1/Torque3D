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

#ifndef _GFXVULKANSHADERCOMPILER_H_
#define _GFXVULKANSHADERCOMPILER_H_

#include "platform/platform.h"
#include "core/util/str.h"
#include "core/util/tVector.h"

/// Compiles an HLSL file to SPIR-V with the DirectX Shader Compiler.
///
/// Kept apart from the rest of the backend because DXC's headers bring in a
/// Windows compatibility layer (WinAdapter.h) on other platforms.
///
/// Register mapping at compile time (all in descriptor set 0):
///   b#  -> cbufferBase + #     ($Globals at cbufferBase)
///   t#  -> TextureCompileBase + #
///   s#  -> SamplerCompileBase + #
///   u#  -> UavCompileBase + #
/// GFXVulkanShader then moves textures, samplers and storage images to set 1.
/// space2 is left alone: it is the device's bindless table (set 2).
namespace GFXVulkanShaderCompiler
{
   enum
   {
      TextureCompileBase = 64,
      SamplerCompileBase = 96,
      UavCompileBase = 128,
   };

   struct Macro
   {
      String name;
      String value;
   };

   /// @param path         Torque path of the .hlsl file; includes resolve
   ///                     against it through Torque's file system.
   /// @param profile      vs_6_0, ps_6_0 or gs_6_0.
   /// @param cbufferBase  Binding of b0 for this stage.
   /// @param outIncludes  If given, every file the source included (nested ones too), as opened.
   bool compile(const String& path, const char* profile, const Vector<Macro>& macros, U32 cbufferBase,
                Vector<U32>& outSpirv, String& outLog, Vector<String>* outIncludes = NULL);

   /// The same HLSL to DXIL, for the D3D12 device: registers stay as written
   /// (the root signature maps them). The DXIL is signed when dxil.dll is
   /// next to dxcompiler. outReflection is the reflection part, for
   /// createReflection.
   /// @param profile  vs_6_0, ps_6_0, gs_6_0, cs_6_6...
   bool compileDxil(const String& path, const char* profile, const Vector<Macro>& macros,
                    Vector<U8>& outDxil, Vector<U8>& outReflection, String& outLog,
                    Vector<String>* outIncludes = NULL);

   /// An interface (ID3D12ShaderReflection: pass its IID) over a reflection
   /// part from compileDxil. @param iid  a const IID*.
   bool createReflection(const Vector<U8>& reflection, const void* iid, void** outInterface);

   /// True once DXC has loaded; false if the library is missing.
   bool isAvailable();

   /// A shader stage the Vulkan device loaded (its file, the stage's
   /// profile prefix, vs ps gs or cs, and its own and the global macros),
   /// kept so dxilCheckShaders() can compile the same set as D3D12 would.
   void noteLoaded(const String& path, const char* stage, const Vector<Macro>& macros);
}

#endif // _GFXVULKANSHADERCOMPILER_H_
