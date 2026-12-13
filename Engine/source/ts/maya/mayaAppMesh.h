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

#ifndef _MAYA_APPMESH_H_
#define _MAYA_APPMESH_H_

#ifndef _APPMESH_H_
#include "ts/loader/appMesh.h"
#endif
#ifndef _MAYA_APPNODE_H_
#include "ts/maya/mayaAppNode.h"
#endif

/// One Maya mesh: each of its material parts is a primitive of the one Torque mesh
class MayaAppMesh : public AppMesh
{
   typedef AppMesh Parent;

   const MayaAscii::Scene* mScene;
   S32 mMeshIndex;
   MayaAppNode* mAppNode;              ///< the node holding the mesh (the shape's transform)
   Vector<S32> mMorphCurve;            ///< per morph: the scene curve keying its weight, or -1
   Vector<S32> mMorphDriver;           ///< per morph: else the scene driver working it out from the controls, or -1

   static bool smFixedSizeEnabled;
   static S32 smFixedSize;

public:
   /// Scene material -> the shape's material list (TSDrawPrimitive::NoMaterial for one left out)
   static Vector<S32> smMaterialRemap;

   static void fixDetailSize(bool fixed, S32 size = 2) { smFixedSizeEnabled = fixed; smFixedSize = size; }

   MayaAppMesh(const MayaAscii::Scene* scene, S32 meshIndex, MayaAppNode* node);

   const char* getName(bool allowFixed = true) override;

   bool getFloat(const char* propName, F32& defaultVal) override { return mAppNode->getFloat(propName, defaultVal); }
   bool getInt(const char* propName, S32& defaultVal) override { return mAppNode->getInt(propName, defaultVal); }
   bool getBool(const char* propName, bool& defaultVal) override { return mAppNode->getBool(propName, defaultVal); }

   bool isSkin() override;
   void lookupSkinData() override { }   ///< the skin is read with the rest of the mesh, in lockMesh

   void lockMesh(F32 t, const MatrixF& objOffset) override;
   bool getMorphWeights(const AppSequence* appSeq, F32 t, Vector<F32>& weights) override;

   MatrixF getMeshTransform(F32 time) override;
   F32 getVisValue(F32 t) override { return 1.0f; }
};

#endif // _MAYA_APPMESH_H_
