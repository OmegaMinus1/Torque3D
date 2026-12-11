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

#ifndef _TSMESHOPTIMIZE_H_
#define _TSMESHOPTIMIZE_H_

#ifndef _TSMESH_H_
#include "ts/tsMesh.h"
#endif

/// meshoptimizer for Torque meshes: one remap table moves every per-vertex array, a skin's influences included.
namespace TSMeshOptimize
{
   /// Vertex cache misses per triangle with a 16-entry FIFO cache.
   F32 fifoAcmr(const U32* indices, U32 count, U32 numVerts);

   /// Put each triangle-list primitive in vertex cache order, then number the vertices in the order the triangles
   /// first use them (unused ones get ~0). Rewrites indices; fills remap (old -> new); returns the new vertex count.
   U32 optimizeOrder(Vector<U32>& indices, const Vector<TSDrawPrimitive>& primitives, U32 numVerts, Vector<U32>& remap);

   /// Move a per-vertex array through remap; an array of another size is left as it is.
   template<class T> void remapArray(Vector<T>& a, const Vector<U32>& remap, U32 numVerts, U32 newCount)
   {
      if ((U32)a.size() != numVerts)
         return;
      Vector<T> out;
      out.setSize(newCount);
      for (U32 i = 0; i < numVerts; i++)
         if (remap[i] != ~0u)
            out[remap[i]] = a[i];
      a = out;
   }

   /// A skin's influences to the new vertex numbers (a dropped vertex's go), grouped by vertex in order, as
   /// TSSkinMesh::createSkinBatchData reads them.
   void remapInfluences(Vector<S32>& vertexIndex, Vector<S32>& boneIndex, Vector<F32>& weight,
                        const Vector<U32>& remap, U32 numVerts);

   /// Simplify an editable mesh (TSShape::copyMesh) in place to about ratio of its triangles, within maxError of
   /// its size: each material's triangles on their own, the vertices one material shares with another locked so the
   /// seams stay closed, normals and UVs weighed; then put in cache and fetch order. False if the mesh can't be
   /// (vertex animation, strips); true with *triangles set otherwise.
   bool simplify(TSMesh* mesh, F32 ratio, F32 maxError, U32* triangles, F32* resultError);
}

#endif // _TSMESHOPTIMIZE_H_
