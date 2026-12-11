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
#include "ts/tsMeshOptimize.h"

#include <meshoptimizer.h>
#include <algorithm>
#include <array>
#include <map>
#include <vector>

F32 TSMeshOptimize::fifoAcmr(const U32* idx, U32 count, U32 numVerts)
{
   if (count < 3)
      return 0.0f;
   std::vector<U32> stamp(numVerts, 0);
   U32 time = 16, misses = 0;
   for (U32 i = 0; i < count; i++)
   {
      if (idx[i] >= numVerts)
         continue;
      if (time - stamp[idx[i]] >= 16)
      {
         stamp[idx[i]] = time++;
         misses++;
      }
   }
   return F32(misses) / F32(count / 3);
}

U32 TSMeshOptimize::optimizeOrder(Vector<U32>& indices, const Vector<TSDrawPrimitive>& primitives, U32 numVerts,
                                  Vector<U32>& remap)
{
   std::vector<U32> tmp;
   for (S32 i = 0; i < primitives.size(); i++)
   {
      const TSDrawPrimitive& prim = primitives[i];
      if ((prim.matIndex & TSDrawPrimitive::TypeMask) != TSDrawPrimitive::Triangles || prim.numElements < 3)
         continue;
      tmp.resize(prim.numElements);
      meshopt_optimizeVertexCache(tmp.data(), indices.address() + prim.start, prim.numElements, numVerts);
      dCopyArray(indices.address() + prim.start, tmp.data(), prim.numElements);
   }

   remap.setSize(numVerts);
   const U32 newCount = (U32)meshopt_optimizeVertexFetchRemap(remap.address(), indices.address(), indices.size(), numVerts);
   for (S32 i = 0; i < indices.size(); i++)
      indices[i] = remap[indices[i]];
   return newCount;
}

void TSMeshOptimize::remapInfluences(Vector<S32>& vertexIndex, Vector<S32>& boneIndex, Vector<F32>& weight,
                                     const Vector<U32>& remap, U32 numVerts)
{
   if (vertexIndex.empty() || boneIndex.size() != vertexIndex.size() || weight.size() != vertexIndex.size())
      return;
   struct Influence { S32 vertex, bone; F32 w; };
   std::vector<Influence> inf;
   inf.reserve(vertexIndex.size());
   for (S32 i = 0; i < vertexIndex.size(); i++)
   {
      const S32 v = vertexIndex[i];
      if (v < 0 || (U32)v >= numVerts || remap[v] == ~0u)
         continue;
      inf.push_back({ (S32)remap[v], boneIndex[i], weight[i] });
   }
   std::stable_sort(inf.begin(), inf.end(), [](const Influence& a, const Influence& b) { return a.vertex < b.vertex; });
   vertexIndex.setSize(inf.size());
   boneIndex.setSize(inf.size());
   weight.setSize(inf.size());
   for (U32 i = 0; i < inf.size(); i++)
   {
      vertexIndex[i] = inf[i].vertex;
      boneIndex[i] = inf[i].bone;
      weight[i] = inf[i].w;
   }
}

bool TSMeshOptimize::simplify(TSMesh* mesh, F32 ratio, F32 maxError, U32* triangles, F32* resultError)
{
   const U32 numVerts = mesh->mVerts.size();
   if (numVerts == 0 || mesh->mIndices.empty() || mesh->numFrames > 1 || mesh->numMatFrames > 1 ||
       (U32)mesh->mNorms.size() != numVerts)
      return false;
   for (S32 i = 0; i < mesh->mPrimitives.size(); i++)
   {
      const TSDrawPrimitive& prim = mesh->mPrimitives[i];
      if ((prim.matIndex & TSDrawPrimitive::TypeMask) != TSDrawPrimitive::Triangles || (prim.numElements % 3) != 0 ||
          prim.start < 0 || prim.start + prim.numElements > mesh->mIndices.size())
         return false;
   }
   for (S32 i = 0; i < mesh->mIndices.size(); i++)
      if (mesh->mIndices[i] >= numVerts)
         return false;

   // lock the vertices at a position more than one material uses: each material is simplified on its own, and
   // its edges against the others have to stay where they are
   std::vector<U8> lock(numVerts, 0);
   if (mesh->mPrimitives.size() > 1)
   {
      std::map<std::array<F32, 3>, S32> firstPrim;
      std::vector<std::array<F32, 3> > key(numVerts);
      for (U32 v = 0; v < numVerts; v++)
         key[v] = { { mesh->mVerts[v].x, mesh->mVerts[v].y, mesh->mVerts[v].z } };
      std::map<std::array<F32, 3>, bool> shared;
      for (S32 p = 0; p < mesh->mPrimitives.size(); p++)
      {
         const TSDrawPrimitive& prim = mesh->mPrimitives[p];
         for (S32 j = 0; j < prim.numElements; j++)
         {
            const std::array<F32, 3>& k = key[mesh->mIndices[prim.start + j]];
            auto it = firstPrim.find(k);
            if (it == firstPrim.end())
               firstPrim[k] = p;
            else if (it->second != p)
               shared[k] = true;
         }
      }
      for (U32 v = 0; v < numVerts; v++)
         if (shared.count(key[v]))
            lock[v] = meshopt_SimplifyVertex_Lock;
   }

   // the attributes the simplifier weighs beside the position: the normal and the first UV set
   const bool hasUV = (U32)mesh->mTverts.size() == numVerts;
   std::vector<F32> attr(numVerts * 5, 0.0f);
   for (U32 v = 0; v < numVerts; v++)
   {
      attr[v * 5 + 0] = mesh->mNorms[v].x;
      attr[v * 5 + 1] = mesh->mNorms[v].y;
      attr[v * 5 + 2] = mesh->mNorms[v].z;
      if (hasUV)
      {
         attr[v * 5 + 3] = mesh->mTverts[v].x;
         attr[v * 5 + 4] = mesh->mTverts[v].y;
      }
   }
   const F32 weights[5] = { 0.5f, 0.5f, 0.5f, hasUV ? 0.5f : 0.0f, hasUV ? 0.5f : 0.0f };

   Vector<U32> newIndices;
   Vector<TSDrawPrimitive> newPrims;
   std::vector<U32> dest;
   F32 worst = 0.0f;
   for (S32 p = 0; p < mesh->mPrimitives.size(); p++)
   {
      const TSDrawPrimitive& prim = mesh->mPrimitives[p];
      const U32 target = getMax(3u, (U32(prim.numElements * ratio) / 3) * 3);
      dest.resize(prim.numElements);
      F32 err = 0.0f;
      const U32 n = (U32)meshopt_simplifyWithAttributes(dest.data(), mesh->mIndices.address() + prim.start,
         prim.numElements, &mesh->mVerts[0].x, numVerts, sizeof(Point3F), attr.data(), 5 * sizeof(F32), weights, 5,
         lock.data(), target, maxError, 0, &err);
      worst = getMax(worst, err);
      if (n == 0)
         continue;
      TSDrawPrimitive np = prim;
      np.start = newIndices.size();
      np.numElements = n;
      newPrims.push_back(np);
      for (U32 j = 0; j < n; j++)
         newIndices.push_back(dest[j]);
   }
   if (newIndices.empty())
      return false;

   // cache and fetch order, and the vertices the simplified triangles still use
   Vector<U32> remap;
   const U32 newCount = optimizeOrder(newIndices, newPrims, numVerts, remap);
   mesh->mIndices = newIndices;
   mesh->mPrimitives = newPrims;
   remapArray(mesh->mVerts, remap, numVerts, newCount);
   remapArray(mesh->mNorms, remap, numVerts, newCount);
   remapArray(mesh->mTverts, remap, numVerts, newCount);
   remapArray(mesh->mTverts2, remap, numVerts, newCount);
   remapArray(mesh->mColors, remap, numVerts, newCount);
   if (mesh->getMeshType() == TSMesh::SkinMeshType)
   {
      TSSkinMesh* skin = static_cast<TSSkinMesh*>(mesh);
      remapArray(skin->batchData.initialVerts, remap, numVerts, newCount);
      remapArray(skin->batchData.initialNorms, remap, numVerts, newCount);
      remapInfluences(skin->vertexIndex, skin->boneIndex, skin->weight, remap, numVerts);
   }
   mesh->remapMorphs(remap);
   mesh->mNumVerts = newCount;
   mesh->vertsPerFrame = newCount;
   mesh->mTangents.clear();
   mesh->createTangents(mesh->mVerts, mesh->mNorms);
   mesh->mEncodedNorms.set(NULL, 0);
   mesh->computeBounds();

   if (triangles)
      *triangles = newIndices.size() / 3;
   if (resultError)
      *resultError = worst;
   return true;
}
