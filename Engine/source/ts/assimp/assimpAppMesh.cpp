//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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
#include "ts/collada/colladaExtensions.h"
#include "ts/assimp/assimpAppMesh.h"


#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#ifdef new
#undef new
#endif
#endif

// assimp include files. 
#include <assimp/cimport.h>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/types.h>

#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#  define _new new(__FILE__, __LINE__)
#  define new  _new
#endif

bool AssimpAppMesh::fixedSizeEnabled = false;
S32 AssimpAppMesh::fixedSize = 2;
Vector<S32> AssimpAppMesh::sMaterialRemap;

//------------------------------------------------------------------------------

AssimpAppMesh::AssimpAppMesh(const struct aiMesh* mesh, AssimpAppNode* node)
   : mMeshData(mesh), appNode(node)
{
   Con::printf("[ASSIMP] Mesh Created: %s for Node: %s", getName(), node->getName());

   // See if it's a skinned mesh
   mIsSkinMesh = false;
   for (U32 b = 0; b < mesh->mNumBones; b++)
      if (mMeshData->mBones[b]->mNumWeights > 0)
      {
         mIsSkinMesh = true;
         break;
      }
}

const char* AssimpAppMesh::getName(bool allowFixed)
{
   // Some exporters add a 'PIVOT' or unnamed node between the mesh and the
   // actual object node. Detect this and return the object node name instead
   // of the pivot node.
   const char* nodeName = appNode->getName();
   if (dStrEqual(nodeName, "null") || dStrEndsWith(nodeName, "PIVOT"))
      nodeName = appNode->getParentName();

   // If all geometry is being fixed to the same size, append the size
   // to the name
   return allowFixed && fixedSizeEnabled ? avar("%s %d", nodeName, fixedSize) : nodeName;
}

MatrixF AssimpAppMesh::getMeshTransform(F32 time)
{
   return appNode->getNodeTransform(time);
}

bool AssimpAppMesh::getMorphWeights(const AppSequence* appSeq, F32 t, Vector<F32>& weights)
{
   const aiAnimation* anim = AssimpAppNode::sActiveSequence;
   if (!anim || morphs.empty())
      return false;

   // the channel that keys this mesh's node (glTF names morph channels by node)
   const aiMeshMorphAnim* ch = NULL;
   for (U32 c = 0; c < anim->mNumMorphMeshChannels && !ch; c++)
      if (dStrcmp(anim->mMorphMeshChannels[c]->mName.C_Str(), appNode->getName()) == 0)
         ch = anim->mMorphMeshChannels[c];
   if (!ch || ch->mNumKeys == 0)
      return false;

   // the time in ticks, as the nodes are sampled (AssimpAppNode::getAnimatedTransform)
   const F64 frameTime = (t * anim->mTicksPerSecond + 0.5f) + 1.0f;
   U32 k1 = 0, k2 = 0;
   F32 a = 0.0f;
   if (frameTime <= ch->mKeys[0].mTime)
      k1 = k2 = 0;
   else if (frameTime >= ch->mKeys[ch->mNumKeys - 1].mTime)
      k1 = k2 = ch->mNumKeys - 1;
   else
   {
      while (k1 + 1 < ch->mNumKeys && ch->mKeys[k1 + 1].mTime <= frameTime)
         k1++;
      k2 = k1 + 1;
      const F64 span = ch->mKeys[k2].mTime - ch->mKeys[k1].mTime;
      a = span > 0.0 ? F32((frameTime - ch->mKeys[k1].mTime) / span) : 0.0f;
   }

   // a key lists (target, weight) pairs; a target it doesn't list is at 0
   auto keyWeight = [&](const aiMeshMorphKey& key, S32 target) -> F32
   {
      for (U32 j = 0; j < key.mNumValuesAndWeights; j++)
         if ((S32)key.mValues[j] == target)
            return F32(key.mWeights[j]);
      return 0.0f;
   };
   weights.setSize(morphs.size());
   for (S32 m = 0; m < (S32)morphs.size(); m++)
   {
      const F32 w1 = keyWeight(ch->mKeys[k1], mMorphSource[m]);
      const F32 w2 = keyWeight(ch->mKeys[k2], mMorphSource[m]);
      weights[m] = w1 + (w2 - w1) * a;
   }
   return true;
}

void AssimpAppMesh::lockMesh(F32 t, const MatrixF& objOffset)
{
   // After this function, the following are expected to be populated:
   //     points, normals, uvs, primitives, indices
   // There is also colors and uv2s but those don't seem to be required.
   points.reserve(mMeshData->mNumVertices);
   uvs.reserve(mMeshData->mNumVertices);
   normals.reserve(mMeshData->mNumVertices);

   bool flipNormals = ColladaUtils::getOptions().invertNormals;

   MatrixF normalMat(objOffset);
   normalMat.inverse();
   normalMat.transpose();

   bool noUVFound = false;
   for (U32 i = 0; i < mMeshData->mNumVertices; i++)
   {
      // Points and Normals
      aiVector3D pt = mMeshData->mVertices[i];
      aiVector3D nrm;
      if (mMeshData->HasNormals())
         nrm = mMeshData->mNormals[i];
      else
         nrm.Set(0, 0, 0);

      Point3F tmpVert;
      Point3F tmpNormal;

      tmpVert = Point3F(pt.x, pt.y, pt.z);
      tmpNormal = Point3F(nrm.x, nrm.y, nrm.z);
      if (flipNormals)
         tmpNormal *= -1.0f;

      objOffset.mulP(tmpVert);

      normalMat.mulV(tmpNormal);
      if (mMeshData->HasNormals())
         tmpNormal.normalize();

      points.push_back(tmpVert);

      if (mMeshData->HasTextureCoords(0))
      {
         uvs.push_back(Point2F(mMeshData->mTextureCoords[0][i].x, mMeshData->mTextureCoords[0][i].y));
      }
      else
      {
         // I don't know if there's any solution to this issue.
         // If it's not mapped, it's not mapped.
         noUVFound = true;
         uvs.push_back(Point2F(1, 1));
      }

      // UV2s
      if (mMeshData->HasTextureCoords(1))
      {
         uv2s.push_back(Point2F(mMeshData->mTextureCoords[1][i].x, mMeshData->mTextureCoords[1][i].y));
      }

      // Vertex Colors
      if (mMeshData->HasVertexColors(0))
      {
         LinearColorF vColor(mMeshData->mColors[0][i].r,
            mMeshData->mColors[0][i].g,
            mMeshData->mColors[0][i].b,
            mMeshData->mColors[0][i].a);
         colors.push_back(vColor.toColorI());
      }

      //uvs.push_back(mModel->mVerts[i].texcoord);
      normals.push_back(tmpNormal);
      //edgeVerts.push_back(mModel->mVerts[i].edge);
   }

   // Morph targets: Assimp keeps each as whole replacement vertices; Torque keeps the offsets from the base, in
   // the points' space (the object offset's linear part, and the normals' matrix)
   morphs.clear();
   mMorphSource.clear();
   for (U32 t = 0; t < mMeshData->mNumAnimMeshes; t++)
   {
      const aiAnimMesh* am = mMeshData->mAnimMeshes[t];
      if (!am || am->mNumVertices != mMeshData->mNumVertices)
         continue;
      Morph m;
      m.name = am->mName.C_Str();
      // unnamed (no glTF extras.targetNames): "<node> N", shared by the meshes of one node and apart from others'
      if (m.name.isEmpty())
         m.name = String::ToString("%s %d", appNode->getName(), t);
      m.weight = am->mWeight;
      m.dPos.setSize(mMeshData->mNumVertices);
      m.dNorm.setSize(mMeshData->mNumVertices);
      for (U32 i = 0; i < mMeshData->mNumVertices; i++)
      {
         Point3F dp(0, 0, 0), dn(0, 0, 0);
         if (am->mVertices)
            dp.set(am->mVertices[i].x - mMeshData->mVertices[i].x, am->mVertices[i].y - mMeshData->mVertices[i].y,
                   am->mVertices[i].z - mMeshData->mVertices[i].z);
         if (am->mNormals && mMeshData->HasNormals())
            dn.set(am->mNormals[i].x - mMeshData->mNormals[i].x, am->mNormals[i].y - mMeshData->mNormals[i].y,
                   am->mNormals[i].z - mMeshData->mNormals[i].z);
         if (flipNormals)
            dn *= -1.0f;
         objOffset.mulV(dp);
         normalMat.mulV(dn);
         m.dPos[i] = dp;
         m.dNorm[i] = dn;
      }
      morphs.push_back(m);
      mMorphSource.push_back(t);
   }

   U32 numFaces = mMeshData->mNumFaces;
   //primitives.reserve(numFaces);

   //Fetch the number of indices
   U32 indicesCount = 0;
   for (U32 i = 0; i < numFaces; i++)
   {
      indicesCount += mMeshData->mFaces[i].mNumIndices;
   }

   indices.reserve(indicesCount);

   // Create TSMesh primitive
   primitives.increment();
   TSDrawPrimitive& primitive = primitives.last();
   primitive.start = 0;
   S32 mappedMat = (mMeshData->mMaterialIndex < (U32)AssimpAppMesh::sMaterialRemap.size()) ? AssimpAppMesh::sMaterialRemap[mMeshData->mMaterialIndex] : TSDrawPrimitive::NoMaterial;
   primitive.matIndex = (TSDrawPrimitive::Triangles | TSDrawPrimitive::Indexed) | mappedMat;
   primitive.numElements = indicesCount;

   for (U32 n = 0; n < mMeshData->mNumFaces; ++n)
   {
      const struct aiFace* face = &mMeshData->mFaces[n];
      if (face->mNumIndices == 3)
      {
         U32 indexCount = face->mNumIndices;
         for (U32 ind = 0; ind < indexCount; ind++)
         {
            U32 index = face->mIndices[ind];
            indices.push_back(index);
         }
      }
      else
      {
         Con::printf("[ASSIMP] Non-Triangle Face Found. Indices: %d", face->mNumIndices);
      }
   }

   U32 boneCount = mMeshData->mNumBones;
   bones.setSize(boneCount);

   // Count the total number of weights for all of the bones.
   U32 totalWeights = 0;
   U32 nonZeroWeights = 0;
   for (U32 b = 0; b < boneCount; b++)
      totalWeights += mMeshData->mBones[b]->mNumWeights;

   // Assimp gives weights sorted by bone index. We need them in vertex order.
   Vector<F32> tmpWeight;
   Vector<S32> tmpBoneIndex;
   Vector<S32> tmpVertexIndex;
   tmpWeight.setSize(totalWeights);
   tmpBoneIndex.setSize(totalWeights);
   tmpVertexIndex.setSize(totalWeights);

   // Count the total number of weights for all of the bones.
   Map<String, aiNode*> boneLookup;
   for (U32 b = 0; b < boneCount; b++) {
      boneLookup[mMeshData->mBones[b]->mName.C_Str()] =
         AssimpAppNode::findChildNodeByName(mMeshData->mBones[b]->mName.C_Str(), appNode->mScene->mRootNode);
   }

   for (U32 b = 0; b < boneCount; b++)
   {
      const aiBone* bone = mMeshData->mBones[b];
      aiNode* nodePtr = boneLookup[bone->mName.C_Str()];
      bones[b] = nodePtr ? new AssimpAppNode(appNode->mScene, nodePtr) : new AssimpAppNode(appNode->mScene, appNode->mNode);

      MatrixF boneTransform;
      AssimpAppNode::assimpToTorqueMat(mMeshData->mBones[b]->mOffsetMatrix, boneTransform);
      Point3F boneScale = boneTransform.getScale();
      Point3F bonePos = boneTransform.getPosition();
      if (boneScale != Point3F::One && ColladaUtils::getOptions().ignoreNodeScale)
      {
         Point3F scaleMult = Point3F::One / boneScale;
         boneTransform.scale(scaleMult);
         bonePos /= scaleMult;
      }

      boneTransform.setPosition(bonePos);

      // The skin's vertices were put through objectOffset (the shape's unit scale: 0.01 for an FBX in
      // centimetres), the bone offsets weren't. The offset takes them back out of objectOffset, then into the
      // bone's frame, scaled by the unit as the bones' world transforms are: unitScale * offset *
      // objectOffset^-1 (the Collada loader builds its inverse binds the same way). Without it a centimetre skin
      // collapses onto its bones.
      MatrixF invObjOffset(objectOffset), unitScale(true);
      invObjOffset.inverse();
      unitScale.scale(Point3F(ColladaUtils::getOptions().unit * ColladaUtils::getOptions().formatScaleFactor));
      boneTransform = unitScale * boneTransform * invObjOffset;

      initialTransforms.push_back(boneTransform);

      //Weights
      U32 numWeights = mMeshData->mBones[b]->mNumWeights;

      for (U32 w = 0; w < numWeights; ++w)
      {
         aiVertexWeight* aiWeight = &mMeshData->mBones[b]->mWeights[w];

         if (aiWeight->mWeight > 0.0f)
         {
            tmpWeight[nonZeroWeights] = aiWeight->mWeight;
            tmpVertexIndex[nonZeroWeights] = aiWeight->mVertexId;
            tmpBoneIndex[nonZeroWeights] = b;
            nonZeroWeights++;
         }
      }
   }

   weight.setSize(nonZeroWeights);
   vertexIndex.setSize(nonZeroWeights);
   boneIndex.setSize(nonZeroWeights);

   // Copy the weights to our vectors in vertex order and
   // normalize vertex weights (force weights for each vert to sum to 1)
   U32 nextWeight = 0;
   for (U32 i = 0; i < mMeshData->mNumVertices; ++i)
   {
      U32 vertStart = nextWeight;
      F32 invTotalWeight = 0;
      for (U32 ind = 0; ind < nonZeroWeights; ++ind)
      {
         if (tmpVertexIndex[ind] == i)
         {
            weight[nextWeight] = tmpWeight[ind];
            invTotalWeight += tmpWeight[ind];
            vertexIndex[nextWeight] = tmpVertexIndex[ind];
            boneIndex[nextWeight] = tmpBoneIndex[ind];
            nextWeight++;
         }
      }

      // Now normalize the vertex weights
      if (invTotalWeight > 0.0)
      {
         invTotalWeight = 1.0f / invTotalWeight;
         for (U32 ind = vertStart; ind < nextWeight; ++ind)
            weight[ind] *= invTotalWeight;
      }
   }

   if (noUVFound)
      Con::warnf("[ASSIMP] No UV Data for mesh.");
}

void AssimpAppMesh::lookupSkinData()
{  // This function is intentionally left blank. The skin data - bones, weights and indexes are
   // processed in lockMesh() with the rest of the mesh data.
}

F32 AssimpAppMesh::getVisValue(F32 t)
{
   return 1.0f;
}
