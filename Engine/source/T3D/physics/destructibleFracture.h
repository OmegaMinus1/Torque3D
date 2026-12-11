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

#ifndef _T3D_PHYSICS_DESTRUCTIBLEFRACTURE_H_
#define _T3D_PHYSICS_DESTRUCTIBLEFRACTURE_H_

#ifndef _MPOINT3_H_
#include "math/mPoint3.h"
#endif
#ifndef _MPOINT2_H_
#include "math/mPoint2.h"
#endif

#include <vector>

/// Fracture geometry for PhysicsDestructible: a shape cut into convex
/// chunks (Voronoi cells), the bonds between neighbours, and each chunk's
/// surfaces to draw. Pure geometry, in the destructible's own frame (Z up);
/// no physics library.
namespace DestructibleFracture
{
   enum Surface
   {
      Outside = 0,   ///< The shape's own faces.
      Crack,         ///< Cut faces (the inside material).
      Inside,        ///< A shell's inner face.
      SurfaceCount
   };

   /// How far each collision hull's faces sit inside the drawn surfaces,
   /// metres: more than a physics engine's convex margin (Bullet's is 0.01),
   /// so pieces cut from one another start apart.
   const F32 kHullInset = 0.015f;

   struct Vertex
   {
      Point3F pos;      ///< In the destructible's frame.
      Point3F normal;
      Point3F tangent;
      Point2F uv;
   };

   struct Mesh
   {
      std::vector<Vertex> verts;
      std::vector<U32> indices;
   };

   struct Chunk
   {
      Point3F centre;              ///< The average of its hull points.
      F32 volume = 0.0f;           ///< Cubic metres.
      std::vector<Point3F> hull;   ///< Points whose convex hull is its collision: the cell
                                   ///< shrunk by kHullInset, so neighbours don't start
                                   ///< inside each other's collision margins.
      Mesh surfaces[SurfaceCount];
      Point3F boundsMin, boundsMax;
   };

   struct Bond
   {
      S32 a = 0, b = 0;            ///< Chunks.
      Point3F centroid;            ///< Of the face they share.
      Point3F normal;              ///< From a toward b.
      F32 area = 0.0f;
   };

   struct Result
   {
      std::vector<Chunk> chunks;
      std::vector<Bond> bonds;
   };

   /// A box (half extents) cut into @a cells Voronoi cells, from random sites
   /// (a seeded LCG). UVs across each face, in metres.
   bool voronoiBox(const Point3F& halfExtents, S32 cells, U32 seed, Result& out);

   /// A hollow sphere (outer radius @a R, inner @a r, 0 for solid) cut through
   /// its thickness. With @a focus above 0 the sites crowd toward the
   /// direction @a impact: small pieces there, larger away (an eggshell).
   bool voronoiShell(F32 R, F32 r, S32 cells, U32 seed, const Point3F& impact, F32 focus, Result& out);
}

#endif // _T3D_PHYSICS_DESTRUCTIBLEFRACTURE_H_
