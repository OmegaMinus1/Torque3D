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
#include "ts/maya/mayaAppMesh.h"
#include "ts/loader/tsShapeLoader.h"
#include "ts/tsMesh.h"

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

bool MayaAppMesh::smFixedSizeEnabled = false;
S32 MayaAppMesh::smFixedSize = 2;
Vector<S32> MayaAppMesh::smMaterialRemap;

MayaAppMesh::MayaAppMesh(const MayaAscii::Scene* scene, S32 meshIndex, MayaAppNode* node)
   : mScene(scene), mMeshIndex(meshIndex), mAppNode(node)
{
}

const char* MayaAppMesh::getName(bool allowFixed)
{
   const char* name = mScene->meshes[mMeshIndex].name.c_str();
   return (allowFixed && smFixedSizeEnabled) ? avar("%s %d", name, smFixedSize) : name;
}

bool MayaAppMesh::isSkin()
{
   const MayaAscii::Mesh& m = mScene->meshes[mMeshIndex];
   return m.skinned && !m.joints.empty();
}

MatrixF MayaAppMesh::getMeshTransform(F32 time)
{
   // a skin's vertices are in the scene's world space: only the scene's frame applies to them
   if (isSkin())
      return MayaAppNode::sRootTransform;
   return mAppNode->getNodeTransform(time);
}

void MayaAppMesh::lockMesh(F32 t, const MatrixF& objOffset)
{
   // points, normals and UVs are added on every call; the primitives, the skin and the morphs only the first time
   const MayaAscii::Mesh& mesh = mScene->meshes[mMeshIndex];
   const bool first = primitives.empty();

   MatrixF normalMat(objOffset);
   normalMat.inverse();
   normalMat.transpose();

   U32 total = 0;
   for (const MayaAscii::MeshPart& part : mesh.parts)
      total += (U32)part.vertices.size();

   U32 base = 0;
   for (const MayaAscii::MeshPart& part : mesh.parts)
   {
      for (const MayaAscii::Vertex& v : part.vertices)
      {
         Point3F p(v.pos[0], v.pos[1], v.pos[2]);
         Point3F n(v.normal[0], v.normal[1], v.normal[2]);
         objOffset.mulP(p);
         normalMat.mulV(n);
         n.normalizeSafe();
         points.push_back(p);
         normals.push_back(n);
         uvs.push_back(Point2F(v.uv[0], 1.0f - v.uv[1]));   // Maya's v runs up, Torque's down
      }

      if (first)
      {
         S32 mat = TSDrawPrimitive::NoMaterial;
         if (part.material >= 0 && part.material < smMaterialRemap.size())
            mat = smMaterialRemap[part.material];

         primitives.increment();
         TSDrawPrimitive& prim = primitives.last();
         prim.start = indices.size();
         prim.numElements = (S32)part.indices.size();
         prim.matIndex = (TSDrawPrimitive::Triangles | TSDrawPrimitive::Indexed) | mat;

         // Maya's triangles turn counter-clockwise from the front, Torque's clockwise
         for (size_t i = 0; i + 2 < part.indices.size(); i += 3)
         {
            indices.push_back(base + part.indices[i]);
            indices.push_back(base + part.indices[i + 2]);
            indices.push_back(base + part.indices[i + 1]);
         }

         // the skin's weights, in vertex order
         if (isSkin())
            for (size_t v = 0; v < part.vertices.size(); v++)
               for (S32 k = 0; k < 4; k++)
                  if (part.skinWeight[v][k] > 0.0f)
                  {
                     weight.push_back(part.skinWeight[v][k]);
                     boneIndex.push_back(part.skinJoint[v][k]);
                     vertexIndex.push_back(base + (S32)v);
                  }

         // morph targets: one per name over all the parts, zero on the parts a target doesn't move
         for (const MayaAscii::Morph& mo : part.morphs)
         {
            S32 idx = -1;
            for (S32 i = 0; i < (S32)morphs.size() && idx < 0; i++)
               if (morphs[i].name.equal(mo.name.c_str()))
                  idx = i;
            if (idx < 0)
            {
               Morph m;
               m.name = mo.name.c_str();
               m.weight = mo.weight;
               m.dPos.setSize(total);
               m.dNorm.setSize(total);
               for (U32 i = 0; i < total; i++)
               {
                  m.dPos[i].set(0, 0, 0);
                  m.dNorm[i].set(0, 0, 0);
               }
               morphs.push_back(m);
               mMorphCurve.push_back(mo.curve);
               mMorphDriver.push_back(mo.driver);
               idx = (S32)morphs.size() - 1;
            }
            for (size_t v = 0; v < mo.offset.size() && v < part.vertices.size(); v++)
            {
               Point3F d(mo.offset[v][0], mo.offset[v][1], mo.offset[v][2]);
               objOffset.mulV(d);
               morphs[idx].dPos[base + (U32)v] = d;
            }
         }
      }
      base += (U32)part.vertices.size();
   }

   if (first && isSkin())
   {
      // each joint's bind: the vertices leave objectOffset, then go from the scene's world into the joint's frame
      // as the shape holds it (in Torque's frame, its scale taken out):
      //    initial = zapScale(root * bindWorld)^-1 * root * objectOffset^-1
      const MatrixF& root = MayaAppNode::sRootTransform;
      MatrixF invObjOffset(objOffset);
      invObjOffset.inverse();
      for (U32 j = 0; j < mesh.joints.size(); j++)
      {
         bones.push_back(new MayaAppNode(mScene, mesh.joints[j]));
         MatrixF bind = root * MayaAppNode::toMatrixF(mesh.inverseBind[j].inverse());
         TSShapeLoader::zapScale(bind);
         bind.inverse();
         initialTransforms.push_back(bind * root * invObjOffset);
      }
   }
}

bool MayaAppMesh::getMorphWeights(const AppSequence* appSeq, F32 t, Vector<F32>& weights)
{
   if (!MayaAppNode::sAnimationActive || morphs.empty())
      return false;
   bool keyed = false;
   weights.setSize((U32)morphs.size());
   for (S32 i = 0; i < (S32)morphs.size(); i++)
   {
      const S32 c = i < mMorphCurve.size() ? mMorphCurve[i] : -1;
      const S32 d = i < mMorphDriver.size() ? mMorphDriver[i] : -1;
      if (c >= 0)
         weights[i] = F32(mScene->curves[c].evaluate(t));
      else if (d >= 0 && mScene->driverAnimated(d))
         weights[i] = F32(mScene->evaluateDriver(d, true, t));   // the face controls as keyed at t
      else
         weights[i] = morphs[i].weight;
      keyed |= c >= 0 || (d >= 0 && mScene->driverAnimated(d));
   }
   return keyed;
}
