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

#ifndef _MAYA_APPNODE_H_
#define _MAYA_APPNODE_H_

#ifndef _APPNODE_H_
#include "ts/loader/appNode.h"
#endif

namespace MayaAscii { struct Scene; struct Mat4; }

/// A transform or joint of a Maya ASCII scene (or the bounds node the loader adds when the scene has none)
class MayaAppNode : public AppNode
{
   typedef AppNode Parent;

   const MayaAscii::Scene* mScene;
   S32 mIndex;                          ///< the scene's transform, -1 for the added bounds node
   MayaAppNode* mAppParent;

   void buildMeshList() override;
   void buildChildList() override;

public:
   /// Set while the loader samples the scene's animation (MayaAppSequence::setActive)
   static bool sAnimationActive;
   /// The scene's frame to Torque's: the up axis turn and the unit scale. Set by the loader before any node is used.
   static MatrixF sRootTransform;

   static MatrixF toMatrixF(const MayaAscii::Mat4& m);

   MayaAppNode(const MayaAscii::Scene* scene, S32 index, MayaAppNode* parent = NULL);

   S32 getIndex() const { return mIndex; }

   const char* getName() override { return mName; }
   const char* getParentName() override { return mParentName; }

   bool isEqual(AppNode* node) override
   {
      const MayaAppNode* other = dynamic_cast<const MayaAppNode*>(node);
      return other && other->mScene == mScene && other->mIndex == mIndex;
   }

   bool getFloat(const char* propName, F32& defaultVal) override { return false; }
   bool getInt(const char* propName, S32& defaultVal) override { return false; }
   bool getBool(const char* propName, bool& defaultVal) override { return false; }

   /// The node's world transform in Torque's frame: the scene's values at the default time, the curves while a
   /// sequence is sampled
   MatrixF getNodeTransform(F32 time) override;
   bool animatesTransform(const AppSequence* appSeq) override;
   bool isParentRoot() override { return mAppParent == NULL; }
};

#endif // _MAYA_APPNODE_H_
