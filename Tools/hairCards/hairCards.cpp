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

// hairCards: grows strands (a .hair file, for HairStrands) from a character's hair cards in a Maya ASCII file.
//
// Each card (a connected piece of the hair mesh) has a UV island on the hair texture, its length along u or v.
// Strands run along the island's length from its root end (the end where the texture's painted hair is solid, as it
// thins toward the tips: the same for every card, as one texture has one way up; --root overrides) to the other,
// each written root first, as the .hair format has them, placed across its
// width where the texture's alpha says hair is painted, each point put on the card through the triangle its UV
// falls in. Each point takes the texture's colour (alpha-weighted, linear) and its opacity from the alpha (opaque
// from --opaqueAt up, as the cards' alpha test shows them, fading to none at --cut, the root as opaque as the
// strand gets further on, the texture's alpha taking over toward the tip); a strand stops where the alpha runs out.
// The points are written in the attach joint's space at bind, in metres, for a HairStrands mounted on the shape
// with attachNode set to it.
//
// Build (from the repository root):
//   g++ -O2 -std=c++17 -IEngine/source -IEngine/lib/assimp/contrib/stb Engine/source/ts/maya/mayaAscii.cpp
//       Tools/hairCards/hairCards.cpp -o hairCards
// Run:
//   ./hairCards rig.ma Hair head out.hair --texture Hair_BaseColor.png [--opacity Hair_OP.png] [options]
// Options (lengths in millimetres):
//   --density N     strands tried per millimetre of card width (5)
//   --accept A      a strand is kept with probability (its mean alpha / A), capped at 1 (0.5)
//   --cut A         a strand's tip is trimmed to where the alpha last reaches A (0.1)
//   --step MM       point spacing along a strand (4)
//   --thickness MM  strand diameter at the root; tips half that (0.18)
//   --depth MM      strands spread this far either side of the card, so cards gain volume (1.5)
//   --opaqueAt A    alpha from which a point is opaque, as a card material's alpha test makes it (96/255, the
//                   importer's alphaRef); below it the transparency rises to 1 at the cut
//   --alphaRamp P   from root to tip a point takes the texture's alpha by (distance along)^P, the rest the
//                   strand's most opaque further on (1: evenly; higher keeps more of the strand solid)
//   --lengthJitter F  each strand ends up to this share of its length short of the card's edge (0.15)
//   --opacityScale S  the transparency is scaled by S (1)
//   --tipFade F     strands see-through as they thin: opacity times 1 - F (distance along)^1.5, so roots stay
//                   whole and a tip keeps 1 - F of what it had (0.4)
//   --seed N        seed of the random placement (1)
//   --root R        which end of the texture is the root: alpha (where its hair is solid; the default), joint
//                   (the end nearer the attach joint, which takes the tips for roots in hair hanging below a
//                   neck joint), lo or hi (low or high u/v)

#include "ts/maya/mayaAscii.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace
{
   struct V3 { double x = 0, y = 0, z = 0; };
   V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
   V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
   V3 operator*(V3 a, double s) { return { a.x * s, a.y * s, a.z * s }; }
   double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
   V3 cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
   double len(V3 a) { return std::sqrt(dot(a, a)); }

   struct Corner { V3 pos; double u, v; int source; };

   struct Image
   {
      int w = 0, h = 0, n = 0;
      std::vector<unsigned char> px;
      bool load(const char* path)
      {
         unsigned char* d = stbi_load(path, &w, &h, &n, 0);
         if (!d)
            return false;
         px.assign(d, d + (size_t)w * h * n);
         stbi_image_free(d);
         return true;
      }
      // channel c of the texel at (x, y), clamped
      float at(int x, int y, int c) const
      {
         x = std::clamp(x, 0, w - 1);
         y = std::clamp(y, 0, h - 1);
         return px[((size_t)y * w + x) * n + std::min(c, n - 1)] / 255.0f;
      }
   };

   double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

   struct Options
   {
      double density = 5.0, accept = 0.5, cut = 0.1, opaqueAt = 96.0 / 255.0, step = 4.0, thickness = 0.18, depth = 1.5;
      double opacityScale = 1.0, alphaRamp = 1.0, lengthJitter = 0.15, tipFade = 0.4;
      unsigned seed = 1;
      std::string root = "alpha";   ///< Which end is the root: alpha, joint, lo or hi.
   };

   struct UnionFind
   {
      std::vector<int> p;
      explicit UnionFind(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0); }
      int find(int a) { while (p[a] != a) a = p[a] = p[p[a]]; return a; }
      void join(int a, int b) { a = find(a); b = find(b); if (a != b) p[b] = a; }
   };
}

int main(int argc, char** argv)
{
   if (argc < 5)
   {
      std::fprintf(stderr, "usage: hairCards rig.ma meshName joint out.hair --texture colour.png [--opacity op.png] "
                           "[--density N] [--accept A] [--cut A] [--opaqueAt A] [--alphaRamp P] [--step mm] [--thickness mm] "
                           "[--depth mm] [--lengthJitter F] "
                           "[--opacityScale S] [--tipFade F] [--seed N] [--root alpha|joint|lo|hi]\n");
      return 2;
   }
   const std::string maPath = argv[1], meshName = argv[2], jointName = argv[3], outPath = argv[4];
   std::string texPath, opPath;
   Options opt;
   for (int i = 5; i + 1 < argc; i += 2)
   {
      const std::string k = argv[i];
      const char* v = argv[i + 1];
      if (k == "--texture") texPath = v;
      else if (k == "--opacity") opPath = v;
      else if (k == "--density") opt.density = std::atof(v);
      else if (k == "--accept") opt.accept = std::atof(v);
      else if (k == "--cut") opt.cut = std::atof(v);
      else if (k == "--opaqueAt") opt.opaqueAt = std::atof(v);
      else if (k == "--alphaRamp") opt.alphaRamp = std::atof(v);
      else if (k == "--lengthJitter") opt.lengthJitter = std::atof(v);
      else if (k == "--step") opt.step = std::atof(v);
      else if (k == "--thickness") opt.thickness = std::atof(v);
      else if (k == "--depth") opt.depth = std::atof(v);
      else if (k == "--opacityScale") opt.opacityScale = std::atof(v);
      else if (k == "--tipFade") opt.tipFade = std::atof(v);
      else if (k == "--seed") opt.seed = (unsigned)std::atoi(v);
      else if (k == "--root") opt.root = v;
      else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }
   }
   if (texPath.empty())
   {
      std::fprintf(stderr, "--texture is needed\n");
      return 2;
   }

   Image tex, op;
   if (!tex.load(texPath.c_str()))
   {
      std::fprintf(stderr, "can't read %s\n", texPath.c_str());
      return 1;
   }
   if (!opPath.empty() && !op.load(opPath.c_str()))
   {
      std::fprintf(stderr, "can't read %s\n", opPath.c_str());
      return 1;
   }
   const Image* alphaImg = !opPath.empty() ? &op : (tex.n == 4 ? &tex : nullptr);
   const int alphaChan = !opPath.empty() ? 0 : 3;
   if (!alphaImg)
      std::printf("note: no alpha (the texture has none and no --opacity): every strand opaque and kept\n");

   MayaAscii::Scene scene;
   std::string err;
   if (!MayaAscii::loadFile(maPath, scene, &err))
   {
      std::fprintf(stderr, "%s: %s\n", maPath.c_str(), err.c_str());
      return 1;
   }
   const MayaAscii::Mesh* mesh = nullptr;
   for (const MayaAscii::Mesh& m : scene.meshes)
      if (m.name == meshName)
         mesh = &m;
   if (!mesh)
   {
      std::fprintf(stderr, "no mesh %s\n", meshName.c_str());
      return 1;
   }
   const int joint = scene.find(jointName);
   if (joint < 0)
   {
      std::fprintf(stderr, "no joint %s\n", jointName.c_str());
      return 1;
   }
   // World space at bind to the joint's: the skin's inverse bind when the joint is one of its influences.
   MayaAscii::Mat4 toJoint = scene.worldMatrix(joint, false, 0.0).inverse();
   bool fromSkin = false;
   if (mesh->skinned)
      for (size_t j = 0; j < mesh->joints.size(); j++)
         if (mesh->joints[j] == joint)
         {
            toJoint = mesh->inverseBind[j];
            fromSkin = true;
         }
   if (!mesh->skinned)
   {
      // unskinned vertices are in the mesh transform's space: to world first
      const MayaAscii::Mat4 world = scene.worldMatrix(mesh->transform, false, 0.0);
      toJoint = toJoint * world;
   }
   // Torque's nodes keep no scale (a rig may scale a joint: this one's head is 1.06), so the joint's space here
   // is its rotation and position alone, as the node will carry the strands.
   MayaAscii::Mat4 fromJoint = toJoint.inverse();
   double jointScale[3];
   for (int c = 0; c < 3; c++)
   {
      double* col = &fromJoint.m[c * 4];
      jointScale[c] = std::sqrt(col[0] * col[0] + col[1] * col[1] + col[2] * col[2]);
      for (int r = 0; r < 3; r++)
         col[r] /= jointScale[c] > 0 ? jointScale[c] : 1.0;
   }
   toJoint = fromJoint.inverse();
   const double origin[3] = { 0, 0, 0 };
   double jw[3];
   fromJoint.transformPoint(origin, jw);
   const V3 jointPos { jw[0], jw[1], jw[2] };
   const double mm = 0.001 / scene.metersPerUnit;   // a millimetre in the file's units

   // Every corner of the mesh, and its triangles.
   std::vector<Corner> corners;
   std::vector<std::array<int, 3>> tris;
   for (const MayaAscii::MeshPart& part : mesh->parts)
   {
      const int base = (int)corners.size();
      for (const MayaAscii::Vertex& v : part.vertices)
      {
         V3 p { v.pos[0], v.pos[1], v.pos[2] };
         if (!mesh->skinned)
         {
            double in[3] = { p.x, p.y, p.z }, out[3];
            scene.worldMatrix(mesh->transform, false, 0.0).transformPoint(in, out);
            p = { out[0], out[1], out[2] };
         }
         corners.push_back({ p, v.uv[0], v.uv[1], v.source });
      }
      for (size_t i = 0; i + 2 < part.indices.size(); i += 3)
         tris.push_back({ base + (int)part.indices[i], base + (int)part.indices[i + 1], base + (int)part.indices[i + 2] });
   }

   // Cards: pieces joined by shared vertices (a UV seam splits a vertex's corners, so join by source too).
   UnionFind uf(corners.size());
   {
      std::vector<int> bySource;
      for (size_t i = 0; i < corners.size(); i++)
      {
         const int s = corners[i].source;
         if (s >= (int)bySource.size())
            bySource.resize(s + 1, -1);
         if (bySource[s] < 0)
            bySource[s] = (int)i;
         else
            uf.join(bySource[s], (int)i);
      }
      for (const auto& t : tris)
      {
         uf.join(t[0], t[1]);
         uf.join(t[0], t[2]);
      }
   }
   std::vector<int> cardOf(corners.size(), -1);
   std::vector<std::vector<int>> cardTris;
   {
      std::vector<int> idOfRoot(corners.size(), -1);
      for (size_t t = 0; t < tris.size(); t++)
      {
         const int r = uf.find(tris[t][0]);
         if (idOfRoot[r] < 0)
         {
            idOfRoot[r] = (int)cardTris.size();
            cardTris.emplace_back();
         }
         cardTris[idOfRoot[r]].push_back((int)t);
      }
   }

   std::mt19937 rng(opt.seed);
   std::uniform_real_distribution<double> uni(0.0, 1.0);

   // Bilinear alpha and alpha-weighted colour over a square of texels around (u, v).
   auto sample = [&](double u, double v, int radius, double rgb[3]) -> double
   {
      const double fx = u * tex.w - 0.5, fy = (1.0 - v) * tex.h - 0.5;
      const int cx = (int)std::floor(fx), cy = (int)std::floor(fy);
      double sumA = 0, sumW = 0, sum[3] = { 0, 0, 0 }, sumC[3] = { 0, 0, 0 };
      for (int y = cy - radius; y <= cy + 1 + radius; y++)
         for (int x = cx - radius; x <= cx + 1 + radius; x++)
         {
            const double a = alphaImg ? alphaImg->at((int)std::lround((x + 0.5) / tex.w * alphaImg->w - 0.5),
                                                     (int)std::lround((y + 0.5) / tex.h * alphaImg->h - 0.5), alphaChan)
                                      : 1.0;
            sumA += a;
            sumW += 1.0;
            for (int c = 0; c < 3; c++)
            {
               const double lin = srgbToLinear(tex.at(x, y, c));
               sum[c] += lin * a;
               sumC[c] += lin;
            }
         }
      const double alpha = sumA / sumW;
      for (int c = 0; c < 3; c++)
         rgb[c] = sumA > 1e-6 ? sum[c] / sumA : sumC[c] / sumW;
      return alpha;
   };

   struct Strand { std::vector<V3> pts; std::vector<float> transparency; std::vector<V3> color; };
   std::vector<Strand> strands;
   size_t cardsAlongU = 0, rootAtMin = 0, skippedCards = 0, tried = 0, misses = 0;
   double totalWidth = 0;

   // Which end of the texture is the root: where its painted hair is solid (summed over the islands' ends);
   // failing that, the end the cards whose ends lie clearly at different distances from the joint have nearer
   // it (a card lying across the head can't tell). Every card follows it.
   bool rootLoAll = false;
   double voteLo = 0, voteHi = 0, alphaLo = 0, alphaHi = 0;
   for (int pass = 0; pass < 2; pass++)
   for (const std::vector<int>& ct : cardTris)
   {
      if (pass == 1 && &ct == cardTris.data())
      {
         // The root is the end where the painted hair is solid; it thins
         // toward the tip. Only when the texture can't tell (no alpha, or
         // both ends alike), the end nearer the joint (which fails for hair
         // hanging below a neck joint: its tips are nearer).
         const bool alphaTells = alphaImg && std::fabs(alphaLo - alphaHi) > 0.05 * std::max(alphaLo, alphaHi);
         if (opt.root == "lo" || opt.root == "hi")
            rootLoAll = opt.root == "lo";
         else if (opt.root == "alpha" && alphaTells)
            rootLoAll = alphaLo > alphaHi;
         else
            rootLoAll = voteLo > voteHi;
         std::printf("root end: %s (alpha near the low end %.3f, the high end %.3f; joint vote %.0f low, %.0f high; --root %s)\n",
                     rootLoAll ? "low" : "high", alphaLo, alphaHi, voteLo, voteHi, opt.root.c_str());
      }
      // The island's box and how far a unit of u and of v goes on the card (area-weighted).
      double umin = 1e30, umax = -1e30, vmin = 1e30, vmax = -1e30, dU = 0, dV = 0, area = 0;
      for (int t : ct)
      {
         const Corner& a = corners[tris[t][0]];
         const Corner& b = corners[tris[t][1]];
         const Corner& c = corners[tris[t][2]];
         for (const Corner* k : { &a, &b, &c })
         {
            umin = std::min(umin, k->u); umax = std::max(umax, k->u);
            vmin = std::min(vmin, k->v); vmax = std::max(vmax, k->v);
         }
         const V3 e1 = b.pos - a.pos, e2 = c.pos - a.pos;
         const double d1u = b.u - a.u, d1v = b.v - a.v, d2u = c.u - a.u, d2v = c.v - a.v;
         const double det = d1u * d2v - d2u * d1v;
         if (std::fabs(det) < 1e-14)
            continue;
         const V3 dPdu = (e1 * d2v - e2 * d1v) * (1.0 / det);
         const V3 dPdv = (e2 * d1u - e1 * d2u) * (1.0 / det);
         const double ar = len(cross(e1, e2)) * 0.5;
         dU += len(dPdu) * ar;
         dV += len(dPdv) * ar;
         area += ar;
      }
      if (area <= 0 || umax - umin < 1e-6 || vmax - vmin < 1e-6)
      {
         skippedCards += pass;
         continue;
      }
      dU /= area;
      dV /= area;
      const bool alongU = dU * (umax - umin) > dV * (vmax - vmin);
      cardsAlongU += (alongU && pass) ? 1 : 0;
      const double lmin = alongU ? umin : vmin, lmax = alongU ? umax : vmax;   // length
      const double cmin = alongU ? vmin : umin, cmax = alongU ? vmax : umax;   // width
      const double lenUnits = (alongU ? dU : dV) * (lmax - lmin);
      const double widthUnits = (alongU ? dV : dU) * (cmax - cmin);
      totalWidth += pass ? widthUnits : 0.0;

      // The ends' distances from the joint (the fallback vote).
      V3 sumLo, sumHi;
      int nLo = 0, nHi = 0;
      for (int t : ct)
         for (int k = 0; k < 3; k++)
         {
            const Corner& c = corners[tris[t][k]];
            const double l = ((alongU ? c.u : c.v) - lmin) / (lmax - lmin);
            if (l < 0.15) { sumLo = sumLo + c.pos; nLo++; }
            if (l > 0.85) { sumHi = sumHi + c.pos; nHi++; }
         }
      const double dLo = nLo ? len(sumLo * (1.0 / nLo) - jointPos) : 1e30, dHi = nHi ? len(sumHi * (1.0 / nHi) - jointPos) : 1e30;
      if (pass == 0)
      {
         const double w = std::fabs(dLo - dHi) / std::max(lenUnits, 1e-9);
         if (w > 0.25)
            (dLo < dHi ? voteLo : voteHi) += 1.0;
         // The texture's alpha in the island's first and last tenth of its
         // length (from 2% in), across its middle, weighted by the card's width.
         double rgb[3];
         for (int e = 0; e < 2; e++)
            for (int i = 0; i < 5; i++)
               for (int j = 0; j < 5; j++)
               {
                  const double l = e == 0 ? 0.02 + 0.02 * i : 0.98 - 0.02 * i;
                  const double c = 0.2 + 0.15 * j;
                  const double ll = lmin + (lmax - lmin) * l, cc = cmin + (cmax - cmin) * c;
                  const double a = sample(alongU ? ll : cc, alongU ? cc : ll, 1, rgb) * widthUnits / 25.0;
                  (e == 0 ? alphaLo : alphaHi) += a;
               }
         continue;
      }
      const bool rootLo = rootLoAll;
      rootAtMin += (dLo <= dHi) ? 1 : 0;
      if (pass == 1 && getenv("HAIRCARDS_DEBUG"))
         std::printf("card %zu: %zu tris, along %c, length %.1f mm, width %.1f mm, ends %.1f / %.1f mm from the joint, uv %.3f-%.3f x %.3f-%.3f\n",
                     (size_t)(&ct - cardTris.data()), ct.size(), alongU ? 'u' : 'v', lenUnits / mm, widthUnits / mm, dLo / mm, dHi / mm, umin, umax, vmin, vmax);

      // (u, v) on the card: the position and the face normal of the triangle it falls in.
      auto place = [&](double u, double v, V3& pos, V3& nrm) -> bool
      {
         for (int t : ct)
         {
            const Corner& a = corners[tris[t][0]];
            const Corner& b = corners[tris[t][1]];
            const Corner& c = corners[tris[t][2]];
            const double d1u = b.u - a.u, d1v = b.v - a.v, d2u = c.u - a.u, d2v = c.v - a.v;
            const double det = d1u * d2v - d2u * d1v;
            if (std::fabs(det) < 1e-14)
               continue;
            const double pu = u - a.u, pv = v - a.v;
            const double s = (pu * d2v - d2u * pv) / det, r = (d1u * pv - pu * d1v) / det;
            const double eps = 1e-5;
            if (s < -eps || r < -eps || s + r > 1 + eps)
               continue;
            pos = a.pos + (b.pos - a.pos) * s + (c.pos - a.pos) * r;
            nrm = cross(b.pos - a.pos, c.pos - a.pos);
            const double n = len(nrm);
            nrm = n > 0 ? nrm * (1.0 / n) : V3 {};
            return true;
         }
         return false;
      };

      const int samples = std::clamp((int)std::ceil(lenUnits / (opt.step * mm)), 3, 64);
      const int candidates = std::max(1, (int)std::lround(widthUnits / mm * opt.density));
      const double texelsPerStrand = (cmax - cmin) / candidates * (alongU ? tex.h : tex.w);
      const int radius = std::clamp((int)std::lround(texelsPerStrand * 0.5) - 1, 0, 8);
      for (int i = 0; i < candidates; i++)
      {
         tried++;
         const double cw = cmin + (cmax - cmin) * ((i + 0.15 + 0.7 * uni(rng)) / candidates);
         const double lift = (uni(rng) * 2.0 - 1.0) * opt.depth * mm;
         Strand s;
         std::vector<double> alpha;
         double meanA = 0;
         bool broken = false;
         for (int k = 0; k <= samples; k++)
         {
            const double f = (double)k / samples;
            const double lw = rootLo ? lmin + (lmax - lmin) * f : lmax - (lmax - lmin) * f;
            const double u = alongU ? lw : cw, v = alongU ? cw : lw;
            V3 pos, nrm;
            if (!place(u, v, pos, nrm))
            {
               broken = true;
               break;
            }
            double rgb[3];
            const double a = sample(u, v, radius, rgb);
            // Spread off the card, less at the root so the strands stay on the scalp.
            s.pts.push_back(pos + nrm * (lift * std::min(1.0, 0.25 + f)));
            s.color.push_back({ rgb[0], rgb[1], rgb[2] });
            alpha.push_back(a);
            meanA += a;
         }
         if (broken || alpha.size() < 2)
         {
            misses++;
            continue;
         }
         meanA /= alpha.size();
         if (uni(rng) * opt.accept > meanA)
            continue;
         // Trim the tip to where the alpha last reaches the cut (the root stays on the scalp).
         size_t first = 0, last = alpha.size() - 1;

         while (last > first && alpha[last] < opt.cut) last--;
         // Strands of a card all end at its edge, which shows as a band: each ends a little short of it.
         last -= std::min(last - first, (size_t)std::floor((last - first) * opt.lengthJitter * uni(rng)));
         if (last - first < 1)
            continue;
         Strand out;
         // A painted strand has gaps along it; the strand itself has none, so from the root on it is as opaque
         // as it gets further along (the most opaque point between it and the tip), and only the tip fades.
         std::vector<double> held(alpha.size());
         double most = 0;
         for (size_t k = last + 1; k-- > first;)
            held[k] = most = std::max(most, alpha[k]);
         for (size_t k = first; k <= last; k++)
         {
            out.pts.push_back(s.pts[k]);
            out.color.push_back(s.color[k]);
            // Solid at the root, the texture's own alpha more and more toward the tip: no band where the
            // held opacity would end, and the tips fade as the texture paints them.
            const double along = last > 0 ? (double)k / last : 1.0;
            const double a = held[k] + (alpha[k] - held[k]) * std::pow(along, opt.alphaRamp);
            // Thinner toward the tip (half the root's diameter there), each strand lets more through.
            const double thin = 1.0 - std::clamp(opt.tipFade, 0.0, 1.0) * std::pow(along, 1.5);
            const double opacity = std::clamp((a - opt.cut) / std::max(opt.opaqueAt - opt.cut, 1e-6), 0.0, 1.0) * thin;
            out.transparency.push_back((float)std::clamp((1.0 - opacity) * opt.opacityScale, 0.0, 1.0));
         }
         strands.push_back(std::move(out));
      }
   }

   // To the joint's space, in metres.
   size_t points = 0;
   for (Strand& s : strands)
   {
      for (V3& p : s.pts)
      {
         const double in[3] = { p.x, p.y, p.z };
         double o[3];
         toJoint.transformPoint(in, o);
         p = V3 { o[0], o[1], o[2] } * scene.metersPerUnit;
      }
      points += s.pts.size();
   }

   // Cem Yuksel's .hair: header, segments, points, thickness, transparency, colours.
   struct Header
   {
      char signature[4];
      uint32_t strands, points, arrays, defaultSegments;
      float defaultThickness, defaultTransparency, defaultColor[3];
      char info[88];
   } h;
   static_assert(sizeof(Header) == 128, "the .hair header is 128 bytes");
   std::memset(&h, 0, sizeof(h));
   std::memcpy(h.signature, "HAIR", 4);
   h.strands = (uint32_t)strands.size();
   h.points = (uint32_t)points;
   h.arrays = 1 | 2 | 4 | 8 | 16;
   h.defaultThickness = (float)(opt.thickness * 0.001);
   std::snprintf(h.info, sizeof(h.info), "hairCards: %s %s, %s space, metres", meshName.c_str(),
                 maPath.substr(maPath.find_last_of("/\\") + 1).c_str(), jointName.c_str());
   FILE* f = std::fopen(outPath.c_str(), "wb");
   if (!f)
   {
      std::fprintf(stderr, "can't write %s\n", outPath.c_str());
      return 1;
   }
   std::fwrite(&h, sizeof(h), 1, f);
   for (const Strand& s : strands)
   {
      const uint16_t n = (uint16_t)(s.pts.size() - 1);
      std::fwrite(&n, 2, 1, f);
   }
   for (const Strand& s : strands)
      for (const V3& p : s.pts)
      {
         const float xyz[3] = { (float)p.x, (float)p.y, (float)p.z };
         std::fwrite(xyz, 4, 3, f);
      }
   for (const Strand& s : strands)
      for (size_t k = 0; k < s.pts.size(); k++)
      {
         // root to tip: the full diameter to half of it
         const float d = (float)(opt.thickness * 0.001 * (1.0 - 0.5 * k / (s.pts.size() - 1)));
         std::fwrite(&d, 4, 1, f);
      }
   for (const Strand& s : strands)
      std::fwrite(s.transparency.data(), 4, s.transparency.size(), f);
   for (const Strand& s : strands)
      for (const V3& c : s.color)
      {
         const float rgb[3] = { (float)c.x, (float)c.y, (float)c.z };
         std::fwrite(rgb, 4, 3, f);
      }
   std::fclose(f);

   double meanT = 0, meanRgb[3] = { 0, 0, 0 };
   V3 bmin { 1e30, 1e30, 1e30 }, bmax { -1e30, -1e30, -1e30 };
   for (const Strand& s : strands)
      for (size_t k = 0; k < s.pts.size(); k++)
      {
         meanT += s.transparency[k];
         meanRgb[0] += s.color[k].x; meanRgb[1] += s.color[k].y; meanRgb[2] += s.color[k].z;
         const V3& p = s.pts[k];
         bmin = { std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z) };
         bmax = { std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z) };
      }
   const double np = points ? (double)points : 1.0;
   std::printf("mesh %s: %zu triangles, %zu cards (%zu skipped), %zu along u; card width %.0f mm in all\n",
               meshName.c_str(), tris.size(), cardTris.size(), skippedCards, cardsAlongU, totalWidth / mm);
   std::printf("roots at the texture's %s end (joint vote %.0f low, %.0f high; %zu cards' low end is the nearer the joint)\n",
               rootLoAll ? "low" : "high", voteLo, voteHi, rootAtMin);
   std::printf("joint %s (%s), at %.1f %.1f %.1f (file units), its scale %.3f %.3f %.3f left out\n", jointName.c_str(),
               fromSkin ? "the skin's inverse bind" : "its world matrix", jointPos.x, jointPos.y, jointPos.z,
               jointScale[0], jointScale[1], jointScale[2]);
   std::printf("strands %zu of %zu tried (%zu off the island), points %zu; mean transparency %.3f, "
               "mean colour %.3f %.3f %.3f (linear)\n", strands.size(), tried, misses, points, meanT / np,
               meanRgb[0] / np, meanRgb[1] / np, meanRgb[2] / np);
   std::printf("bounds in the joint's space (m): %.3f %.3f %.3f to %.3f %.3f %.3f\n", bmin.x, bmin.y, bmin.z,
               bmax.x, bmax.y, bmax.z);
   std::printf("wrote %s\n", outPath.c_str());
   return 0;
}
