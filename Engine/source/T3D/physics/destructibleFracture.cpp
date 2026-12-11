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
#include "T3D/physics/destructibleFracture.h"

#include "math/mMathFn.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>

// The cells are convex polyhedra, each the intersection of half-spaces: the
// shape's own faces and the bisector planes to its neighbouring sites. Each
// face is a big square on its plane clipped by every other plane of the cell
// (Sutherland-Hodgman); the faces give the surfaces to draw, the volume (the
// divergence theorem), the bonds (a face two cells share) and the points of
// the collision hull.

namespace DestructibleFracture
{

namespace
{
   /// n.x + d <= 0 inside; j the neighbour whose bisector it is, -1 for the
   /// shape's own faces.
   struct Plane
   {
      Point3F n;
      F32 d;
      S32 j;
   };

   typedef std::vector<Point3F> Poly;

   Poly clip(const Poly& in, const Plane& pl)
   {
      Poly out;
      for (size_t k = 0; k < in.size(); ++k)
      {
         const Point3F& p = in[k];
         const Point3F& q = in[(k + 1) % in.size()];
         const F32 dp = mDot(pl.n, p) + pl.d, dq = mDot(pl.n, q) + pl.d;
         if (dp <= 0.0f)
            out.push_back(p);
         if ((dp < 0.0f && dq > 0.0f) || (dp > 0.0f && dq < 0.0f))
            out.push_back(p + (q - p) * (dp / (dp - dq)));
      }
      return out;
   }

   Poly clipCell(Poly p, const std::vector<Plane>& planes, S32 skip)
   {
      for (size_t k = 0; k < planes.size() && p.size() >= 3; ++k)
         if (S32(k) != skip)
            p = clip(p, planes[k]);
      return p.size() >= 3 ? p : Poly();
   }

   void tangentBasis(const Point3F& n, Point3F& u, Point3F& v)
   {
      u = mCross(n, mFabs(n.x) < 0.9f ? Point3F(1, 0, 0) : Point3F(0, 1, 0));
      u.normalize();
      v = mCross(n, u);
   }

   /// A big square on the plane, anticlockwise about n.
   Poly planeQuad(const Plane& pl, F32 size)
   {
      const Point3F c = pl.n * -pl.d;
      Point3F u, v;
      tangentBasis(pl.n, u, v);
      Poly q;
      q.push_back(c - u * size - v * size);
      q.push_back(c + u * size - v * size);
      q.push_back(c + u * size + v * size);
      q.push_back(c - u * size + v * size);
      return q;
   }

   void polyArea(const Poly& p, const Point3F& n, F32& area, Point3F& centroid)
   {
      area = 0.0f;
      centroid.zero();
      for (size_t k = 1; k + 1 < p.size(); ++k)
      {
         const F32 a = mFabs(mDot(mCross(p[k] - p[0], p[k + 1] - p[0]), n)) * 0.5f;
         area += a;
         centroid += (p[0] + p[k] + p[k + 1]) * (a / 3.0f);
      }
      if (area > 0.0f)
         centroid /= area;
   }

   /// A polygon onto a surface as a fan. sphere 1 / -1: smooth normals out of
   /// / into the centre, spherical UVs; 0: the flat normal n, UVs across the
   /// face in metres.
   void addPoly(Mesh& m, const Poly& p, const Point3F& n, S32 sphere)
   {
      const U32 base = U32(m.verts.size());
      Point3F e1, e2;
      if (!sphere)
         tangentBasis(n, e1, e2);
      for (const Point3F& v : p)
      {
         Vertex out;
         out.pos = v;
         if (sphere)
         {
            Point3F s = v;
            s.normalizeSafe();
            out.normal = s * F32(sphere);
            out.uv.set(0.5f + mAtan2(s.x, s.y) / M_2PI_F, mAcos(mClampF(s.z, -1.0f, 1.0f)) / M_PI_F);
            Point3F t = mCross(Point3F(0, 0, 1), s);
            if (t.lenSquared() < 1e-8f)
               t.set(1, 0, 0);
            t.normalize();
            out.tangent = t;
         }
         else
         {
            out.normal = n;
            out.uv.set(mDot(v, e1), mDot(v, e2));
            out.tangent = e1;
         }
         m.verts.push_back(out);
      }
      for (U32 k = 1; k + 1 < U32(p.size()); ++k)
      {
         m.indices.push_back(base);
         m.indices.push_back(base + k);
         m.indices.push_back(base + k + 1);
      }
   }

   /// The points once each (to a millimetre).
   std::vector<Point3F> unique(const std::vector<Point3F>& pts)
   {
      std::map<std::tuple<S32, S32, S32>, bool> seen;
      std::vector<Point3F> out;
      for (const Point3F& p : pts)
      {
         const auto key = std::make_tuple(S32(mFloor(p.x * 1000.0f + 0.5f)), S32(mFloor(p.y * 1000.0f + 0.5f)),
                                          S32(mFloor(p.z * 1000.0f + 0.5f)));
         if (seen.emplace(key, true).second)
            out.push_back(p);
      }
      return out;
   }

   /// The chunk's centre and bounds from its drawn points, and its collision
   /// hull from @a inset (the cell shrunk); a cell too thin to shrink keeps
   /// its own points pulled halfway to its centre.
   void finishHull(Chunk& c, const std::vector<Point3F>& drawn, const std::vector<Point3F>& inset)
   {
      const std::vector<Point3F> pts = unique(drawn);
      c.centre.zero();
      c.boundsMin.set(F32_MAX, F32_MAX, F32_MAX);
      c.boundsMax.set(-F32_MAX, -F32_MAX, -F32_MAX);
      for (const Point3F& p : pts)
      {
         c.centre += p;
         c.boundsMin.setMin(p);
         c.boundsMax.setMax(p);
      }
      if (!pts.empty())
         c.centre /= F32(pts.size());
      c.hull = unique(inset);
      if (c.hull.size() < 4)
      {
         c.hull = pts;
         for (Point3F& p : c.hull)
            p = c.centre + (p - c.centre) * 0.5f;
      }
      if (pts.size() < 4)
         c.hull.clear();
   }

   struct Lcg
   {
      U32 r;
      explicit Lcg(U32 seed) : r(seed ? seed : 1) {}
      F64 next()
      {
         r = r * 1664525u + 1013904223u;
         return F64(r >> 8) / F64(1 << 24);
      }
   };

   /// A face two cells share, as one of them cut it.
   struct SharedFace
   {
      S32 other;
      Point3F centroid, normal;
      F32 area;
   };

   void addBonds(Result& out, const std::vector<S32>& index, const std::vector<std::vector<SharedFace>>& faces)
   {
      std::map<std::pair<S32, S32>, bool> made;
      for (size_t i = 0; i < faces.size(); ++i)
      {
         for (const SharedFace& f : faces[i])
         {
            const S32 a = index[i], b = index[size_t(f.other)];
            if (a < 0 || b < 0 || f.area < 1e-6f)
               continue;
            if (!made.emplace(std::make_pair(getMin(a, b), getMax(a, b)), true).second)
               continue;
            Bond bond;
            bond.a = a;
            bond.b = b;
            bond.centroid = f.centroid;
            bond.normal = f.normal;
            bond.area = f.area;
            out.bonds.push_back(bond);
         }
      }
   }

   /// An icosahedron split four times (5120 triangles) on the unit sphere,
   /// anticlockwise from outside.
   const std::vector<std::array<Point3F, 3>>& unitIcosphere()
   {
      static std::vector<std::array<Point3F, 3>> tris;
      if (!tris.empty())
         return tris;
      const F32 t = F32((1.0 + std::sqrt(5.0)) / 2.0);
      Point3F v[12] = { {-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                        {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1} };
      const S32 f[20][3] = { {0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                             {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                             {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1} };
      for (U32 i = 0; i < 12; i++)
         v[i].normalize();
      for (const auto& x : f)
         tris.push_back({ v[x[0]], v[x[1]], v[x[2]] });
      for (S32 level = 0; level < 4; ++level)
      {
         std::vector<std::array<Point3F, 3>> next;
         for (const auto& x : tris)
         {
            Point3F a = (x[0] + x[1]) * 0.5f, b = (x[1] + x[2]) * 0.5f, c = (x[2] + x[0]) * 0.5f;
            a.normalize();
            b.normalize();
            c.normalize();
            next.push_back({ x[0], a, c });
            next.push_back({ a, x[1], b });
            next.push_back({ c, b, x[2] });
            next.push_back({ a, b, c });
         }
         tris.swap(next);
      }
      for (auto& x : tris)
         if (mDot(mCross(x[1] - x[0], x[2] - x[0]), x[0]) < 0.0f)
            std::swap(x[1], x[2]);
      return tris;
   }
}

bool voronoiBox(const Point3F& h, S32 cells, U32 seed, Result& out)
{
   out = Result();
   if (cells < 1 || cells > 500 || h.x <= 0.0f || h.y <= 0.0f || h.z <= 0.0f)
      return false;

   Lcg rnd(seed);
   std::vector<Point3F> sites;
   for (S32 i = 0; i < cells; ++i)
   {
      const F32 x = F32(rnd.next() * 2.0 - 1.0) * h.x;
      const F32 y = F32(rnd.next() * 2.0 - 1.0) * h.y;
      const F32 z = F32(rnd.next() * 2.0 - 1.0) * h.z;
      sites.push_back(Point3F(x, y, z));
   }

   const Point3F axes[6] = { {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1} };
   const F32 quadSize = 4.0f * h.len() + 1.0f;
   // A cell's neighbours are among the sites nearest it; the nearest 40 bound
   // it for any even scatter, and keep the clipping from growing as cells².
   const size_t nearest = 40;
   std::vector<S32> index(static_cast<size_t>(cells), -1);
   std::vector<std::vector<SharedFace>> faces(static_cast<size_t>(cells));

   for (S32 i = 0; i < cells; ++i)
   {
      std::vector<Plane> planes;
      for (S32 k = 0; k < 6; ++k)
         planes.push_back({ axes[k], -mFabs(mDot(h, axes[k])), -1 });
      std::vector<S32> near;
      for (S32 j = 0; j < cells; ++j)
         if (j != i && (sites[size_t(j)] - sites[size_t(i)]).lenSquared() > 1e-12f)
            near.push_back(j);
      std::sort(near.begin(), near.end(), [&](S32 a, S32 b) {
         return (sites[size_t(a)] - sites[size_t(i)]).lenSquared() < (sites[size_t(b)] - sites[size_t(i)]).lenSquared();
      });
      if (near.size() > nearest)
         near.resize(nearest);
      for (S32 j : near)
      {
         Point3F n = sites[size_t(j)] - sites[size_t(i)];
         n.normalize();
         const Point3F mid = (sites[size_t(i)] + sites[size_t(j)]) * 0.5f;
         planes.push_back({ n, -mDot(n, mid), j });
      }

      Chunk chunk;
      std::vector<Point3F> pts;
      F32 volume = 0.0f;
      for (size_t k = 0; k < planes.size(); ++k)
      {
         const Poly f = clipCell(planeQuad(planes[k], quadSize), planes, S32(k));
         if (f.size() < 3)
            continue;
         F32 area;
         Point3F centroid;
         polyArea(f, planes[k].n, area, centroid);
         volume += area * -planes[k].d / 3.0f;
         addPoly(chunk.surfaces[k < 6 ? Outside : Crack], f, planes[k].n, 0);
         pts.insert(pts.end(), f.begin(), f.end());
         if (planes[k].j >= 0)
            faces[size_t(i)].push_back({ planes[k].j, centroid, planes[k].n, area });
      }
      std::vector<Point3F> inset;
      std::vector<Plane> shrunk = planes;
      for (Plane& pl : shrunk)
         pl.d += kHullInset;
      for (size_t k = 0; k < shrunk.size(); ++k)
      {
         const Poly f = clipCell(planeQuad(shrunk[k], quadSize), shrunk, S32(k));
         inset.insert(inset.end(), f.begin(), f.end());
      }
      finishHull(chunk, pts, inset);
      if (chunk.hull.size() < 4 || volume <= 0.0f)
         continue;
      chunk.volume = volume;
      index[size_t(i)] = S32(out.chunks.size());
      out.chunks.push_back(std::move(chunk));
   }
   addBonds(out, index, faces);
   return !out.chunks.empty();
}

bool voronoiShell(F32 R, F32 r, S32 cells, U32 seed, const Point3F& impact, F32 focus, Result& out)
{
   out = Result();
   if (cells < 2 || cells > 500 || !(R > 0.0f) || r < 0.0f || r >= R)
      return false;
   focus = mClampF(focus, 0.0f, 1.0f);
   Point3F a = impact;
   if (a.lenSquared() < 1e-12f)
      a.set(0, 0, 1);
   a.normalize();
   Point3F e1, e2;
   tangentBasis(a, e1, e2);

   Lcg rnd(seed);
   std::vector<Point3F> dir;
   for (S32 i = 0; i < cells; ++i)
   {
      F64 u1 = rnd.next(), u2 = rnd.next();
      if (focus > 0.0f)
         u1 = std::pow(u1, 1.0 + 4.0 * focus);
      const F64 ct = 1.0 - 2.0 * u1, s = std::sqrt(getMax(0.0, 1.0 - ct * ct)), ph = 2.0 * M_PI * u2;
      Point3F d = a * F32(ct) + (e1 * F32(std::cos(ph)) + e2 * F32(std::sin(ph))) * F32(s);
      d.normalize();
      dir.push_back(d);
   }

   // The sites are all on one sphere, so every bisector passes through the
   // centre and which site is nearest depends only on direction. For each
   // sphere triangle, the sites that can be nearest somewhere on it: within
   // the nearest's distance (from its centroid) plus twice its radius; a
   // cell's triangles and neighbours come from these, so crowded sites
   // clip exactly.
   const auto& ico = unitIcosphere();
   std::vector<std::vector<S32>> cand(ico.size()), tris(static_cast<size_t>(cells)), nbr(static_cast<size_t>(cells));
   for (size_t t = 0; t < ico.size(); ++t)
   {
      const Point3F c = (ico[t][0] + ico[t][1] + ico[t][2]) / 3.0f;
      const F32 rho = getMax((ico[t][0] - c).len(), getMax((ico[t][1] - c).len(), (ico[t][2] - c).len()));
      F32 dmin = F32_MAX;
      for (const Point3F& s : dir)
         dmin = getMin(dmin, (c - s).len());
      for (S32 k = 0; k < cells; ++k)
         if ((c - dir[size_t(k)]).len() <= dmin + 2.0f * rho + 1e-6f)
            cand[t].push_back(k);
      for (S32 k : cand[t])
      {
         tris[size_t(k)].push_back(S32(t));
         for (S32 j : cand[t])
            if (j != k && std::find(nbr[size_t(k)].begin(), nbr[size_t(k)].end(), j) == nbr[size_t(k)].end())
               nbr[size_t(k)].push_back(j);
      }
   }
   auto apart = [&](S32 i, S32 j) { return (dir[size_t(j)] - dir[size_t(i)]).lenSquared() > 1e-24f; };
   auto bisector = [&](S32 i, S32 j) {
      Point3F n = dir[size_t(j)] - dir[size_t(i)];
      n.normalize();
      return Plane{ n, 0.0f, j };
   };

   std::vector<S32> index(static_cast<size_t>(cells), -1);
   std::vector<std::vector<SharedFace>> faces(static_cast<size_t>(cells));
   for (S32 i = 0; i < cells; ++i)
   {
      std::vector<Plane> planes;
      for (S32 j : nbr[size_t(i)])
         if (apart(i, j))
            planes.push_back(bisector(i, j));
      Chunk chunk;
      std::vector<Point3F> pts;
      std::vector<Poly> outer;
      std::vector<Point3F> inset;
      // shift: how far the bisectors move into the cell (the collision hull's
      // pass); surf < 0 records points only.
      auto sphere = [&](F32 rad, bool in, S32 surf, std::vector<Poly>* keep, F32 shift, std::vector<Point3F>& into) {
         if (rad <= 0.0f)
            return;
         for (S32 t : tris[size_t(i)])
         {
            const auto& tr = ico[size_t(t)];
            Poly p;
            if (in)
               p = { tr[0] * rad, tr[2] * rad, tr[1] * rad };
            else
               p = { tr[0] * rad, tr[1] * rad, tr[2] * rad };
            std::vector<Plane> own;
            for (S32 j : cand[size_t(t)])
               if (j != i && apart(i, j))
               {
                  Plane pl = bisector(i, j);
                  pl.d += shift;
                  own.push_back(pl);
               }
            p = clipCell(p, own, -1);
            if (p.size() < 3)
               continue;
            if (surf >= 0)
               addPoly(chunk.surfaces[surf], p, Point3F::Zero, in ? -1 : 1);
            into.insert(into.end(), p.begin(), p.end());
            if (keep)
               keep->push_back(p);
         }
      };
      sphere(R, false, Outside, &outer, 0.0f, pts);
      sphere(r, true, Inside, NULL, 0.0f, pts);
      // The collision hull: both spheres moved in, the bisectors too. (A solid
      // shell's inner sphere is a point at the centre, which the cell holds.)
      sphere(R - kHullInset, false, -1, NULL, kHullInset, inset);
      if (r > 0.0f)
         sphere(r + kHullInset, true, -1, NULL, kHullInset, inset);
      else
      {
         // A solid shell's pieces meet at the centre; moved in, each piece's
         // tip is along its own direction, past every bisector by the inset
         // (a bisector to site j is |dj - di| / 2 per metre along di).
         F32 nearest = F32_MAX;
         for (S32 j : nbr[size_t(i)])
            if (apart(i, j))
               nearest = getMin(nearest, (dir[size_t(j)] - dir[size_t(i)]).len());
         if (nearest < F32_MAX)
            inset.push_back(dir[size_t(i)] * (2.0f * kHullInset / nearest * 1.01f));
      }
      if (outer.empty())
         continue;

      // Crack faces: on each bisector plane the ring between the spheres'
      // circles (a disc where it misses the inner sphere), in 96 slices, each
      // clipped to the cell.
      for (size_t k = 0; k < planes.size(); ++k)
      {
         const Plane& pl = planes[k];
         const F32 dd = -pl.d;
         if (mFabs(dd) >= R)
            continue;
         Point3F u, v;
         tangentBasis(pl.n, u, v);
         const Point3F c0 = pl.n * dd;
         const F32 ro = mSqrt(R * R - dd * dd), ri = mFabs(dd) < r ? mSqrt(r * r - dd * dd) : 0.0f;
         F32 area = 0.0f;
         Point3F ac(0, 0, 0);
         const S32 M = 96;
         for (S32 m = 0; m < M; ++m)
         {
            const F32 t0 = M_2PI_F * m / M, t1 = M_2PI_F * (m + 1) / M;
            const Point3F d0 = u * mCos(t0) + v * mSin(t0), d1 = u * mCos(t1) + v * mSin(t1);
            Poly q;
            if (ri > 0.0f)
               q = { c0 + d0 * ri, c0 + d0 * ro, c0 + d1 * ro, c0 + d1 * ri };
            else
               q = { c0, c0 + d0 * ro, c0 + d1 * ro };
            q = clipCell(q, planes, S32(k));
            if (q.size() < 3)
               continue;
            F32 qa;
            Point3F qc;
            polyArea(q, pl.n, qa, qc);
            area += qa;
            ac += qc * qa;
            addPoly(chunk.surfaces[Crack], q, pl.n, 0);
         }
         if (area < 1e-7f)
            continue;
         faces[size_t(i)].push_back({ pl.j, ac / area, pl.n, area });
      }

      finishHull(chunk, pts, inset);
      if (chunk.hull.size() < 4)
         continue;
      // The volume from the cell's solid angle (its outer area over R²).
      F32 solid = 0.0f;
      for (const Poly& p : outer)
      {
         Point3F n = p[0];
         n.normalize();
         F32 qa;
         Point3F qc;
         polyArea(p, n, qa, qc);
         solid += qa;
      }
      chunk.volume = solid / (R * R) * (R * R * R - r * r * r) / 3.0f;
      index[size_t(i)] = S32(out.chunks.size());
      out.chunks.push_back(std::move(chunk));
   }
   addBonds(out, index, faces);
   return !out.chunks.empty();
}

} // namespace DestructibleFracture
