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

#ifndef _MAYA_SHAPELOADER_H_
#define _MAYA_SHAPELOADER_H_

#ifndef _TSSHAPE_LOADER_H_
#include "ts/loader/tsShapeLoader.h"
#endif
#ifndef _APPMATERIAL_H_
#include "ts/loader/appMaterial.h"
#endif

namespace MayaAscii { struct Scene; }

/// A Maya surface shader, by name (the shape's material list maps it to a Torque material)
struct MayaAppMaterial : public AppMaterial
{
   String mName;
   MayaAppMaterial(const String& name) : mName(name) { }
   String getName() const override { return mName; }
};

/// The scene's animation curves, sampled over the playback range as one sequence ("ambient")
class MayaAppSequence : public AppSequence
{
   F32 mStart, mEnd;

public:
   MayaAppSequence(F32 start, F32 end, F32 framesPerSecond);

   void setActive(bool active) override;
   const char* getName() const override { return "ambient"; }
   F32 getStart() const override { return mStart; }
   F32 getEnd() const override { return mEnd; }
   /// an ambient sequence loops, as a TSStatic or ShapeBase plays it
   U32 getFlags() const override { return TSShape::Cyclic; }
};

/// Imports Maya ASCII (.ma) scenes: MayaAscii reads the file, this turns the result into a TSShape
class MayaShapeLoader : public TSShapeLoader
{
   MayaAscii::Scene* mScene;

   bool ignoreNode(const String& name) override;
   bool ignoreMesh(const String& name) override;
   void detectDetails();

public:
   MayaShapeLoader();
   ~MayaShapeLoader();

   void enumerateScene() override;
   void generateMorphControls() override;

   /// A material's texture files on this machine, for the asset importer
   struct MaterialMaps
   {
      String name;                     ///< as the shape's material list names it (with matNamePrefix)
      String albedo, normal, ormConfig, roughness, metalness, ao, glow, opacity;   ///< full paths, empty if none
   };

   /// Read a .ma's materials and find their maps under its folder: the paths the shaders name (on this machine,
   /// or by file name when they point at another machine's disk) and the maps that share the base colour's name
   /// (see MayaAscii::findTextures). False if the file can't be read.
   static bool getMaterialMaps(const Torque::Path& path, Vector<MaterialMaps>& out);
};

#endif // _MAYA_SHAPELOADER_H_
