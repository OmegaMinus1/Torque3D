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

#ifndef _GLTFMATERIALIO_H_
#define _GLTFMATERIALIO_H_

#ifndef _TORQUE_STRING_H_
#include "core/util/str.h"
#endif
#ifndef _TVECTOR_H_
#include "core/util/tVector.h"
#endif

class Material;

/// Reads and writes a Material's glTF factors in a .gltf or .glb file, so a
/// material edited in Torque can go back to the file it was imported from.
///
/// Only the material's values travel: base colour, metallic, roughness,
/// emission (with KHR_materials_emissive_strength), normal scale, occlusion
/// strength, alpha mode and cutoff, and double-sided. Textures are left as the
/// file has them. Everything else in the file is kept, including a .glb's
/// binary chunk.
///
/// A material is named as in the file's "name", or as Torque cleans that name
/// for an identifier; "#2" names the third material, for unnamed ones.
namespace GltfMaterialIO
{
   /// The file's materials, by name ("#index" where unnamed).
   bool listMaterials(const char* path, Vector<String>& outNames, String* outError = NULL);

   /// Sets @p mat's stage @p stage from the file's material. Textures are untouched.
   bool read(const char* path, const char* name, Material* mat, U32 stage = 0, String* outError = NULL);

   /// Writes @p mat's stage @p stage into the file's material, in place.
   bool write(const char* path, const char* name, const Material* mat, U32 stage = 0, String* outError = NULL);

   /// True for a path ending in .gltf or .glb.
   bool isGltfPath(const char* path);
}

#endif
