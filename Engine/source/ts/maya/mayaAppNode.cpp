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
#include "ts/maya/mayaAppNode.h"
#include "ts/maya/mayaAppMesh.h"
#include "ts/loader/tsShapeLoader.h"

// the reader's header holds standard containers: keep the memory manager's new away from them
#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#ifdef new
#undef new
#endif
#endif
#include "ts/maya/mayaAscii.h"
#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#  define _new new(__FILE__, __LINE__)
#  define new  _new
#endif

bool MayaAppNode::sAnimationActive = false;
MatrixF MayaAppNode::sRootTransform(true);

MatrixF MayaAppNode::toMatrixF(const MayaAscii::Mat4& m)
{
   // the reader's matrices are stored column by column, MatrixF's row by row; both act on column vectors
   MatrixF r;
   F32* d = r;
   for (S32 row = 0; row < 4; row++)
      for (S32 col = 0; col < 4; col++)
         d[row * 4 + col] = F32(m.m[col * 4 + row]);
   return r;
}

MayaAppNode::MayaAppNode(const MayaAscii::Scene* scene, S32 index, MayaAppNode* parent)
   : mScene(scene), mIndex(index), mAppParent(parent)
{
   if (mIndex >= 0)
   {
      const MayaAscii::Transform& x = mScene->transforms[mIndex];
      mName = dStrdup(x.name.c_str());
      mParentName = dStrdup(x.parent >= 0 ? mScene->transforms[x.parent].name.c_str() : "ROOT");
   }
   else
   {
      mName = dStrdup("bounds");
      mParentName = dStrdup("ROOT");
   }
}

MatrixF MayaAppNode::getNodeTransform(F32 time)
{
   // the added bounds node stands at the origin of shape space
   if (mIndex < 0)
      return MatrixF(true);

   const bool animated = sAnimationActive && time != TSShapeLoader::DefaultTime;
   return sRootTransform * toMatrixF(mScene->worldMatrix(mIndex, animated, time));
}

bool MayaAppNode::animatesTransform(const AppSequence* appSeq)
{
   for (S32 i = mIndex; i >= 0; i = mScene->transforms[i].parent)
      if (mScene->transformAnimated(i))
         return true;
   return false;
}

void MayaAppNode::buildMeshList()
{
   if (mIndex < 0)
      return;
   for (U32 i = 0; i < mScene->meshes.size(); i++)
      if (mScene->meshes[i].transform == mIndex)
         mMeshes.push_back(new MayaAppMesh(mScene, i, this));
}

void MayaAppNode::buildChildList()
{
   if (mIndex < 0)
      return;
   for (U32 i = 0; i < mScene->transforms.size(); i++)
      if (mScene->transforms[i].parent == mIndex)
         mChildNodes.push_back(new MayaAppNode(mScene, i, this));
}
