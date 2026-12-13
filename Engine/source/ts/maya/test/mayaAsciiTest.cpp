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

// Checks the Maya ASCII reader on the two hand-written scenes next to this file, without the engine or a GPU.
// Build and run (from the repository root):
//   g++ -std=c++17 -IEngine/source Engine/source/ts/maya/mayaAscii.cpp Engine/source/ts/maya/test/mayaAsciiTest.cpp -o mayaAsciiTest
//   ./mayaAsciiTest Engine/source/ts/maya/test

#include "ts/maya/mayaAscii.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace MayaAscii;

static int sFailures = 0;

#define CHECK(cond) do { if (!(cond)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++sFailures; } } while (0)
#define CHECK_NEAR(a, b, eps) do { const double _a = (a), _b = (b); if (std::fabs(_a - _b) > (eps)) { \
   std::printf("  FAIL %s:%d: %s = %g, expected %g\n", __FILE__, __LINE__, #a, _a, _b); ++sFailures; } } while (0)

static void cross(const float a[3], const float b[3], const float c[3], double n[3])
{
   const double u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
   n[0] = u[1] * v[2] - u[2] * v[1];
   n[1] = u[2] * v[0] - u[0] * v[2];
   n[2] = u[0] * v[1] - u[1] * v[0];
}

/// every triangle turns counter-clockwise about its corners' normals, and the normals are unit length
static void checkWindingAndNormals(const MeshPart& p)
{
   int wrong = 0;
   for (size_t i = 0; i + 2 < p.indices.size(); i += 3)
   {
      const Vertex& a = p.vertices[p.indices[i]];
      const Vertex& b = p.vertices[p.indices[i + 1]];
      const Vertex& c = p.vertices[p.indices[i + 2]];
      double n[3];
      cross(a.pos, b.pos, c.pos, n);
      if (n[0] * a.normal[0] + n[1] * a.normal[1] + n[2] * a.normal[2] <= 0.0)
         ++wrong;
   }
   CHECK(wrong == 0);
   for (const Vertex& v : p.vertices)
      CHECK_NEAR(std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]), 1.0, 1e-4);
}

static void testCube(const std::string& dir)
{
   std::printf("cube.ma\n");
   Scene sc;
   std::string err;
   CHECK(loadFile(dir + "/cube.ma", sc, &err));
   if (!err.empty())
      std::printf("  error: %s\n", err.c_str());

   // the camera goes, the cube's transform stays
   CHECK(sc.transforms.size() == 1);
   CHECK(sc.find("crate") == 0);
   CHECK(sc.find("persp") == -1);
   CHECK(sc.meshes.size() == 1);
   CHECK(!sc.animated);
   if (sc.meshes.size() != 1)
      return;
   const Mesh& m = sc.meshes[0];
   CHECK(m.name == "crate");
   CHECK(!m.skinned);

   // two materials by face: faces 0-4 and face 5; hard edges, so 4 corners a face
   CHECK(m.parts.size() == 2);
   CHECK(sc.materials.size() == 2);
   if (m.parts.size() != 2 || sc.materials.size() != 2)
      return;
   const MeshPart& body = m.parts[0];
   const MeshPart& trim = m.parts[1];
   CHECK(body.vertices.size() == 20);
   CHECK(body.indices.size() == 30);
   CHECK(trim.vertices.size() == 4);
   CHECK(trim.indices.size() == 6);
   const Material& crate = sc.materials[size_t(body.material)];
   const Material& blue = sc.materials[size_t(trim.material)];
   CHECK(crate.name == "crateMat");
   CHECK(crate.maps[MapBaseColor] == "C:/projects/crate/sourceimages/crate_diffuse.png");
   CHECK_NEAR(crate.color[0], 0.8, 1e-5);
   CHECK(blue.name == "trimMat");
   CHECK(blue.maps[MapBaseColor].empty());
   CHECK_NEAR(blue.color[2], 0.7, 1e-5);
   checkWindingAndNormals(body);
   checkWindingAndNormals(trim);

   // the front face (+z) keeps its UVs: corner 0 at (0.375, 0)
   bool found = false;
   for (const Vertex& v : body.vertices)
      if (v.source == 0 && v.normal[2] > 0.9f)
      {
         found = true;
         CHECK_NEAR(v.uv[0], 0.375, 1e-6);
         CHECK_NEAR(v.uv[1], 0.0, 1e-6);
         CHECK_NEAR(v.pos[0], -0.5, 1e-6);
      }
   CHECK(found);

   // the transform: 50 up, turned 45 about y, scaled 100
   const Mat4 w = sc.worldMatrix(0, false, 0.0);
   const double c[3] = { 0.5, 0.5, 0.5 };
   double p[3];
   w.transformPoint(c, p);
   CHECK_NEAR(p[0], 70.7107, 1e-3);
   CHECK_NEAR(p[1], 100.0, 1e-6);
   CHECK_NEAR(p[2], 0.0, 1e-6);
}

static void testSkinned(const std::string& dir)
{
   std::printf("skinned.ma\n");
   Scene sc;
   std::string err;
   CHECK(loadFile(dir + "/skinned.ma", sc, &err));
   if (!err.empty())
      std::printf("  error: %s\n", err.c_str());

   CHECK(sc.transforms.size() == 3);
   const int j1 = sc.find("joint1"), j2 = sc.find("joint2"), col = sc.find("column");
   CHECK(j1 >= 0 && j2 >= 0 && col >= 0);
   if (j1 < 0 || j2 < 0 || col < 0)
      return;
   CHECK(sc.transforms[size_t(j2)].parent == j1);
   CHECK(sc.transforms[size_t(j1)].parent == -1);
   CHECK(j1 < j2);                                     // parents first
   CHECK(sc.transforms[size_t(j1)].joint && !sc.transforms[size_t(col)].joint);

   // the animation: three curves, the playback range frames 1-24 at 24 fps
   CHECK(sc.curves.size() == 3);
   CHECK(sc.animated);
   CHECK_NEAR(sc.fps, 24.0, 1e-9);
   CHECK_NEAR(sc.animStart, 1.0 / 24.0, 1e-9);
   CHECK_NEAR(sc.animEnd, 1.0, 1e-9);
   CHECK(sc.transformAnimated(j1) && sc.transformAnimated(j2) && !sc.transformAnimated(col));
   const Transform& t2 = sc.transforms[size_t(j2)];
   CHECK(t2.curve[RZ] >= 0);
   if (t2.curve[RZ] >= 0)
   {
      const Curve& rz = sc.curves[size_t(t2.curve[RZ])];
      const double deg = 3.14159265358979323846 / 180.0;
      CHECK_NEAR(rz.evaluate(12.0 / 24.0), 45.0 * deg, 1e-9);
      CHECK_NEAR(rz.evaluate(6.5 / 24.0), 22.5 * deg, 1e-9);   // auto tangents: flat at the peak and the ends
      CHECK_NEAR(rz.evaluate(0.0), 0.0, 1e-12);                  // held before the first key
   }
   const Curve* ty = sc.transforms[size_t(j1)].curve[TY] >= 0 ? &sc.curves[size_t(sc.transforms[size_t(j1)].curve[TY])] : nullptr;
   CHECK(ty != nullptr);
   if (ty)
      CHECK_NEAR(ty->evaluate(12.0 / 24.0), 20.0 * 11.0 / 23.0, 1e-9);   // linear keys

   CHECK(sc.meshes.size() == 1);
   if (sc.meshes.size() != 1)
      return;
   const Mesh& m = sc.meshes[0];
   CHECK(m.name == "column");
   CHECK(m.skinned);
   CHECK(m.joints.size() == 2);
   CHECK(m.parts.size() == 1);
   if (m.parts.size() != 1 || m.joints.size() != 2)
      return;
   CHECK(m.joints[0] == j1 && m.joints[1] == j2);
   const MeshPart& p = m.parts[0];
   CHECK(p.vertices.size() == 12);                    // all edges soft, one UV a vertex
   CHECK(p.indices.size() == 60);                     // 8 sides and 2 caps, two triangles each
   CHECK(p.skinJoint.size() == 12 && p.skinWeight.size() == 12);
   checkWindingAndNormals(p);
   CHECK(sc.materials.size() == 1 && sc.materials[0].name == "columnMat");

   // the middle ring is shared half and half
   for (size_t v = 0; v < p.vertices.size(); ++v)
   {
      const int src = p.vertices[v].source;
      float w1 = 0.0f, w2 = 0.0f;
      for (int k = 0; k < 4; ++k)
      {
         if (p.skinJoint[v][size_t(k)] == 0) w1 += p.skinWeight[v][size_t(k)];
         if (p.skinJoint[v][size_t(k)] == 1) w2 += p.skinWeight[v][size_t(k)];
      }
      CHECK_NEAR(w1 + w2, 1.0, 1e-6);
      CHECK_NEAR(w2, src < 4 ? 0.0 : (src < 8 ? 0.5 : 1.0), 1e-6);
   }

   // the blend shape: one target, named from the alias, keyed
   CHECK(p.morphs.size() == 1);
   if (p.morphs.size() == 1)
   {
      CHECK(p.morphs[0].name == "bulge");
      CHECK(p.morphs[0].curve >= 0);
      CHECK_NEAR(p.morphs[0].weight, 0.0, 1e-9);
      int moved = 0;
      for (size_t v = 0; v < p.vertices.size(); ++v)
      {
         const auto& d = p.morphs[0].offset[v];
         if (d[0] != 0.0f || d[1] != 0.0f || d[2] != 0.0f)
         {
            ++moved;
            CHECK(p.vertices[v].source >= 4 && p.vertices[v].source < 8);
         }
      }
      CHECK(moved == 4);
      if (p.morphs[0].curve >= 0)
         CHECK_NEAR(sc.curves[size_t(p.morphs[0].curve)].evaluate(1.0), 1.0, 1e-9);
   }

   // skinning a top corner at frame 12: joint2 bent 45 degrees about z, joint1 risen by the linear key
   for (size_t v = 0; v < p.vertices.size(); ++v)
   {
      if (p.vertices[v].source != 9)                   // (10, 100, 10), all joint2
         continue;
      const double in[3] = { p.vertices[v].pos[0], p.vertices[v].pos[1], p.vertices[v].pos[2] };
      CHECK_NEAR(in[1], 100.0, 1e-6);
      const Mat4 skin = sc.worldMatrix(j2, true, 0.5) * m.inverseBind[1];
      double out[3];
      skin.transformPoint(in, out);
      const double r = std::sqrt(0.5), rise = 20.0 * 11.0 / 23.0;
      CHECK_NEAR(out[0], (10.0 - 50.0) * r, 1e-4);
      CHECK_NEAR(out[1], 50.0 + rise + (10.0 + 50.0) * r, 1e-4);
      CHECK_NEAR(out[2], 10.0, 1e-4);
      // at rest (no curves) the bind matrices give the mesh back as it is
      const Mat4 rest = sc.worldMatrix(j2, false, 0.0) * m.inverseBind[1];
      rest.transformPoint(in, out);
      CHECK_NEAR(out[0], in[0], 1e-9);
      CHECK_NEAR(out[1], in[1], 1e-9);
   }
}

static void testRig(const std::string& dir)
{
   std::printf("rig.ma\n");
   Scene sc;
   std::string err;
   CHECK(loadFile(dir + "/rig.ma", sc, &err));
   CHECK(sc.meshes.size() == 1);
   const int hip = sc.find("hip"), knee = sc.find("knee"), ankle = sc.find("ankle");
   CHECK(hip >= 0 && knee >= 0 && ankle >= 0);
   CHECK(sc.find("ctrl") < 0);                                         // drives a joint but holds no mesh
   if (sc.meshes.size() != 1 || hip < 0 || knee < 0 || ankle < 0)
      return;

   // knee's channels come from constraints: its rest pose is its bind pose, turned 90 degrees about Z
   CHECK(!sc.transforms[size_t(hip)].fromBindPose);
   CHECK(sc.transforms[size_t(knee)].fromBindPose);
   const Mat4 kw = sc.worldMatrix(knee, false, 0.0);
   CHECK_NEAR(kw.m[12], 10.0, 1e-9); CHECK_NEAR(kw.m[13], 50.0, 1e-9); CHECK_NEAR(kw.m[14], 0.0, 1e-9);
   CHECK_NEAR(kw.m[0], 0.0, 1e-9); CHECK_NEAR(kw.m[1], 1.0, 1e-9);
   // ankle has its own values, under the knee
   const Mat4 aw = sc.worldMatrix(ankle, false, 0.0);
   CHECK_NEAR(aw.m[12], 10.0, 1e-9); CHECK_NEAR(aw.m[13], 0.0, 1e-9);

   // ankle carries no weight: the mesh keeps hip and knee only, and skins back onto itself at rest
   const Mesh& m = sc.meshes[0];
   CHECK(m.skinned);
   CHECK(m.joints.size() == 2);
   if (m.joints.size() != 2 || m.parts.size() != 1)
      return;
   CHECK(m.joints[0] == hip && m.joints[1] == knee);
   const MeshPart& p = m.parts[0];
   double worst = 0.0;
   for (size_t v = 0; v < p.vertices.size(); ++v)
   {
      const double in[3] = { p.vertices[v].pos[0], p.vertices[v].pos[1], p.vertices[v].pos[2] };
      double out[3] = { 0, 0, 0 };
      for (int k = 0; k < 4; ++k)
      {
         if (p.skinWeight[v][k] <= 0.0f)
            continue;
         CHECK(p.skinJoint[v][k] >= 0 && p.skinJoint[v][k] < 2);
         double t[3];
         (sc.worldMatrix(m.joints[size_t(p.skinJoint[v][k])], false, 0.0) * m.inverseBind[size_t(p.skinJoint[v][k])]).transformPoint(in, t);
         for (int c = 0; c < 3; ++c)
            out[c] += t[c] * p.skinWeight[v][k];
      }
      for (int c = 0; c < 3; ++c)
         worst = std::max(worst, std::fabs(out[c] - in[c]));
   }
   CHECK_NEAR(worst, 0.0, 1e-6);
}

static void testFace(const std::string& dir)
{
   std::printf("face.ma\n");
   Scene sc;
   std::string err;
   CHECK(loadFile(dir + "/face.ma", sc, &err));
   CHECK(sc.meshes.size() == 1);
   if (sc.meshes.size() != 1 || sc.meshes[0].parts.size() != 1)
      return;
   const MeshPart& p = sc.meshes[0].parts[0];
   CHECK(p.morphs.size() == 4);
   auto morph = [&](const char* name) -> const Morph*
   {
      for (const Morph& m : p.morphs)
         if (m.name == name)
            return &m;
      return nullptr;
   };
   const Morph* smile = morph("smile");
   const Morph* raise = morph("raise");
   const Morph* mix = morph("mix");
   const Morph* turn = morph("turn");
   CHECK(smile && raise && mix && turn);
   if (!smile || !raise || !mix || !turn)
      return;
   for (const Morph* m : { smile, raise, mix, turn })
   {
      CHECK(m->curve < 0);                                        // nothing keys the weights over time
      CHECK(m->driver >= 0);                                      // the controls do
   }

   // at rest, from the values the file gives the controls
   CHECK_NEAR(smile->weight, 0.5, 1e-6);                           // the slider set to 0.5
   CHECK_NEAR(raise->weight, 0.0, 1e-6);
   CHECK_NEAR(mix->weight, 0.5, 1e-6);                             // 1 x 0.5 + 0.5 x 0
   CHECK_NEAR(turn->weight, 0.5, 1e-6);                            // 45 degrees, in radians, over pi/2

   // browCtrl.ty is keyed over time, so the scene is animated over the playback range and raise and mix follow it
   CHECK(sc.animated);
   CHECK_NEAR(sc.animStart, 1.0 / 24.0, 1e-9);
   CHECK_NEAR(sc.animEnd, 25.0 / 24.0, 1e-9);
   CHECK(sc.driverAnimated(raise->driver) && sc.driverAnimated(mix->driver));
   CHECK(!sc.driverAnimated(smile->driver) && !sc.driverAnimated(turn->driver));
   CHECK_NEAR(sc.evaluateDriver(raise->driver, true, 13.0 / 24.0), 0.5, 1e-6);   // ty 1 halfway
   CHECK_NEAR(sc.evaluateDriver(raise->driver, true, 25.0 / 24.0), 1.0, 1e-6);
   CHECK_NEAR(sc.evaluateDriver(mix->driver, true, 25.0 / 24.0), 1.0, 1e-6);     // 0.5 + 0.5 x 1
   CHECK_NEAR(sc.evaluateDriver(smile->driver, true, 25.0 / 24.0), 0.5, 1e-6);
}

static const Material* materialNamed(const Scene& sc, const std::string& name, size_t* index)
{
   for (size_t i = 0; i < sc.materials.size(); ++i)
      if (sc.materials[i].name == name)
      {
         *index = i;
         return &sc.materials[i];
      }
   return nullptr;
}

static void testPbr(const std::string& dir)
{
   std::printf("pbr.ma\n");
   Scene sc;
   std::string err;
   CHECK(loadFile(dir + "/pbr.ma", sc, &err));
   CHECK(sc.meshes.size() == 3);
   CHECK(sc.materials.size() == 3);
   size_t pi = 0, si = 0, gi = 0;
   const Material* panel = materialNamed(sc, "panelMat", &pi);
   const Material* skin = materialNamed(sc, "Hero_Skin_mtrl", &si);
   const Material* sting = materialNamed(sc, "stingrayMat", &gi);
   CHECK(panel && skin && sting);
   if (!panel || !skin || !sting)
      return;

   // what the shaders wire, as the file names it
   CHECK(panel->shaderType == "aiStandardSurface");
   CHECK(panel->maps[MapBaseColor] == "panel_albedo.png");
   CHECK(panel->maps[MapNormal] == "sourceimages/panel_normal.tga");     // through a bump2d reading normals
   CHECK(panel->maps[MapORM] == "C:/art/panel_orm.png");                 // one file on roughness and metalness
   CHECK(panel->maps[MapRoughness].empty() && panel->maps[MapMetalness].empty());
   CHECK(panel->maps[MapEmissive] == "panel_emissive.png");
   CHECK(skin->maps[MapBaseColor] == "D:\\Work\\Clients\\Hero\\Hero_Skin_mtrl_BaceColor.png");   // MEL's \\ read back
   CHECK(skin->maps[MapNormal].empty());                                 // a height bump is no normal map
   CHECK(skin->maps[MapOpacity] == "D:\\Work\\Clients\\Hero\\Hero_Skin_mtrl_Opacity.png");
   CHECK(sting->maps[MapBaseColor] == "stingray/crate_color.png");
   CHECK(sting->maps[MapNormal] == "stingray/crate_normal.png");
   CHECK(sting->maps[MapAO] == "stingray/crate_ao.png");

   // the model moved to this machine: a folder of empty image files standing in for the textures
   namespace fs = std::filesystem;
   const fs::path root = fs::temp_directory_path() / ("mayaAsciiTest-" + std::to_string(::getpid()));
   fs::remove_all(root);
   auto touch = [&](const std::string& rel) { fs::create_directories((root / rel).parent_path()); std::ofstream(root / rel) << "x"; };
   for (const char* f : { "panel_albedo.png", "sourceimages/panel_normal.png", "textures/panel_orm.png", "panel_emissive.png",
           "textures/Hero/Hero_Skin_mtrl_BaceColor.png", "textures/Hero/Hero_Skin_mtrl_Normal.png",
           "textures/Hero/Hero_Skin_mtrl_OcclusionRoughnessMetallic.png", "textures/Hero/Hero_Skin_mtrl_Emissive.png",
           "textures/Hero/Hero_Skin_mtrl_Opacity.png", "Hero_Skin_mtrl_Normal.png", "textures/Hero/notes.txt",
           "stingray/crate_color.png", "stingray/crate_normal.png", "stingray/crate_ao.png", "stingray/crate_roughness.png" })
      touch(f);
   const std::vector<TextureSet> found = findTextures(sc, root.string());
   CHECK(found.size() == 3);
   if (found.size() == 3)
   {
      auto at = [&](const std::string& rel) { return (root / rel).string(); };
      const TextureSet& p = found[pi];
      CHECK(p.maps[MapBaseColor] == at("panel_albedo.png"));
      CHECK(p.maps[MapNormal] == at("sourceimages/panel_normal.png"));   // the .tga saved as a .png
      CHECK(p.maps[MapORM] == at("textures/panel_orm.png"));             // another machine's path, by file name
      CHECK(p.maps[MapEmissive] == at("panel_emissive.png"));
      const TextureSet& h = found[si];
      CHECK(h.maps[MapBaseColor] == at("textures/Hero/Hero_Skin_mtrl_BaceColor.png"));
      CHECK(h.maps[MapNormal] == at("textures/Hero/Hero_Skin_mtrl_Normal.png"));   // beside the base colour first
      CHECK(h.maps[MapORM] == at("textures/Hero/Hero_Skin_mtrl_OcclusionRoughnessMetallic.png"));
      CHECK(h.maps[MapEmissive] == at("textures/Hero/Hero_Skin_mtrl_Emissive.png"));
      CHECK(h.maps[MapOpacity] == at("textures/Hero/Hero_Skin_mtrl_Opacity.png"));
      CHECK(h.maps[MapRoughness].empty() && h.maps[MapAO].empty());     // the packed map covers them
      const TextureSet& g = found[gi];
      CHECK(g.maps[MapBaseColor] == at("stingray/crate_color.png"));
      CHECK(g.maps[MapNormal] == at("stingray/crate_normal.png"));
      CHECK(g.maps[MapAO] == at("stingray/crate_ao.png"));
      CHECK(g.maps[MapRoughness] == at("stingray/crate_roughness.png")); // found beside the colour
      CHECK(g.maps[MapORM].empty() && g.maps[MapMetalness].empty());
   }
   fs::remove_all(root);
}

static void testRejects()
{
   std::printf("rejects\n");
   Scene sc;
   std::string err;
   CHECK(!parse("not a maya file", sc, &err));
   CHECK(!err.empty());
   err.clear();
   CHECK(!parse("//Maya ASCII 2020 scene\ncreateNode transform -n \"empty\";\n", sc, &err));
   CHECK(err == "no visible polygon mesh in the file");
   CHECK(!loadFile("/nonexistent/x.ma", sc, &err));
}

int main(int argc, char** argv)
{
   const std::string dir = argc > 1 ? argv[1] : ".";
   testCube(dir);
   testSkinned(dir);
   testPbr(dir);
   testRig(dir);
   testFace(dir);
   testRejects();
   std::printf(sFailures ? "%d check(s) failed\n" : "all checks passed\n", sFailures);
   return sFailures ? 1 : 0;
}
