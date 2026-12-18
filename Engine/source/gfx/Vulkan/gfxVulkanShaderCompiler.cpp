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
#include "gfx/Vulkan/gfxVulkanShaderCompiler.h"

#include "core/util/path.h"
#include "core/volume.h"
#include "console/console.h"
#include "console/engineAPI.h"
#include "core/strings/stringUnit.h"
#include "core/util/tDictionary.h"

#include <string>
#include <vector>

#ifdef _WIN32
// dxcapi.h takes COM (IUnknown, REFCLSID, BOOL...) from the Windows headers.
#include "platform/tmm_off.h"
#include <windows.h>
#include <unknwn.h>
#include "platform/tmm_on.h"
#else
// DXC's COM emulation for non-Windows platforms.
#include <directx-dxc/WinAdapter.h>
#endif
#include <directx-dxc/dxcapi.h>

/// For DXIL (D3D12), each file of a compile (the main file and what it
/// includes) is rewritten where the Vulkan shaders use what DXIL lacks:
///
/// - vk::RawBufferLoad<T> / vk::RawBufferStore<T>: HLSL there can't load
///   from an address, so these become functions that read the D3D12
///   device's addressable memory through ResourceDescriptorHeap (shader
///   model 6.6). An address there is a raw buffer view's index in the
///   shader-visible heap (high word) and a byte offset (low word); the view
///   is a ByteAddressBuffer, its UAV the next descriptor, and bit 31 of the
///   index marks memory with no UAV (upload memory). Compute shaders read
///   through the UAV (the memory is in the unordered access state while they
///   run), other stages through the view.
/// - Unbounded arrays in space2 (the bindless tables, Texture2D at t0 and
///   TextureCube at t1): DXIL allows one unbounded range per space, so each
///   becomes a function that takes its element from ResourceDescriptorHeap at
///   TORQUE_BINDLESS_T<n>_BASE (the device's macro) plus the index, and
///   name[i] becomes torqueBindless_name(i).
///
/// The helpers go at the top of the main file, compiled only at shader
/// model 6.6 and up.
struct DxilRewrite
{
   bool compute;
   std::vector<std::string> bindless;   ///< array names seen so far
};
#ifdef _MSC_VER
static __declspec(thread) DxilRewrite* sDxilRewrite = NULL;
#else
static __thread DxilRewrite* sDxilRewrite = NULL;
#endif

static bool isIdentChar(char ch)
{
   return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
}

static void rewriteRawCalls(std::string& text)
{
   if (text.find("vk::RawBuffer") == std::string::npos)
      return;
   std::string out;
   out.reserve(text.size() + 256);
   size_t pos = 0;
   for (;;)
   {
      const size_t at = text.find("vk::RawBuffer", pos);
      if (at == std::string::npos)
      {
         out.append(text, pos, std::string::npos);
         break;
      }
      out.append(text, pos, at - pos);
      size_t p = at + 13;   // after "vk::RawBuffer"
      const bool isStore = text.compare(p, 5, "Store") == 0;
      const bool isLoad = text.compare(p, 4, "Load") == 0;
      if (!isStore && !isLoad)
      {
         out.append("vk::RawBuffer");
         pos = p;
         continue;
      }
      p += isStore ? 5 : 4;
      std::string type = "uint";
      size_t q = p;
      while (q < text.size() && (text[q] == ' ' || text[q] == '\t'))
         q++;
      if (q < text.size() && text[q] == '<')
      {
         const size_t close = text.find('>', q);
         if (close != std::string::npos)
         {
            type.clear();
            for (size_t i = q + 1; i < close; i++)
               if (text[i] != ' ' && text[i] != '\t')
                  type += text[i];
            p = close + 1;
         }
      }
      out.append(isStore ? "torqueRawStore_" : "torqueRawLoad_");
      out.append(type);
      pos = p;
   }
   text.swap(out);
}

/// "Type name[] : register(tN, space2);" becomes the accessor function.
static void rewriteBindlessDecls(std::string& text, DxilRewrite& state)
{
   size_t pos = 0;
   for (;;)
   {
      const size_t at = text.find("space2", pos);
      if (at == std::string::npos)
         return;
      pos = at + 6;
      const size_t stmtEnd = text.find(';', at);
      const size_t reg = text.rfind("register", at);
      const size_t brackets = text.rfind("[]", at);
      if (stmtEnd == std::string::npos || reg == std::string::npos || brackets == std::string::npos ||
          brackets > reg)
         continue;
      // The register: tN.
      size_t r = text.find('(', reg);
      if (r == std::string::npos || r > at)
         continue;
      r++;
      while (r < at && (text[r] == ' ' || text[r] == '\t'))
         r++;
      if (text[r] != 't')
         continue;
      std::string slot;
      for (size_t i = r + 1; i < at && text[i] >= '0' && text[i] <= '9'; i++)
         slot += text[i];
      // The name and the type before it, on the same line.
      size_t nameEnd = brackets;
      while (nameEnd > 0 && (text[nameEnd - 1] == ' ' || text[nameEnd - 1] == '\t'))
         nameEnd--;
      size_t nameStart = nameEnd;
      while (nameStart > 0 && isIdentChar(text[nameStart - 1]))
         nameStart--;
      size_t typeEnd = nameStart;
      while (typeEnd > 0 && (text[typeEnd - 1] == ' ' || text[typeEnd - 1] == '\t'))
         typeEnd--;
      size_t lineStart = text.rfind('\n', typeEnd);
      lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
      std::string type = text.substr(lineStart, typeEnd - lineStart);
      while (!type.empty() && (type[0] == ' ' || type[0] == '\t'))
         type.erase(0, 1);
      const std::string name = text.substr(nameStart, nameEnd - nameStart);
      if (slot.empty() || name.empty() || type.empty())
         continue;

      const std::string fn = type + " torqueBindless_" + name + "(uint i) { " + type +
                             " t = ResourceDescriptorHeap[NonUniformResourceIndex(TORQUE_BINDLESS_T" + slot +
                             "_BASE + i)]; return t; }";
      text.replace(lineStart, stmtEnd + 1 - lineStart, fn);
      state.bindless.push_back(name);
      pos = lineStart + fn.size();
   }
}

/// name[i] (for the arrays above) becomes torqueBindless_name(i).
static void rewriteBindlessUses(std::string& text, const DxilRewrite& state)
{
   for (size_t n = 0; n < state.bindless.size(); n++)
   {
      const std::string& name = state.bindless[n];
      size_t pos = 0;
      for (;;)
      {
         const size_t at = text.find(name, pos);
         if (at == std::string::npos)
            break;
         pos = at + name.size();
         if ((at > 0 && isIdentChar(text[at - 1])) || pos >= text.size())
            continue;
         size_t b = pos;
         while (b < text.size() && (text[b] == ' ' || text[b] == '\t'))
            b++;
         if (b >= text.size() || text[b] != '[')
            continue;
         int depth = 0;
         size_t close = b;
         for (; close < text.size(); close++)
         {
            if (text[close] == '[')
               depth++;
            else if (text[close] == ']' && --depth == 0)
               break;
         }
         if (close >= text.size())
            break;
         text[close] = ')';
         text.replace(at, b + 1 - at, "torqueBindless_" + name + "(");
         pos = at;
      }
   }
}

static void rewriteForDxil(std::string& text, DxilRewrite& state)
{
   rewriteRawCalls(text);
   rewriteBindlessDecls(text, state);
   rewriteBindlessUses(text, state);
}

static std::string dxilPrelude(bool compute)
{
   std::string prelude =
      "#if __SHADER_TARGET_MAJOR > 6 || (__SHADER_TARGET_MAJOR == 6 && __SHADER_TARGET_MINOR >= 6)\n"
      "uint torqueRawView(uint64_t a) { return uint(a >> 32) & 0x7FFFFFFFu; }\n"
      "bool torqueRawHasUav(uint64_t a) { return (uint(a >> 32) & 0x80000000u) == 0u; }\n";
   struct Kind { const char* type; const char* load; const char* store; const char* fromU; };
   static const Kind kinds[] = {
      { "uint", "Load", "Store", "" }, { "uint2", "Load2", "Store2", "" },
      { "uint3", "Load3", "Store3", "" }, { "uint4", "Load4", "Store4", "" },
      { "float", "Load", "Store", "asfloat" }, { "float2", "Load2", "Store2", "asfloat" },
      { "float3", "Load3", "Store3", "asfloat" }, { "float4", "Load4", "Store4", "asfloat" },
      { "int", "Load", "Store", "asint" }, { "int2", "Load2", "Store2", "asint" },
      { "int3", "Load3", "Store3", "asint" }, { "int4", "Load4", "Store4", "asint" },
   };
   for (U32 i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
   {
      const Kind& k = kinds[i];
      const std::string t = k.type;
      std::string f = t + " torqueRawLoad_" + t + "(uint64_t a, uint align)\n{\n";
      if (compute)
         f += std::string("   if (torqueRawHasUav(a))\n   {\n")
            + "      RWByteAddressBuffer rw = ResourceDescriptorHeap[NonUniformResourceIndex(torqueRawView(a) + 1u)];\n"
            + "      return " + k.fromU + "(rw." + k.load + "(uint(a)));\n   }\n";
      f += std::string("   ByteAddressBuffer ro = ResourceDescriptorHeap[NonUniformResourceIndex(torqueRawView(a))];\n")
         + "   return " + k.fromU + "(ro." + k.load + "(uint(a)));\n}\n";
      f += t + " torqueRawLoad_" + t + "(uint64_t a) { return torqueRawLoad_" + t + "(a, 4u); }\n";
      f += "void torqueRawStore_" + t + "(uint64_t a, " + t + " v, uint align)\n{\n"
         + "   RWByteAddressBuffer rw = ResourceDescriptorHeap[NonUniformResourceIndex(torqueRawView(a) + 1u)];\n"
         + "   rw." + k.store + "(uint(a), asuint(v));\n}\n";
      f += "void torqueRawStore_" + t + "(uint64_t a, " + t + " v) { torqueRawStore_" + t + "(a, v, 4u); }\n";
      prelude += f;
   }
   prelude += "#endif\n#line 1\n";
   return prelude;
}
namespace
{
   /// UTF-8 to wide string. Shader paths and macros are ASCII in practice;
   /// anything else is decoded as UTF-8.
   std::wstring toWide(const char* s)
   {
      std::wstring out;
      const U8* p = (const U8*)s;
      while (*p)
      {
         U32 c = *p++;
         if (c >= 0xC0)
         {
            const U32 extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= (0x3F >> extra);
            for (U32 i = 0; i < extra && (*p & 0xC0) == 0x80; i++)
               c = (c << 6) | (*p++ & 0x3F);
         }
         if (sizeof(wchar_t) == 2 && c > 0xFFFF)
         {
            c -= 0x10000;
            out.push_back(wchar_t(0xD800 + (c >> 10)));
            out.push_back(wchar_t(0xDC00 + (c & 0x3FF)));
         }
         else
            out.push_back(wchar_t(c));
      }
      return out;
   }

   String toUTF8(const wchar_t* s)
   {
      std::string out;
      for (; *s; s++)
      {
         U32 c = U32(*s);
         if (sizeof(wchar_t) == 2 && c >= 0xD800 && c < 0xDC00 && s[1])
         {
            c = 0x10000 + ((c - 0xD800) << 10) + (U32(s[1]) - 0xDC00);
            s++;
         }
         if (c < 0x80)
            out.push_back(char(c));
         else if (c < 0x800)
         {
            out.push_back(char(0xC0 | (c >> 6)));
            out.push_back(char(0x80 | (c & 0x3F)));
         }
         else if (c < 0x10000)
         {
            out.push_back(char(0xE0 | (c >> 12)));
            out.push_back(char(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(char(0x80 | (c & 0x3F)));
         }
         else
         {
            out.push_back(char(0xF0 | (c >> 18)));
            out.push_back(char(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(char(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(char(0x80 | (c & 0x3F)));
         }
      }
      return String(out.c_str());
   }

   /// DXC never sees a Torque mount ("shadergen:/x.h"): on Windows its path
   /// code takes "shadergen:" for a drive and hands the include handler
   /// ".\shadergen:." with the file name gone (then crashes in Compile).
   /// Mount prefixes become a plain directory, "__mount_shadergen/x.h", in
   /// the file name and in every #include; the handler maps them back.
   const char* const sMountDir = "__mount_";

   std::string hideMounts(const char* text, size_t size)
   {
      std::string out;
      out.reserve(size + 64);
      size_t i = 0;
      while (i < size)
      {
         // A quote, then a name of 2+ word characters, then ":/".
         if (text[i] == '"' || i == 0)
         {
            const size_t nameStart = text[i] == '"' ? i + 1 : i;
            size_t j = nameStart;
            while (j < size && (isalnum((U8)text[j]) || text[j] == '_'))
               j++;
            if (j - nameStart >= 2 && j + 1 < size && text[j] == ':' && text[j + 1] == '/')
            {
               out.append(text + i, nameStart - i);
               out.append(sMountDir);
               out.append(text + nameStart, j - nameStart);
               out.push_back('/');
               i = j + 2;
               continue;
            }
         }
         out.push_back(text[i++]);
      }
      return out;
   }

   /// "dir/__mount_shadergen/x.h" back to "shadergen:/x.h". The last mount
   /// wins: DXC first tries an include beside the including file, which may
   /// itself sit under a mount ("__mount_shadergen/a/__mount_shadergen/x.h").
   String showMounts(const String& path)
   {
      const std::string s(path.c_str());
      const size_t at = s.rfind(sMountDir);
      if (at == std::string::npos)
         return path;
      String rest = String(s.c_str() + at + dStrlen(sMountDir));
      const String::SizeType slash = rest.find('/');
      if (slash == String::NPos)
         return path;
      return rest.substr(0, slash) + ":/" + rest.substr(slash + 1);
   }

   /// DXC hands includes to the handler as "<including file's dir>/<name>".
   /// Turn that back into something Torque's file system can open: drop
   /// "./" segments, and keep a mount path such as "shadergen:/x.h" whole.
   String normalizeIncludePath(const String& raw)
   {
      String path = raw;
      path.replace('\\', '/');
      path = showMounts(path);

      // A Torque mount ("name:/...") somewhere after a joined directory.
      const String::SizeType mount = path.find(":/");
      if (mount != String::NPos && mount > 0)
      {
         String::SizeType start = mount;
         while (start > 0 && path[start - 1] != '/')
            start--;
         if (start > 0)
            path = path.substr(start);
      }

      while (path.find("./") == 0)
         path = path.substr(2);
      path.replace("/./", "/");
      return Torque::Path::CompressPath(path);
   }

   class IncludeHandler : public IDxcIncludeHandler
   {
   public:
      IncludeHandler(IDxcUtils* utils, Vector<String>* opened) : mUtils(utils), mOpened(opened), mRefs(1) {}

      HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource) override
      {
         *ppIncludeSource = NULL;
         String path = normalizeIncludePath(toUTF8(pFilename));

         void* data = NULL;
         U32 size = 0;
         String foundPath = path;
         if (!Torque::FS::ReadFile(path, data, size, true))
         {
            // DXC joins the include onto the including file's directory.
            // Like the D3D11 include handler, fall back to the include as
            // written, which Torque resolves from the game root: drop the
            // mount and then leading directories until a file is found
            // ("core/postFX/scripts/Fog/core/rendering/shaders/postFx.hlsl").
            String rest = path;
            const String::SizeType mount = rest.find(":/");
            if (mount != String::NPos)
               rest = rest.substr(mount + 2);
            bool found = Torque::FS::ReadFile(rest, data, size, true);
            while (!found)
            {
               const String::SizeType slash = rest.find('/');
               if (slash == String::NPos)
               {
                  Con::warnf("GFXVulkanShaderCompiler: include '%s' (as '%s') not found", toUTF8(pFilename).c_str(), path.c_str());
                  return E_FAIL; // DXC goes on to its other search paths
               }
               rest = rest.substr(slash + 1);
               found = Torque::FS::ReadFile(rest, data, size, true);
            }
            foundPath = rest;
         }
         if (mOpened && !mOpened->contains(foundPath))
            mOpened->push_back(foundPath);

         std::string text = hideMounts((const char*)data, size);
         delete[] (U8*)data;
         if (sDxilRewrite)
            rewriteForDxil(text, *sDxilRewrite);
         IDxcBlobEncoding* blob = NULL;
         const HRESULT hr = mUtils->CreateBlob(text.data(), (UINT32)text.size(), DXC_CP_UTF8, &blob);
         if (FAILED(hr))
            return hr;
         *ppIncludeSource = blob;
         return S_OK;
      }

      HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
      {
         if (riid == __uuidof(IDxcIncludeHandler) || riid == __uuidof(IUnknown))
         {
            *ppvObject = static_cast<IDxcIncludeHandler*>(this);
            AddRef();
            return S_OK;
         }
         *ppvObject = NULL;
         return E_NOINTERFACE;
      }
      ULONG STDMETHODCALLTYPE AddRef() override { return ++mRefs; }
      ULONG STDMETHODCALLTYPE Release() override
      {
         const ULONG refs = --mRefs;
         if (refs == 0)
            delete this;
         return refs;
      }

   private:
      virtual ~IncludeHandler() {}
      IDxcUtils* mUtils;
      Vector<String>* mOpened;   ///< Every include opened, as Torque's file system found it.
      ULONG mRefs;
   };

   IDxcUtils* sUtils = NULL;
   IDxcCompiler3* sCompiler = NULL;
   bool sTried = false;

   bool loadDXC()
   {
      if (sTried)
         return sCompiler != NULL;
      sTried = true;
      if (FAILED(DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils), (void**)&sUtils)) ||
          FAILED(DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), (void**)&sCompiler)))
      {
         Con::errorf("Vulkan: could not create the DirectX Shader Compiler");
         if (sUtils) sUtils->Release();
         sUtils = NULL;
         sCompiler = NULL;
         return false;
      }
      return true;
   }
}

bool GFXVulkanShaderCompiler::isAvailable()
{
   return loadDXC();
}

/// Storage images get an Unknown format so an RWTexture2D<float4> binds to
/// any colour format, as a D3D11 UAV does; DXC otherwise infers one from the
/// element type (Rgba32f). Newer DXC has -fspv-use-unknown-image-format for
/// this, but the one linked may predate it.
static void useUnknownStorageFormats(Vector<U32>& spirv)
{
   enum { OpCapability = 17, OpTypeImage = 25 };
   enum { CapStorageImageReadWithoutFormat = 55, CapStorageImageWriteWithoutFormat = 56 };
   if (spirv.size() < 5)
      return;

   bool patched = false, hasRead = false, hasWrite = false;
   for (U32 i = 5; i < spirv.size();)
   {
      const U32 op = spirv[i] & 0xFFFF;
      const U32 count = spirv[i] >> 16;
      if (count == 0 || i + count > spirv.size())
         return; // malformed; leave it to the driver to reject
      if (op == OpCapability && count == 2)
      {
         hasRead |= spirv[i + 1] == CapStorageImageReadWithoutFormat;
         hasWrite |= spirv[i + 1] == CapStorageImageWriteWithoutFormat;
      }
      // OpTypeImage: result, sampled type, dim, depth, arrayed, MS, sampled, format
      else if (op == OpTypeImage && count >= 9 && spirv[i + 7] == 2 && spirv[i + 8] != 0)
      {
         spirv[i + 8] = 0;
         patched = true;
      }
      i += count;
   }
   if (!patched)
      return;

   // Capabilities come first, so they can go right after the header.
   const U32 capOp = (2 << 16) | OpCapability;
   if (!hasWrite)
   {
      spirv.insert(5, CapStorageImageWriteWithoutFormat);
      spirv.insert(5, capOp);
   }
   if (!hasRead)
   {
      spirv.insert(5, CapStorageImageReadWithoutFormat);
      spirv.insert(5, capOp);
   }
}

/// One DXC run of an HLSL file: the arguments both targets share, then the
/// target's own. Returns the result (the caller releases it), or NULL with
/// outLog saying why.
static IDxcResult* runDxc(const String& path, const char* profile, const Vector<GFXVulkanShaderCompiler::Macro>& macros,
                          const std::vector<std::wstring>& targetArgs, String& outLog, Vector<String>* outIncludes,
                          bool dxil = false)
{
   outLog = String::EmptyString;
   if (!loadDXC())
   {
      outLog = "DXC is not available";
      return NULL;
   }

   void* source = NULL;
   U32 sourceSize = 0;
   if (!Torque::FS::ReadFile(path, source, sourceSize, true))
   {
      outLog = String::ToString("could not read '%s'", path.c_str());
      return NULL;
   }

   std::string text = hideMounts((const char*)source, sourceSize);
   delete[] (U8*)source;
   std::string targetProfile = profile;
   DxilRewrite rewrite;
   rewrite.compute = targetProfile.compare(0, 2, "cs") == 0;
   if (dxil)
   {
      rewriteForDxil(text, rewrite);
      text = dxilPrelude(rewrite.compute) + text;
   }

   // std::vector: Torque's Vector moves elements with memcpy, which breaks
   // std::wstring's small-string buffer.
   std::vector<std::wstring> args;
   args.push_back(toWide(hideMounts(path.c_str(), path.length()).c_str()));
   args.push_back(L"-E"); args.push_back(L"main");
   args.push_back(L"-T"); args.push_back(toWide(targetProfile.c_str()));
   args.push_back(L"-HV"); args.push_back(L"2018");
   args.insert(args.end(), targetArgs.begin(), targetArgs.end());
   args.push_back(L"-Wno-ignored-attributes");
#ifdef TORQUE_DEBUG
   args.push_back(L"-Zi");
   args.push_back(L"-Od");
#endif
   for (U32 i = 0; i < macros.size(); i++)
   {
      String define = macros[i].name;
      if (macros[i].value.isNotEmpty())
         define += "=" + macros[i].value;
      args.push_back(L"-D");
      args.push_back(toWide(define.c_str()));
   }

   Vector<LPCWSTR> argPtrs;
   for (U32 i = 0; i < args.size(); i++)
      argPtrs.push_back(args[i].c_str());

   DxcBuffer buffer;
   buffer.Ptr = text.data();
   buffer.Size = text.size();
   buffer.Encoding = DXC_CP_UTF8;

   IncludeHandler* includes = new IncludeHandler(sUtils, outIncludes);
   IDxcResult* result = NULL;
   sDxilRewrite = dxil ? &rewrite : NULL;   // included files too
   HRESULT hr = sCompiler->Compile(&buffer, argPtrs.address(), argPtrs.size(), includes, __uuidof(IDxcResult), (void**)&result);
   // Debugging the DXIL rewrite: TORQUE_DXIL_DUMP names a folder that gets
   // each compile's preprocessed source (rewritten includes and all).
   const char* dumpDir = dxil ? getenv("TORQUE_DXIL_DUMP") : NULL;
   if (dumpDir && *dumpDir)
   {
      std::vector<LPCWSTR> pre(argPtrs.address(), argPtrs.address() + argPtrs.size());
      pre.push_back(L"-P");
      IDxcResult* preResult = NULL;
      if (SUCCEEDED(sCompiler->Compile(&buffer, pre.data(), (UINT32)pre.size(), includes, __uuidof(IDxcResult),
                                       (void**)&preResult)) && preResult)
      {
         IDxcBlobUtf8* hlsl = NULL;
         if (SUCCEEDED(preResult->GetOutput(DXC_OUT_HLSL, __uuidof(IDxcBlobUtf8), (void**)&hlsl, NULL)) && hlsl)
         {
            String name = Torque::Path(path).getFileName();
            for (U32 i = 0; i < macros.size(); i++)
               if (macros[i].name.find("TORQUE_") != 0)
                  name += "_" + macros[i].name + macros[i].value;
            const String out = String::ToString("%s/%s_%s.hlsl", dumpDir, name.c_str(), targetProfile.c_str());
            if (FILE* f = fopen(out.c_str(), "wb"))
            {
               fwrite(hlsl->GetStringPointer(), 1, hlsl->GetStringLength(), f);
               fclose(f);
            }
            hlsl->Release();
         }
         preResult->Release();
      }
   }
   sDxilRewrite = NULL;
   includes->Release();

   if (FAILED(hr) || !result)
   {
      outLog = "DXC Compile call failed";
      return NULL;
   }

   IDxcBlobUtf8* errors = NULL;
   if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8), (void**)&errors, NULL)) && errors)
   {
      if (errors->GetStringLength() > 0)
         outLog = String(errors->GetStringPointer(), errors->GetStringLength());
      errors->Release();
   }

   HRESULT status = E_FAIL;
   result->GetStatus(&status);
   if (FAILED(status))
   {
      result->Release();
      return NULL;
   }
   return result;
}

/// A DXC output blob's bytes, appended to out.
static bool takeOutput(IDxcResult* result, DXC_OUT_KIND kind, Vector<U8>& out)
{
   out.clear();
   IDxcBlob* blob = NULL;
   if (FAILED(result->GetOutput(kind, __uuidof(IDxcBlob), (void**)&blob, NULL)) || !blob)
      return false;
   out.setSize((U32)blob->GetBufferSize());
   if (out.size())
      dMemcpy(out.address(), blob->GetBufferPointer(), out.size());
   blob->Release();
   return !out.empty();
}

bool GFXVulkanShaderCompiler::compile(const String& path, const char* profile, const Vector<Macro>& macros,
                                      U32 cbufferBase, Vector<U32>& outSpirv, String& outLog,
                                      Vector<String>* outIncludes)
{
   outSpirv.clear();

   const String bBase = String::ToString("%u", cbufferBase);
   const String tBase = String::ToString("%u", (U32)TextureCompileBase);
   const String sBase = String::ToString("%u", (U32)SamplerCompileBase);
   const String uBase = String::ToString("%u", (U32)UavCompileBase);

   std::vector<std::wstring> args;
   args.push_back(L"-spirv");
   args.push_back(L"-fspv-target-env=vulkan1.3");
   args.push_back(L"-fvk-use-dx-layout");
   args.push_back(L"-fvk-b-shift"); args.push_back(toWide(bBase.c_str())); args.push_back(L"0");
   args.push_back(L"-fvk-t-shift"); args.push_back(toWide(tBase.c_str())); args.push_back(L"0");
   args.push_back(L"-fvk-s-shift"); args.push_back(toWide(sBase.c_str())); args.push_back(L"0");
   args.push_back(L"-fvk-u-shift"); args.push_back(toWide(uBase.c_str())); args.push_back(L"0");
   args.push_back(L"-fvk-bind-globals"); args.push_back(toWide(bBase.c_str())); args.push_back(L"0");

   IDxcResult* result = runDxc(path, profile, macros, args, outLog, outIncludes);
   if (!result)
      return false;

   Vector<U8> code;
   bool ok = takeOutput(result, DXC_OUT_OBJECT, code);
   result->Release();
   if (ok)
   {
      const U32 words = code.size() / sizeof(U32);
      outSpirv.setSize(words);
      dMemcpy(outSpirv.address(), code.address(), words * sizeof(U32));
      ok = !outSpirv.empty();
   }
   if (ok)
      useUnknownStorageFormats(outSpirv);
   return ok;
}

bool GFXVulkanShaderCompiler::compileDxil(const String& path, const char* profile, const Vector<Macro>& macros,
                                          Vector<U8>& outDxil, Vector<U8>& outReflection, String& outLog,
                                          Vector<String>* outIncludes)
{
   outDxil.clear();
   outReflection.clear();

   // Reflection in its own part (-Qstrip_reflect keeps it out of the DXIL
   // the driver gets); -Qembed_debug only matters with -Zi.
   std::vector<std::wstring> args;
   args.push_back(L"-Qstrip_reflect");
#ifdef TORQUE_DEBUG
   args.push_back(L"-Qembed_debug");
#endif

   IDxcResult* result = runDxc(path, profile, macros, args, outLog, outIncludes, true);
   if (!result)
      return false;
   const bool ok = takeOutput(result, DXC_OUT_OBJECT, outDxil) && takeOutput(result, DXC_OUT_REFLECTION, outReflection);
   result->Release();
   if (!ok && outLog.isEmpty())
      outLog = "DXC produced no DXIL or no reflection";
   return ok;
}

bool GFXVulkanShaderCompiler::createReflection(const Vector<U8>& reflection, const void* iid, void** outInterface)
{
   *outInterface = NULL;
   if (!loadDXC() || reflection.empty())
      return false;
   DxcBuffer buffer;
   buffer.Ptr = reflection.address();
   buffer.Size = reflection.size();
   buffer.Encoding = 0;
   return SUCCEEDED(sUtils->CreateReflection(&buffer, *(const IID*)iid, outInterface));
}

//-----------------------------------------------------------------------------

DefineEngineFunction(dxilCompileFile, bool, (const char* path, const char* profile, const char* defines), ("ps_6_0", ""),
   "Compiles an HLSL file to DXIL as the D3D12 device does, its rewrites for DXIL included (vk::RawBufferLoad, "
   "the bindless arrays), and prints the result and the compiler's log. So D3D12's shaders can be checked "
   "where there is no D3D12 (any device, -dedicated too).\n"
   "@param path     The .hlsl file (a Torque path).\n"
   "@param profile  vs_6_0, ps_6_0, cs_6_6...\n"
   "@param defines  Space-separated NAME=VALUE macros, as the device's: TORQUE_SM=50 TORQUE_D3D12=1, the "
   "TORQUE_BINDLESS_T0_BASE and T1_BASE of the D3D12 device, and the shader's own.\n"
   "@return True if it compiled.\n"
   "@ingroup GFX")
{
   if (!GFXVulkanShaderCompiler::isAvailable())
   {
      Con::errorf("dxilCompileFile: DXC isn't available");
      return false;
   }
   Vector<GFXVulkanShaderCompiler::Macro> macros;
   const U32 count = StringUnit::getUnitCount(defines, " \t\n");
   for (U32 i = 0; i < count; i++)
   {
      const String word = StringUnit::getUnit(defines, i, " \t\n");
      GFXVulkanShaderCompiler::Macro m;
      const S32 eq = word.find('=');
      m.name = eq < 0 ? word : word.substr(0, eq);
      m.value = eq < 0 ? String("1") : word.substr(eq + 1);
      macros.push_back(m);
   }
   Vector<U8> dxil, reflection;
   String log;
   const bool ok = GFXVulkanShaderCompiler::compileDxil(String(path), profile, macros, dxil, reflection, log);
   Con::printf("dxilCompileFile %s (%s): %s, %u bytes of DXIL", path, profile, ok ? "compiled" : "FAILED", dxil.size());
   if (log.isNotEmpty())
      Con::printf("%s", log.c_str());
   return ok;
}

//-----------------------------------------------------------------------------

namespace
{
   struct LoadedStage
   {
      String path;
      String stage;
      Vector<GFXVulkanShaderCompiler::Macro> macros;
   };
   Vector<LoadedStage> sLoadedStages;
   HashMap<String, bool> sLoadedKeys;
}

void GFXVulkanShaderCompiler::noteLoaded(const String& path, const char* stage, const Vector<Macro>& macros)
{
   String key = path + "|" + stage;
   for (U32 i = 0; i < macros.size(); i++)
      key += "|" + macros[i].name + "=" + macros[i].value;
   if (sLoadedKeys.find(key) != sLoadedKeys.end())
      return;
   sLoadedKeys.insert(key, true);
   LoadedStage loaded;
   loaded.path = path;
   loaded.stage = stage;
   loaded.macros = macros;
   sLoadedStages.push_back(loaded);
}

DefineEngineFunction(dxilCheckShaders, S32, (const char* defines), ("TORQUE_BINDLESS_T0_BASE=4096u TORQUE_BINDLESS_T1_BASE=20480u"),
   "Compiles every shader stage the Vulkan device has loaded this run to DXIL, as the D3D12 device would "
   "(shader model 6.6, TORQUE_SM=50 and TORQUE_D3D12=1 in place of TORQUE_VULKAN, the shader's own macros), "
   "and prints each that fails with the compiler's log. So a level played on Vulkan checks D3D12's shaders "
   "where there is no D3D12.\n"
   "@param defines  Space-separated NAME=VALUE macros added to each: by default the D3D12 device's bindless "
   "table bases (GFXD3D12Device::Bindless2DBase, BindlessCubeBase).\n"
   "@return The number that failed (-1 if DXC isn't available).\n"
   "@ingroup GFX")
{
   if (!GFXVulkanShaderCompiler::isAvailable())
   {
      Con::errorf("dxilCheckShaders: DXC isn't available");
      return -1;
   }
   Vector<GFXVulkanShaderCompiler::Macro> extra;
   const U32 count = StringUnit::getUnitCount(defines, " \t\n");
   for (U32 i = 0; i < count; i++)
   {
      const String word = StringUnit::getUnit(defines, i, " \t\n");
      GFXVulkanShaderCompiler::Macro m;
      const S32 eq = word.find('=');
      m.name = eq < 0 ? word : word.substr(0, eq);
      m.value = eq < 0 ? String("1") : word.substr(eq + 1);
      extra.push_back(m);
   }
   S32 failed = 0;
   for (U32 i = 0; i < sLoadedStages.size(); i++)
   {
      const LoadedStage& s = sLoadedStages[i];
      Vector<GFXVulkanShaderCompiler::Macro> macros;
      for (U32 k = 0; k < s.macros.size(); k++)
         if (s.macros[k].name != String("TORQUE_VULKAN") && s.macros[k].name != String("TORQUE_SM"))
            macros.push_back(s.macros[k]);
      GFXVulkanShaderCompiler::Macro sm = { "TORQUE_SM", "50" };
      GFXVulkanShaderCompiler::Macro d3d12 = { "TORQUE_D3D12", "1" };
      macros.push_back(sm);
      macros.push_back(d3d12);
      macros.merge(extra);
      const String profile = s.stage + "_6_6";
      Vector<U8> dxil, reflection;
      String log;
      if (!GFXVulkanShaderCompiler::compileDxil(s.path, profile.c_str(), macros, dxil, reflection, log))
      {
         failed++;
         Con::errorf("dxilCheckShaders: %s (%s) FAILED", s.path.c_str(), profile.c_str());
         if (log.isNotEmpty())
            Con::printf("%s", log.c_str());
      }
   }
   Con::printf("dxilCheckShaders: %d of %u stages failed", failed, sLoadedStages.size());
   return failed;
}
