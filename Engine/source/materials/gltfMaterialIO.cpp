//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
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
#include "materials/gltfMaterialIO.h"

#include "materials/materialDefinition.h"
#include "core/volume.h"
#include "core/stream/fileStream.h"
#include "console/console.h"
#include "console/engineAPI.h"

#include "persistence/rapidjson/document.h"
#include "persistence/rapidjson/writer.h"
#include "persistence/rapidjson/prettywriter.h"
#include "persistence/rapidjson/stringbuffer.h"

#include <cstdlib>
#include <cstring>

using namespace rapidjson;

namespace
{
   const U32 kGlbMagic = 0x46546C67;   // "glTF"
   const U32 kChunkJson = 0x4E4F534A;  // "JSON"
   const char* const kEmissiveStrengthExt = "KHR_materials_emissive_strength";

   bool fail(String* outError, const String& message)
   {
      if (outError)
         *outError = message;
      return false;
   }

   // Members are looked up with FindMember, not operator[]: that one keeps a
   // static "null" for missing members, which Assimp's own copy of rapidjson
   // also defines (thread-local there), and the two can't link together.
   const Value& nullValue()
   {
      static const Value sNull;
      return sNull;
   }

   Value& at(Value& obj, const char* key)
   {
      Value::MemberIterator it = obj.FindMember(key);
      AssertFatal(it != obj.MemberEnd(), "GltfMaterialIO - missing member");
      return it->value;
   }

   const Value& at(const Value& obj, const char* key)
   {
      if (!obj.IsObject())
         return nullValue();
      Value::ConstMemberIterator it = obj.FindMember(key);
      return it == obj.MemberEnd() ? nullValue() : it->value;
   }

   U32 readU32(const U8* p)
   {
      return U32(p[0]) | (U32(p[1]) << 8) | (U32(p[2]) << 16) | (U32(p[3]) << 24);
   }

   void writeU32(Vector<U8>& out, U32 v)
   {
      for (U32 i = 0; i < 4; i++)
         out.push_back(U8(v >> (8 * i)));
   }

   /// A loaded file: its JSON as a document, and for a .glb everything after
   /// the JSON chunk, copied back unchanged.
   struct GltfFile
   {
      bool glb = false;
      bool pretty = false;
      Vector<U8> tail;
      Document doc;
   };

   bool load(const char* path, GltfFile& file, String* outError)
   {
      void* data = NULL;
      U32 size = 0;
      if (!Torque::FS::ReadFile(path, data, size) || !data)
         return fail(outError, String::ToString("can't read %s", path));

      const U8* bytes = static_cast<const U8*>(data);
      const char* json = reinterpret_cast<const char*>(bytes);
      U32 jsonLength = size;

      if (size >= 12 && readU32(bytes) == kGlbMagic)
      {
         file.glb = true;
         if (readU32(bytes + 4) != 2 || size < 20 || readU32(bytes + 16) != kChunkJson)
         {
            delete[] static_cast<U8*>(data);
            return fail(outError, String::ToString("%s is not a glTF 2 binary with a JSON chunk first", path));
         }
         jsonLength = readU32(bytes + 12);
         if (20 + jsonLength > size)
         {
            delete[] static_cast<U8*>(data);
            return fail(outError, String::ToString("%s: the JSON chunk runs past the end of the file", path));
         }
         json = reinterpret_cast<const char*>(bytes + 20);
         const U32 tailStart = 20 + jsonLength;
         file.tail.setSize(size - tailStart);
         if (file.tail.size())
            dMemcpy(file.tail.address(), bytes + tailStart, file.tail.size());
      }

      file.pretty = std::memchr(json, '\n', jsonLength) != NULL;
      // Full precision, so numbers this doesn't touch are written back as they were.
      file.doc.Parse<kParseFullPrecisionFlag>(json, jsonLength);
      delete[] static_cast<U8*>(data);

      if (file.doc.HasParseError() || !file.doc.IsObject())
         return fail(outError, String::ToString("%s: the glTF JSON doesn't parse", path));
      return true;
   }

   bool save(const char* path, GltfFile& file, String* outError)
   {
      StringBuffer buffer;
      if (file.pretty)
      {
         PrettyWriter<StringBuffer> writer(buffer);
         writer.SetIndent(' ', 2);
         file.doc.Accept(writer);
      }
      else
      {
         Writer<StringBuffer> writer(buffer);
         file.doc.Accept(writer);
      }

      Vector<U8> out;
      const U32 jsonLength = (U32)buffer.GetSize();
      if (file.glb)
      {
         // The JSON chunk is padded to 4 bytes with spaces.
         const U32 padded = (jsonLength + 3) & ~3u;
         writeU32(out, kGlbMagic);
         writeU32(out, 2);
         writeU32(out, 12 + 8 + padded + file.tail.size());
         writeU32(out, padded);
         writeU32(out, kChunkJson);
         for (U32 i = 0; i < jsonLength; i++)
            out.push_back(U8(buffer.GetString()[i]));
         for (U32 i = jsonLength; i < padded; i++)
            out.push_back(' ');
         for (U32 i = 0; i < file.tail.size(); i++)
            out.push_back(file.tail[i]);
      }
      else
      {
         for (U32 i = 0; i < jsonLength; i++)
            out.push_back(U8(buffer.GetString()[i]));
         if (file.pretty)
            out.push_back('\n');
      }

      // A temp file renamed into place, so a failed write leaves the original.
      const String tempPath = String(path) + ".tmp";
      FileStream stream;
      if (!stream.open(tempPath, Torque::FS::File::Write))
         return fail(outError, String::ToString("can't write %s", tempPath.c_str()));
      const bool written = stream.write(out.size(), out.address());
      stream.close();
      if (!written)
      {
         Torque::FS::Remove(tempPath);
         return fail(outError, String::ToString("can't write %s", tempPath.c_str()));
      }
      Torque::FS::Remove(path);
      if (!Torque::FS::Rename(tempPath, path))
         return fail(outError, String::ToString("can't replace %s (the new file is %s)", path, tempPath.c_str()));
      return true;
   }

   /// As the Assimp importer makes a name usable as an identifier.
   String cleanName(const char* name)
   {
      String out;
      for (const char* c = name; *c; c++)
         out += (dIsalnum(*c) || *c == '_') ? *c : '_';
      if (out.isNotEmpty() && out[0] >= '0' && out[0] <= '9')
         out.insert(0, '_');
      return out;
   }

   Value* findMaterial(Document& doc, const char* name, String* outError)
   {
      if (!doc.HasMember("materials") || !at(doc, "materials").IsArray() || at(doc, "materials").Empty())
      {
         fail(outError, "the file has no materials");
         return NULL;
      }
      Value& materials = at(doc, "materials");

      if (name[0] == '#')
      {
         const S32 index = dAtoi(name + 1);
         if (index >= 0 && index < (S32)materials.Size() && materials[index].IsObject())
            return &materials[index];
         fail(outError, String::ToString("there is no material %s", name));
         return NULL;
      }

      // The name itself, then the cleaned name Torque gave the material.
      for (int pass = 0; pass < 2; pass++)
      {
         for (SizeType i = 0; i < materials.Size(); i++)
         {
            Value& m = materials[i];
            if (!m.IsObject() || !m.HasMember("name") || !at(m, "name").IsString())
               continue;
            const char* fileName = at(m, "name").GetString();
            if (pass == 0 ? dStrcmp(fileName, name) == 0 : cleanName(fileName).equal(name))
               return &m;
         }
      }
      fail(outError, String::ToString("there is no material named %s", name));
      return NULL;
   }

   /// 6 significant digits, so 0.766f is written as 0.766.
   double tidy(F32 v)
   {
      char text[32];
      dSprintf(text, sizeof(text), "%.6g", v);
      return std::strtod(text, NULL);
   }

   Value& member(Value& obj, const char* key, Document::AllocatorType& a)
   {
      if (!obj.HasMember(key))
         obj.AddMember(Value(key, a), Value(), a);
      return at(obj, key);
   }

   void setNumber(Value& obj, const char* key, F32 v, Document::AllocatorType& a)
   {
      member(obj, key, a).SetDouble(tidy(v));
   }

   void setNumbers(Value& obj, const char* key, const F32* v, U32 count, Document::AllocatorType& a)
   {
      Value& arr = member(obj, key, a);
      arr.SetArray();
      for (U32 i = 0; i < count; i++)
         arr.PushBack(Value(tidy(v[i])), a);
   }

   F32 getNumber(const Value& obj, const char* key, F32 fallback)
   {
      const Value& v = at(obj, key);
      if (v.IsNumber())
         return (F32)v.GetDouble();
      return fallback;
   }

   void getNumbers(const Value& obj, const char* key, F32* out, U32 count)
   {
      const Value& arr = at(obj, key);
      if (!arr.IsArray())
         return;
      for (U32 i = 0; i < count && i < arr.Size(); i++)
         if (arr[i].IsNumber())
            out[i] = (F32)arr[i].GetDouble();
   }

   bool hasAsset(StringTableEntry id)
   {
      return id && id[0];
   }

   /// Lists @p ext in extensionsUsed while any material has it, and not after.
   void syncExtensionUsed(Document& doc, const char* ext)
   {
      bool used = false;
      if (doc.HasMember("materials") && at(doc, "materials").IsArray())
      {
         for (SizeType i = 0; i < at(doc, "materials").Size() && !used; i++)
         {
            const Value& m = at(doc, "materials")[i];
            used = m.IsObject() && m.HasMember("extensions") && at(m, "extensions").IsObject() &&
                   at(m, "extensions").HasMember(ext);
         }
      }

      Document::AllocatorType& a = doc.GetAllocator();
      if (used && !doc.HasMember("extensionsUsed"))
         doc.AddMember("extensionsUsed", Value(kArrayType), a);
      if (!doc.HasMember("extensionsUsed") || !at(doc, "extensionsUsed").IsArray())
         return;

      Value& list = at(doc, "extensionsUsed");
      for (Value::ValueIterator it = list.Begin(); it != list.End(); ++it)
      {
         if (it->IsString() && dStrcmp(it->GetString(), ext) == 0)
         {
            if (!used)
            {
               list.Erase(it);
               if (list.Empty())
                  doc.RemoveMember("extensionsUsed");
            }
            return;
         }
      }
      if (used)
         list.PushBack(Value(ext, a), a);
   }
}

bool GltfMaterialIO::isGltfPath(const char* path)
{
   const char* dot = path ? dStrrchr(path, '.') : NULL;
   return dot && (dStricmp(dot, ".gltf") == 0 || dStricmp(dot, ".glb") == 0);
}

bool GltfMaterialIO::listMaterials(const char* path, Vector<String>& outNames, String* outError)
{
   GltfFile file;
   if (!load(path, file, outError))
      return false;
   outNames.clear();
   if (!file.doc.HasMember("materials") || !at(file.doc, "materials").IsArray())
      return true;
   const Value& materials = at(file.doc, "materials");
   for (SizeType i = 0; i < materials.Size(); i++)
   {
      const Value& m = materials[i];
      if (m.IsObject() && m.HasMember("name") && at(m, "name").IsString() && at(m, "name").GetStringLength())
         outNames.push_back(at(m, "name").GetString());
      else
         outNames.push_back(String::ToString("#%d", (S32)i));
   }
   return true;
}

bool GltfMaterialIO::read(const char* path, const char* name, Material* mat, U32 stage, String* outError)
{
   if (!mat || stage >= Material::MAX_STAGES)
      return fail(outError, "no material");
   GltfFile file;
   if (!load(path, file, outError))
      return false;
   Value* found = findMaterial(file.doc, name, outError);
   if (!found)
      return false;
   const Value& m = *found;
   const Value& pbr = at(m, "pbrMetallicRoughness");

   F32 base[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
   getNumbers(pbr, "baseColorFactor", base, 4);
   mat->mDiffuse[stage].set(base[0], base[1], base[2], base[3]);
   mat->mMetalness[stage] = mClampF(getNumber(pbr, "metallicFactor", 1.0f), 0.0f, 1.0f);
   mat->mRoughness[stage] = mClampF(getNumber(pbr, "roughnessFactor", 1.0f), 0.0f, 1.0f);

   F32 emissive[3] = { 0.0f, 0.0f, 0.0f };
   getNumbers(m, "emissiveFactor", emissive, 3);
   mat->mEmissiveColor[stage].set(emissive[0], emissive[1], emissive[2], 1.0f);
   F32 strength = 1.0f;
   if (m.HasMember("extensions") && at(m, "extensions").IsObject() && at(m, "extensions").HasMember(kEmissiveStrengthExt))
      strength = getNumber(at(at(m, "extensions"), kEmissiveStrengthExt), "emissiveStrength", 1.0f);
   mat->mEmissiveStrength[stage] = getMax(strength, 0.0f);

   mat->mNormalStrength[stage] = m.HasMember("normalTexture") ?
      mClampF(getNumber(at(m, "normalTexture"), "scale", 1.0f), 0.0f, 10.0f) : 1.0f;
   mat->mAOStrength[stage] = m.HasMember("occlusionTexture") ?
      mClampF(getNumber(at(m, "occlusionTexture"), "strength", 1.0f), 0.0f, 1.0f) : 1.0f;

   // As the Assimp importer reads them: a mask is a cut-out, drawn opaque.
   const char* alphaMode = (m.HasMember("alphaMode") && at(m, "alphaMode").IsString()) ? at(m, "alphaMode").GetString() : "OPAQUE";
   if (dStricmp(alphaMode, "MASK") == 0)
   {
      mat->mTranslucent = true;
      mat->mTranslucentBlendOp = Material::None;
      mat->mAlphaTest = true;
      mat->mAlphaRef = (U32)mClampF(getNumber(m, "alphaCutoff", 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f);
   }
   else if (dStricmp(alphaMode, "BLEND") == 0)
   {
      mat->mTranslucent = true;
      mat->mTranslucentBlendOp = Material::LerpAlpha;
      mat->mAlphaTest = false;
   }
   else
   {
      mat->mTranslucent = false;
      mat->mAlphaTest = false;
   }
   mat->mDoubleSided = m.HasMember("doubleSided") && at(m, "doubleSided").IsBool() && at(m, "doubleSided").GetBool();
   return true;
}

bool GltfMaterialIO::write(const char* path, const char* name, const Material* mat, U32 stage, String* outError)
{
   if (!mat || stage >= Material::MAX_STAGES)
      return fail(outError, "no material");
   GltfFile file;
   if (!load(path, file, outError))
      return false;
   Value* found = findMaterial(file.doc, name, outError);
   if (!found)
      return false;
   Value& m = *found;
   Document::AllocatorType& a = file.doc.GetAllocator();

   Value& pbr = member(m, "pbrMetallicRoughness", a);
   if (!pbr.IsObject())
      pbr.SetObject();

   const LinearColorF& d = mat->mDiffuse[stage];
   const F32 base[4] = { d.red, d.green, d.blue, d.alpha };
   if (d == LinearColorF::WHITE)
      pbr.RemoveMember("baseColorFactor");
   else
      setNumbers(pbr, "baseColorFactor", base, 4, a);

   // Where both have a metal/roughness map, Torque reads the map alone, so the
   // factors stay 1 (glTF multiplies them in).
   const bool torqueMap = hasAsset(mat->getORMConfigMapAssetId(stage)) || hasAsset(mat->getRoughMapAssetId(stage)) ||
                          hasAsset(mat->getMetalMapAssetId(stage));
   if (pbr.HasMember("metallicRoughnessTexture") && torqueMap)
   {
      pbr.RemoveMember("metallicFactor");
      pbr.RemoveMember("roughnessFactor");
   }
   else
   {
      setNumber(pbr, "metallicFactor", mat->mMetalness[stage], a);
      setNumber(pbr, "roughnessFactor", mat->mRoughness[stage], a);
   }

   // glTF's factor is 0..1; brighter goes in the strength extension. With an
   // emissive texture and no colour here, Torque has the emission as a glow
   // map, so the file's factor is left alone.
   LinearColorF e = mat->mEmissiveColor[stage];
   F32 strength = mat->mEmissiveStrength[stage];
   const F32 peak = getMax(e.red, getMax(e.green, e.blue));
   const bool emits = peak > 0.0f && strength > 0.0f;
   if (emits || !m.HasMember("emissiveTexture"))
   {
      if (peak > 1.0f)
      {
         e.red /= peak; e.green /= peak; e.blue /= peak;
         strength *= peak;
      }
      if (emits)
      {
         const F32 factor[3] = { e.red, e.green, e.blue };
         setNumbers(m, "emissiveFactor", factor, 3, a);
      }
      else
         m.RemoveMember("emissiveFactor");

      if (emits && mFabs(strength - 1.0f) > 1e-4f)
      {
         Value& exts = member(m, "extensions", a);
         if (!exts.IsObject())
            exts.SetObject();
         Value& ext = member(exts, kEmissiveStrengthExt, a);
         if (!ext.IsObject())
            ext.SetObject();
         setNumber(ext, "emissiveStrength", strength, a);
      }
      else if (m.HasMember("extensions") && at(m, "extensions").IsObject())
      {
         at(m, "extensions").RemoveMember(kEmissiveStrengthExt);
         if (at(m, "extensions").ObjectEmpty())
            m.RemoveMember("extensions");
      }
      syncExtensionUsed(file.doc, kEmissiveStrengthExt);
   }

   // glTF keeps these on the texture; without one there's nowhere to put them.
   if (m.HasMember("normalTexture") && at(m, "normalTexture").IsObject())
   {
      if (mat->mNormalStrength[stage] == 1.0f)
         at(m, "normalTexture").RemoveMember("scale");
      else
         setNumber(at(m, "normalTexture"), "scale", mat->mNormalStrength[stage], a);
   }
   if (m.HasMember("occlusionTexture") && at(m, "occlusionTexture").IsObject())
   {
      if (mat->mAOStrength[stage] == 1.0f)
         at(m, "occlusionTexture").RemoveMember("strength");
      else
         setNumber(at(m, "occlusionTexture"), "strength", mat->mAOStrength[stage], a);
   }

   if (mat->mAlphaTest)
   {
      member(m, "alphaMode", a).SetString("MASK", a);
      setNumber(m, "alphaCutoff", mat->mAlphaRef / 255.0f, a);
   }
   else
   {
      m.RemoveMember("alphaCutoff");
      if (mat->isTranslucent())
         member(m, "alphaMode", a).SetString("BLEND", a);
      else
         m.RemoveMember("alphaMode");
   }

   if (mat->mDoubleSided)
      member(m, "doubleSided", a).SetBool(true);
   else
      m.RemoveMember("doubleSided");

   return save(path, file, outError);
}

//-----------------------------------------------------------------------------

static String expandPath(const char* path)
{
   char buffer[1024];
   Con::expandScriptFilename(buffer, sizeof(buffer), path);
   return buffer;
}

DefineEngineFunction(getGltfMaterialNames, String, (const char* path), ,
   "The materials in a .gltf or .glb file, tab separated; \"#index\" for unnamed ones. Empty on error.\n"
   "@param path The file.\n")
{
   Vector<String> names;
   String error;
   if (!GltfMaterialIO::listMaterials(expandPath(path), names, &error))
   {
      Con::errorf("getGltfMaterialNames: %s", error.c_str());
      return String();
   }
   String out;
   for (U32 i = 0; i < names.size(); i++)
      out += (i ? "\t" : "") + names[i];
   return out;
}

DefineEngineMethod(Material, saveToGltf, bool, (const char* path, const char* name, S32 stage), ("", 0),
   "Writes this material's values into a material of a .gltf or .glb file, keeping the rest of the file: base "
   "colour, metallic, roughness, emission, normal scale, occlusion strength, alpha mode and double-sided. "
   "Textures aren't written.\n"
   "@param path The file.\n"
   "@param name The file's material; empty for this material's mapTo.\n"
   "@param stage The layer to write.\n"
   "@return False, with an error printed, if the file or material couldn't be written.\n")
{
   String error;
   const char* target = (name && name[0]) ? name : object->mMapTo.c_str();
   if (!GltfMaterialIO::write(expandPath(path), target, object, (U32)mClamp(stage, 0, Material::MAX_STAGES - 1), &error))
   {
      Con::errorf("%s::saveToGltf: %s", object->getIdString(), error.c_str());
      return false;
   }
   return true;
}

DefineEngineMethod(Material, loadFromGltf, bool, (const char* path, const char* name, S32 stage), ("", 0),
   "Sets this material's values from a material of a .gltf or .glb file (the same values saveToGltf writes); "
   "textures are left as they are. Call reload() to see the change.\n"
   "@param path The file.\n"
   "@param name The file's material; empty for this material's mapTo.\n"
   "@param stage The layer to set.\n"
   "@return False, with an error printed, if the file or material couldn't be read.\n")
{
   String error;
   const char* target = (name && name[0]) ? name : object->mMapTo.c_str();
   if (!GltfMaterialIO::read(expandPath(path), target, object, (U32)mClamp(stage, 0, Material::MAX_STAGES - 1), &error))
   {
      Con::errorf("%s::loadFromGltf: %s", object->getIdString(), error.c_str());
      return false;
   }
   return true;
}
