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

#include "ts/loader/appMesh.h"
#include "ts/loader/tsShapeLoader.h"

#include "ts/tsMeshOptimize.h"

Vector<AppMaterial*> AppMesh::appMaterials;

AppMesh::AppMesh()
   : flags(0), vertsPerFrame(0),numFrames(0),  numMatFrames(0), detailSize(1)
{
}

AppMesh::~AppMesh()
{
}

void AppMesh::computeBounds(Box3F& bounds)
{
   bounds = Box3F::Invalid;

   if ( isSkin() )
   {
      // Need to skin the mesh before we can compute the bounds

      // Setup bone transforms
      Vector<MatrixF> boneTransforms;
      boneTransforms.setSize( nodeIndex.size() );
      for (S32 iBone = 0; iBone < boneTransforms.size(); iBone++)
      {
         MatrixF nodeMat = bones[iBone]->getNodeTransform( TSShapeLoader::DefaultTime );
         TSShapeLoader::zapScale(nodeMat);
         boneTransforms[iBone].mul( nodeMat, initialTransforms[iBone] );
      }

      // Multiply verts by weighted bone transforms
      for (S32 iVert = 0; iVert < initialVerts.size(); iVert++)
         points[iVert].set( Point3F::Zero );

      for (S32 iWeight = 0; iWeight < vertexIndex.size(); iWeight++)
      {
         const S32& vertIndex = vertexIndex[iWeight];
         const MatrixF& deltaTransform = boneTransforms[ boneIndex[iWeight] ];

         Point3F v;
         deltaTransform.mulP( initialVerts[vertIndex], &v );
         v *= weight[iWeight];

         points[vertIndex] += v;
      }

      // compute bounds for the skinned mesh
      for (S32 iVert = 0; iVert < initialVerts.size(); iVert++)
         bounds.extend( points[iVert] );
   }
   else
   {
      MatrixF transform = getMeshTransform(TSShapeLoader::DefaultTime);
      TSShapeLoader::zapScale(transform);

      for (S32 iVert = 0; iVert < points.size(); iVert++)
      {
         Point3F p;
         transform.mulP(points[iVert], &p);
         bounds.extend(p);
      }
   }
}

void AppMesh::computeNormals()
{
   // Clear normals
   normals.setSize( points.size() );
   for (S32 iNorm = 0; iNorm < normals.size(); iNorm++)
      normals[iNorm] = Point3F::Zero;

   // Sum triangle normals for each vertex
   for (S32 iPrim = 0; iPrim < primitives.size(); iPrim++)
   {
      const TSDrawPrimitive& prim = primitives[iPrim];

      for (S32 iInd = 0; iInd < prim.numElements; iInd += 3)
      {
         // Compute the normal for this triangle
         S32 idx0 = indices[prim.start + iInd + 0];
         S32 idx1 = indices[prim.start + iInd + 1];
         S32 idx2 = indices[prim.start + iInd + 2];

         const Point3F& v0 = points[idx0];
         const Point3F& v1 = points[idx1];
         const Point3F& v2 = points[idx2];

         Point3F n;
         mCross(v2 - v0, v1 - v0, &n);
         n.normalize();    // remove this to use 'weighted' normals (large triangles will have more effect)

         normals[idx0] += n;
         normals[idx1] += n;
         normals[idx2] += n;
      }
   }

   // Normalize the vertex normals (this takes care of averaging the triangle normals)
   for (S32 iNorm = 0; iNorm < normals.size(); iNorm++)
      normals[iNorm].normalize();
}

TSMesh* AppMesh::constructTSMesh()
{
   if (points.empty() || normals.empty() || primitives.empty() || indices.empty())
      return NULL;

   TSMesh* tsmesh;
   if (isSkin())
   {
      TSSkinMesh* tsskin = new TSSkinMesh();
      tsmesh = tsskin;

      // Copy skin elements
      tsskin->weight = weight;
      tsskin->boneIndex = boneIndex;
      tsskin->vertexIndex = vertexIndex;
      tsskin->batchData.nodeIndex = nodeIndex;
      tsskin->batchData.initialTransforms = initialTransforms;
      tsskin->batchData.initialVerts = initialVerts;
      tsskin->batchData.initialNorms = initialNorms;
   }
   else
   {
      tsmesh = new TSMesh();
   }

   // Copy mesh elements
   tsmesh->mVerts = points;
   tsmesh->mNorms = normals;
   tsmesh->mTverts = uvs;
   tsmesh->mPrimitives = primitives;
   tsmesh->mIndices = indices;
   tsmesh->mColors = colors;
   tsmesh->mTverts2 = uv2s;

   // Finish initializing the shape
   tsmesh->setFlags(flags);
   tsmesh->updateMeshFlags();
   tsmesh->computeBounds();
   tsmesh->numFrames = numFrames;
   tsmesh->numMatFrames = numMatFrames;
   tsmesh->vertsPerFrame = vertsPerFrame;
   tsmesh->createTangents(tsmesh->mVerts, tsmesh->mNorms);
   tsmesh->mEncodedNorms.set(NULL,0);

   return tsmesh;
}

void AppMesh::attachMorphs(TSShape* shape, TSMesh* mesh) const
{
   if (!shape || !mesh)
      return;
   const U32 numVerts = points.size();
   for (const Morph& m : morphs)
   {
      if ((U32)m.dPos.size() != numVerts)
         continue;
      TSMesh::MorphTarget t;
      t.morph = shape->addMorph(m.name, m.weight);
      for (U32 v = 0; v < numVerts; v++)
      {
         const Point3F dn = ((U32)m.dNorm.size() == numVerts) ? m.dNorm[v] : Point3F::Zero;
         if (m.dPos[v].lenSquared() <= 1e-12f && dn.lenSquared() <= 1e-10f)
            continue;   // a vertex this target doesn't move
         t.verts.push_back(v);
         t.dPos.push_back(m.dPos[v]);
         t.dNorm.push_back(dn);
      }
      // a target that moves nothing still gets its name (a sequence may key it), but no list
      if (!t.verts.empty())
         mesh->mMorphTargets.push_back(t);
   }
}

bool AppMesh::isBillboard()
{
   return !dStrnicmp(getName(),"BB::",4) || !dStrnicmp(getName(),"BB_",3) || isBillboardZAxis();
}

bool AppMesh::isBillboardZAxis()
{
   return !dStrnicmp(getName(),"BBZ::",5) || !dStrnicmp(getName(),"BBZ_",4);
}

//-----------------------------------------------------------------------------
// meshoptimizer at import

bool AppMesh::optimizeMeshOrder()
{
   // one frame of plain triangle lists only: vertex animation and strips keep their order
   const U32 numVerts = points.size();
   if (numVerts == 0 || indices.empty() || numFrames > 1 || numMatFrames > 1 || normals.size() != numVerts)
      return false;
   if (vertsPerFrame != 0 && (U32)vertsPerFrame != numVerts)
      return false;
   for (S32 i = 0; i < primitives.size(); i++)
   {
      const TSDrawPrimitive& prim = primitives[i];
      if ((prim.matIndex & TSDrawPrimitive::TypeMask) != TSDrawPrimitive::Triangles || (prim.numElements % 3) != 0 ||
          prim.start < 0 || prim.start + prim.numElements > indices.size())
         return false;
   }
   for (S32 i = 0; i < indices.size(); i++)
      if (indices[i] >= numVerts)
         return false;
   if (isSkin() && (weight.size() != vertexIndex.size() || boneIndex.size() != vertexIndex.size()))
      return false;

   const F32 acmrBefore = TSMeshOptimize::fifoAcmr(indices.address(), indices.size(), numVerts);

   // triangles in vertex cache order, vertices in the order they're first used: one remap for every per-vertex
   // array, the skin's influences included
   Vector<U32> remap;
   const U32 newCount = TSMeshOptimize::optimizeOrder(indices, primitives, numVerts, remap);
   TSMeshOptimize::remapArray(points, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(normals, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(uvs, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(uv2s, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(colors, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(initialVerts, remap, numVerts, newCount);
   TSMeshOptimize::remapArray(initialNorms, remap, numVerts, newCount);
   if (vertsPerFrame != 0)
      vertsPerFrame = newCount;
   if (isSkin())
      TSMeshOptimize::remapInfluences(vertexIndex, boneIndex, weight, remap, numVerts);
   for (Morph& m : morphs)
   {
      TSMeshOptimize::remapArray(m.dPos, remap, numVerts, newCount);
      TSMeshOptimize::remapArray(m.dNorm, remap, numVerts, newCount);
   }

   const F32 acmrAfter = TSMeshOptimize::fifoAcmr(indices.address(), indices.size(), newCount);
   Con::printf("[meshopt] %s: %d triangles, vertex cache misses per triangle %.2f -> %.2f, vertices %d -> %d",
      getName(), indices.size() / 3, acmrBefore, acmrAfter, numVerts, newCount);
   return true;
}
