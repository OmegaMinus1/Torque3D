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

// The Maya ASCII reader: standard C++ only (no Torque headers), so the engine's memory manager macros never
// reach the standard containers used here. See mayaAscii.h for what is read and what isn't.

#include "ts/maya/mayaAscii.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace MayaAscii
{

//-----------------------------------------------------------------------------
// Matrices

Mat4 Mat4::identity()
{
   Mat4 r;
   for (int i = 0; i < 16; ++i)
      r.m[i] = (i % 5 == 0) ? 1.0 : 0.0;
   return r;
}

Mat4 Mat4::operator*(const Mat4& b) const
{
   Mat4 r;
   for (int c = 0; c < 4; ++c)
      for (int row = 0; row < 4; ++row)
      {
         double s = 0.0;
         for (int k = 0; k < 4; ++k)
            s += m[k * 4 + row] * b.m[c * 4 + k];
         r.m[c * 4 + row] = s;
      }
   return r;
}

Mat4 Mat4::inverse() const
{
   // cofactors (the layout doesn't matter for an inverse: the same formula serves both)
   const double* a = m;
   double inv[16];
   inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
   inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
   inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
   inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
   inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
   inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
   inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
   inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
   inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
   inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
   inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
   inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
   inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
   inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
   inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
   inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
   const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
   if (std::fabs(det) < 1e-300)
      return identity();
   Mat4 r;
   for (int i = 0; i < 16; ++i)
      r.m[i] = inv[i] / det;
   return r;
}

void Mat4::transformPoint(const double in[3], double out[3]) const
{
   double r[3];
   for (int row = 0; row < 3; ++row)
      r[row] = m[row] * in[0] + m[4 + row] * in[1] + m[8 + row] * in[2] + m[12 + row];
   out[0] = r[0]; out[1] = r[1]; out[2] = r[2];
}

void Mat4::transformVector(const double in[3], double out[3]) const
{
   double r[3];
   for (int row = 0; row < 3; ++row)
      r[row] = m[row] * in[0] + m[4 + row] * in[1] + m[8 + row] * in[2];
   out[0] = r[0]; out[1] = r[1]; out[2] = r[2];
}

namespace
{
   Mat4 rotationAxis(int axis, double radians)
   {
      const double c = std::cos(radians), s = std::sin(radians);
      Mat4 r = Mat4::identity();
      const int i = (axis + 1) % 3, j = (axis + 2) % 3;
      r.m[i * 4 + i] = c; r.m[j * 4 + j] = c;
      r.m[i * 4 + j] = s; r.m[j * 4 + i] = -s;
      return r;
   }

   /// Maya's rotation for an order: for xyz, x turns first (row vectors: Rx Ry Rz), so for columns Rz Ry Rx
   Mat4 rotationEuler(const double r[3], int order)
   {
      static const int axes[6][3] = { { 0, 1, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 0, 2, 1 }, { 1, 0, 2 }, { 2, 1, 0 } };
      const int* o = axes[(order >= 0 && order < 6) ? order : 0];
      Mat4 m = Mat4::identity();
      for (int k = 0; k < 3; ++k)
         m = rotationAxis(o[k], r[o[k]]) * m;
      return m;
   }
}

//-----------------------------------------------------------------------------
// Curves

double Curve::evaluate(double t) const
{
   const size_t n = time.size();
   if (n == 0)
      return 0.0;
   if (n == 1 || t <= time[0])
      return value[0];
   if (t >= time[n - 1])
      return value[n - 1];
   const size_t k = size_t(std::upper_bound(time.begin(), time.end(), t) - time.begin()) - 1;
   const double t0 = time[k], t1 = time[k + 1], v0 = value[k], v1 = value[k + 1];
   const double dt = t1 - t0;
   if (dt <= 0.0)
      return v1;
   if (outType[k] == TangentStep)
      return v0;
   if (outType[k] == TangentStepNext)
      return v1;
   const double s = (t - t0) / dt;
   if (outType[k] == TangentLinear && inType[k + 1] == TangentLinear)
      return v0 + (v1 - v0) * s;
   // cubic Hermite between the two keys, the tangents as slopes per second
   const double s2 = s * s, s3 = s2 * s;
   const double h00 = 2 * s3 - 3 * s2 + 1, h10 = s3 - 2 * s2 + s, h01 = -2 * s3 + 3 * s2, h11 = s3 - s2;
   return h00 * v0 + h10 * outSlope[k] * dt + h01 * v1 + h11 * inSlope[k + 1] * dt;
}

//-----------------------------------------------------------------------------
// Scene

Mat4 Scene::localMatrix(int index, bool useCurves, double t) const
{
   const Transform& x = transforms[size_t(index)];
   if (x.fromBindPose && !(useCurves && transformAnimated(index)))
      return x.bindLocal;
   double c[NumChannels];
   for (int i = 0; i < NumChannels; ++i)
      c[i] = (useCurves && x.curve[i] >= 0) ? curves[size_t(x.curve[i])].evaluate(t) : x.channel[i];

   // Maya's order for column vectors, pivots left out: T x JO x R x RA x S
   Mat4 s = Mat4::identity();
   s.m[0] = c[SX]; s.m[5] = c[SY]; s.m[10] = c[SZ];
   const double r[3] = { c[RX], c[RY], c[RZ] };
   Mat4 m = rotationEuler(r, x.rotateOrder) * (rotationEuler(x.rotateAxis, 0) * s);
   if (x.joint)
      m = rotationEuler(x.jointOrient, 0) * m;
   m.m[12] = c[TX]; m.m[13] = c[TY]; m.m[14] = c[TZ];
   return m;
}

double Scene::evaluateDriver(int index, bool useCurves, double t) const
{
   if (index < 0 || size_t(index) >= drivers.size())
      return 0.0;
   const Driver& d = drivers[size_t(index)];
   switch (d.kind)
   {
   case Driver::Input:
   {
      const DriverInput& in = driverInputs[size_t(d.input)];
      return (useCurves && in.curve >= 0) ? curves[size_t(in.curve)].evaluate(t) : in.value;
   }
   case Driver::Keyed:
      return d.args.empty() ? 0.0 : curves[size_t(d.curve)].evaluate(evaluateDriver(d.args[0], useCurves, t));
   case Driver::Sum:
   {
      double sum = 0.0;
      for (size_t i = 0; i < d.args.size(); ++i)
         sum += (i < d.weights.size() ? d.weights[i] : 1.0) * evaluateDriver(d.args[i], useCurves, t);
      return sum;
   }
   case Driver::Scale:
      return d.args.empty() ? 0.0 : d.value * evaluateDriver(d.args[0], useCurves, t);
   default:
      return d.value;
   }
}

bool Scene::driverAnimated(int index) const
{
   if (index < 0 || size_t(index) >= drivers.size())
      return false;
   const Driver& d = drivers[size_t(index)];
   if (d.kind == Driver::Input)
      return driverInputs[size_t(d.input)].curve >= 0;
   for (int a : d.args)
      if (driverAnimated(a))
         return true;
   return false;
}

Mat4 Scene::worldMatrix(int index, bool useCurves, double t) const
{
   Mat4 m = localMatrix(index, useCurves, t);
   for (int p = transforms[size_t(index)].parent, guard = 0; p >= 0 && guard < 4096; p = transforms[size_t(p)].parent, ++guard)
      m = localMatrix(p, useCurves, t) * m;
   return m;
}

bool Scene::transformAnimated(int index) const
{
   for (int i = 0; i < NumChannels; ++i)
      if (transforms[size_t(index)].curve[i] >= 0)
         return true;
   return false;
}

int Scene::find(const std::string& name) const
{
   for (size_t i = 0; i < transforms.size(); ++i)
      if (transforms[i].name == name)
         return int(i);
   return -1;
}

//-----------------------------------------------------------------------------
// The file: statements of words, and the nodes they make

namespace
{
   using std::string;
   using std::string_view;

   /// Statements end at ';' outside a string; a "string" is one word with its quotes taken off (escapes kept)
   struct Lexer
   {
      string_view s;
      size_t i = 0;
      explicit Lexer(string_view text) : s(text) {}

      bool next(std::vector<string_view>& words)
      {
         words.clear();
         while (i < s.size())
         {
            const char c = s[i];
            if (c == ';') { ++i; if (!words.empty()) return true; continue; }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { ++i; continue; }
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
            {
               while (i < s.size() && s[i] != '\n')
                  ++i;
               continue;
            }
            if (c == '"')
            {
               const size_t b = ++i;
               while (i < s.size() && s[i] != '"')
                  i += (s[i] == '\\') ? 2 : 1;
               words.push_back(s.substr(b, std::min(i, s.size()) - b));
               ++i;
               continue;
            }
            const size_t b = i;
            while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r' && s[i] != ';')
               ++i;
            words.push_back(s.substr(b, i - b));
         }
         return !words.empty();
      }
   };

   double num(string_view w)
   {
      double v = 0.0;
      const char* b = w.data();
      if (!w.empty() && *b == '+')
         ++b;
      // strtod on a terminated copy: std::from_chars for doubles needs macOS 26,
      // and the build targets 11. Words are short (a number), so a fixed buffer.
      char buf[64];
      const size_t n = (size_t)(w.data() + w.size() - b);
      if (n == 0 || n >= sizeof(buf))
         return (w == "yes" || w == "true" || w == "on") ? 1.0 : 0.0;
      memcpy(buf, b, n);
      buf[n] = 0;
      char* end = NULL;
      v = std::strtod(buf, &end);
      if (end == buf)
         return (w == "yes" || w == "true" || w == "on") ? 1.0 : 0.0;   // MEL's booleans; anything else is 0
      return v;
   }
   long inum(string_view w) { return long(num(w)); }

   /// "a[3:7]" / "a[5]" / "a": the base and the index range ([-1, -1] without one)
   struct Ref { string_view base; long lo = -1, hi = -1; };
   Ref splitIndex(string_view a)
   {
      Ref r{ a };
      const size_t b = a.find('['), e = a.find(']');
      if (b == string_view::npos || e == string_view::npos || e < b)
         return r;
      r.base = a.substr(0, b);
      const string_view in = a.substr(b + 1, e - b - 1);
      const size_t c = in.find(':');
      r.lo = inum(in.substr(0, c));
      r.hi = (c == string_view::npos) ? r.lo : inum(in.substr(c + 1));
      if (r.hi < r.lo)
         r.hi = r.lo;
      return r;
   }

   /// What the file says about one node (only the node types read keep anything)
   struct RawNode
   {
      string type, parent;
      // transform / joint (angles as written, in the file's angular unit; translation in its linear unit)
      double t[3] = { 0, 0, 0 }, r[3] = { 0, 0, 0 }, s[3] = { 1, 1, 1 }, jo[3] = { 0, 0, 0 }, ra[3] = { 0, 0, 0 };
      bool hasBindPose = false;
      Mat4 bindPose = Mat4::identity();     ///< joint: .bps, its world matrix when bound
      int ro = 0;
      bool hidden = false, intermediate = false;
      // mesh
      std::vector<float> vt, pt, uv, n;     ///< positions, tweaks, map1 UVs, face-corner normals
      std::vector<int> ed;                  ///< edges: v0, v1 pairs
      std::vector<char> soft;               ///< per edge: 1 smooth, 0 hard
      struct Face { std::vector<int> edges, uvs; };
      std::vector<Face> faces;
      // skinCluster
      std::map<long, std::vector<std::pair<int, float>>> weights;   ///< vertex -> (influence, weight)
      std::map<long, Mat4> pm;
      Mat4 gm = Mat4::identity();
      // blendShape
      struct Target { std::vector<int> verts; std::vector<float> offsets; };
      std::map<long, Target> targets;
      std::map<long, string> alias;
      std::map<long, float> w;
      // groupParts
      std::vector<std::pair<long, long>> faceRanges;
      // shaders and file textures
      float color[3] = { 0.5f, 0.5f, 0.5f };
      bool hasColor = false;
      string fileName;
      int bumpInterp = 0;                   ///< bump2d: 0 bump, 1 tangent space normals, 2 object space normals
      // attributes a node adds (addAttr) and others not read by name: name as written -> value; short <-> long
      std::map<string, double> custom;
      std::map<string, string> otherName;
      // unitConversion
      double cf = 1.0;
      // animCurve
      std::map<long, std::pair<double, double>> keys;   ///< key -> (time in frames, value as written)
      std::map<long, int> kit, kot;
      std::map<long, double> kix, kiy, kox, koy;
      int tan = 0;
      // script
      string script;
   };

   struct RawScene
   {
      std::unordered_map<string, RawNode> nodes;
      std::vector<string> order;                          ///< creation order
      std::unordered_map<string, string> src;             ///< "node.attr" (destination) -> "node.attr" (source)
      std::multimap<string, string> dst;                  ///< "node.attr" (source) -> its destinations
      double linearToCm = 1.0, angleToRadians = 3.14159265358979323846 / 180.0, fps = 24.0;

      static string leaf(string_view name)
      {
         const size_t b = name.rfind('|');
         string r(b == string_view::npos ? name : name.substr(b + 1));
         if (!r.empty() && r[0] == ':')
            r.erase(0, 1);
         return r;
      }
      RawNode* find(const string& name)
      {
         auto it = nodes.find(name);
         return it == nodes.end() ? nullptr : &it->second;
      }
      /// "node.attr" -> (node, attr)
      static std::pair<string, string> plug(string_view p)
      {
         // the node part may hold a DAG path with dots only after its last '|'
         const size_t bar = p.rfind('|');
         const size_t d = p.find('.', bar == string_view::npos ? 0 : bar);
         if (d == string_view::npos)
            return { leaf(p), "" };
         return { leaf(p.substr(0, d)), string(p.substr(d + 1)) };
      }
      string source(const string& node, const string& attr) const
      {
         auto it = src.find(node + "." + attr);
         return it == src.end() ? string() : it->second;
      }
   };

   bool isCurve(const string& t) { return t == "animCurveTL" || t == "animCurveTA" || t == "animCurveTU"; }
   /// a set driven key curve: animCurve<input><output>, driven by a linear, angular or unitless value
   bool isDrivenCurve(const string& t)
   {
      return t.size() == 11 && t.compare(0, 9, "animCurve") == 0 && (t[9] == 'U' || t[9] == 'L' || t[9] == 'A') &&
         (t[10] == 'U' || t[10] == 'L' || t[10] == 'A' || t[10] == 'T');
   }
   bool isShader(const string& t)
   {
      return t == "lambert" || t == "phong" || t == "blinn" || t == "phongE" || t == "anisotropic" ||
         t == "aiStandardSurface" || t == "standardSurface" || t == "surfaceShader" || t == "usdPreviewSurface" ||
         t == "StingrayPBS";
   }

   /// the node types read (the setAttrs of all others are skipped)
   bool kept(const string& t)
   {
      static const std::set<string> k = { "transform", "joint", "mesh", "skinCluster", "blendShape", "groupParts",
         "shadingEngine", "file", "script", "bump2d", "aiNormalMap", "blendWeighted", "unitConversion" };
      return k.count(t) > 0 || isCurve(t) || isDrivenCurve(t) || isShader(t);
   }

   /// the colour attribute of a surface shader
   const char* colorAttr(const string& t)
   {
      if (t == "aiStandardSurface" || t == "standardSurface")
         return "base_color";
      if (t == "surfaceShader")
         return "oc";
      if (t == "usdPreviewSurface")
         return "dc";
      if (t == "StingrayPBS")
         return "base_color";
      return "c";
   }

   /// the attributes (long and short names) a shader type takes a slot's texture on
   std::vector<const char*> slotAttrs(const string& t, int slot)
   {
      if (t == "StingrayPBS")
      {
         static const char* const a[MapSlotCount] = { "TEX_color_map", "TEX_normal_map", "TEX_roughness_map",
            "TEX_metallic_map", "TEX_ao_map", nullptr, "TEX_emissive_map", nullptr };
         return a[slot] ? std::vector<const char*>{ a[slot] } : std::vector<const char*>{};
      }
      if (t == "aiStandardSurface" || t == "standardSurface")
      {
         switch (slot)
         {
         case MapBaseColor: return { "base_color", "baseColor", "bc" };
         case MapNormal: return { "normalCamera", "n" };
         case MapRoughness: return { "specular_roughness", "specularRoughness", "sr" };
         case MapMetalness: return { "metalness", "m" };
         case MapEmissive: return { "emission_color", "emissionColor", "ec" };
         case MapOpacity: return { "opacity", "o" };
         default: return {};
         }
      }
      if (t == "usdPreviewSurface")
      {
         switch (slot)
         {
         case MapBaseColor: return { "diffuseColor", "dc" };
         case MapNormal: return { "normal" };
         case MapRoughness: return { "roughness" };
         case MapMetalness: return { "metallic" };
         case MapAO: return { "occlusion" };
         case MapEmissive: return { "emissiveColor" };
         case MapOpacity: return { "opacity" };
         default: return {};
         }
      }
      if (t == "surfaceShader")
      {
         switch (slot)
         {
         case MapBaseColor: return { "outColor", "oc" };
         case MapOpacity: return { "outTransparency", "ot" };
         default: return {};
         }
      }
      // lambert, blinn, phong, phongE, anisotropic
      switch (slot)
      {
      case MapBaseColor: return { "color", "c" };
      case MapNormal: return { "normalCamera", "n" };
      case MapEmissive: return { "incandescence", "ic" };
      case MapOpacity: return { "transparency", "it" };
      default: return {};
      }
   }

   /// a MEL string's text: \\ \" \n \t taken back to what they stand for
   string unescape(string_view w)
   {
      string r;
      r.reserve(w.size());
      for (size_t i = 0; i < w.size(); ++i)
      {
         if (w[i] == '\\' && i + 1 < w.size())
         {
            const char c = w[++i];
            r += c == 'n' ? '\n' : (c == 't' ? '\t' : c);
         }
         else
            r += w[i];
      }
      return r;
   }

   void setAttr(RawNode& n, const std::vector<string_view>& w)
   {
      // setAttr [-k on] [-s N] [-l on] [-ch N] [-av] [-ca] ".attr" [-type "t"] values...
      string_view attr, type;
      std::vector<string_view> vals;
      for (size_t i = 1; i < w.size(); ++i)
      {
         const string_view x = w[i];
         if (x == "-type") { if (i + 1 < w.size()) type = w[++i]; continue; }
         if (attr.empty() && x.size() > 1 && x[0] == '-' && !(x[1] >= '0' && x[1] <= '9') && x[1] != '.')
         {
            if (x != "-av" && x != "-ca" && x != "-c")    // the flags that take no value
               ++i;
            continue;
         }
         if (attr.empty() && !x.empty() && x[0] == '.') { attr = x.substr(1); continue; }
         if (!attr.empty())
            vals.push_back(x);
      }
      if (attr.empty())
         return;
      auto three = [&](double* d) { if (vals.size() >= 3) for (size_t k = 0; k < 3; ++k) d[k] = num(vals[k]); };
      auto one = [&](double& d) { if (!vals.empty()) d = num(vals[0]); };
      const string& t = n.type;

      if (attr == "v" && !vals.empty()) { n.hidden = num(vals[0]) == 0.0; return; }
      if (attr == "io" && !vals.empty()) { n.intermediate = num(vals[0]) != 0.0; return; }

      if (t == "transform" || t == "joint")
      {
         if (attr == "t") three(n.t); else if (attr == "r") three(n.r); else if (attr == "s") three(n.s);
         else if (attr == "jo") three(n.jo); else if (attr == "ra") three(n.ra);
         else if (attr == "ro") { if (!vals.empty()) n.ro = int(num(vals[0])); }
         else if (attr == "tx") one(n.t[0]); else if (attr == "ty") one(n.t[1]); else if (attr == "tz") one(n.t[2]);
         else if (attr == "rx") one(n.r[0]); else if (attr == "ry") one(n.r[1]); else if (attr == "rz") one(n.r[2]);
         else if (attr == "sx") one(n.s[0]); else if (attr == "sy") one(n.s[1]); else if (attr == "sz") one(n.s[2]);
         else if (attr == "jox") one(n.jo[0]); else if (attr == "joy") one(n.jo[1]); else if (attr == "joz") one(n.jo[2]);
         else if ((attr == "bps" || attr == "bindPose") && type == "matrix" && vals.size() >= 16)
         {
            for (size_t k = 0; k < 16; ++k)
               n.bindPose.m[k] = num(vals[k]);
            n.hasBindPose = true;
         }
         else if (vals.size() == 1 && type.empty() && attr.find_first_of(".[") == string_view::npos)
            n.custom[string(attr)] = num(vals[0]);       // a control's own attribute (a face slider ...)
         return;
      }

      if (t == "mesh")
      {
         // map1's UVs ("uvst[0].uvsp[a:b]"): the range is the one after uvsp, not uvst's [0]
         const bool uvs = attr.rfind("uvst[0].uvsp[", 0) == 0;
         Ref r = splitIndex(uvs ? attr.substr(8) : attr);
         if (uvs)
            r.base = "uvst[0].uvsp";
         auto store = [&](std::vector<float>& into, size_t per)
         {
            if (r.lo < 0)
               return;
            const size_t need = size_t(r.hi + 1) * per;
            if (into.size() < need)
               into.resize(need, 0.0f);
            for (size_t k = 0; k < vals.size() && size_t(r.lo) * per + k < need; ++k)
               into[size_t(r.lo) * per + k] = float(num(vals[k]));
         };
         if (r.base == "vt") store(n.vt, 3);
         else if (r.base == "pt") store(n.pt, 3);
         else if (r.base == "uvst[0].uvsp") store(n.uv, 2);
         else if (r.base == "n") store(n.n, 3);
         else if (r.base == "ed" && r.lo >= 0)
         {
            const size_t count = size_t(r.hi + 1);
            if (n.ed.size() < count * 2) n.ed.resize(count * 2, 0);
            if (n.soft.size() < count) n.soft.resize(count, 1);
            for (size_t k = 0; k + 2 < vals.size() + 0 && size_t(r.lo) + k / 3 < count; k += 3)
            {
               const size_t e = size_t(r.lo) + k / 3;
               n.ed[e * 2] = int(num(vals[k]));
               n.ed[e * 2 + 1] = int(num(vals[k + 1]));
               n.soft[e] = num(vals[k + 2]) != 0.0;
            }
         }
         else if (r.base == "fc" && r.lo >= 0 && (type.empty() || type == "polyFaces"))
         {
            // f N e... [h N e...] [mu SET N uv...] [mc SET N c...] [fc N c...], the faces lo..hi in order
            long face = r.lo;
            for (size_t k = 0; k < vals.size();)
            {
               const string_view key = vals[k];
               if (key == "f" && k + 1 < vals.size())
               {
                  const int cnt = int(num(vals[k + 1]));
                  if (n.faces.size() <= size_t(face))
                     n.faces.resize(size_t(face) + 1);
                  auto& f = n.faces[size_t(face)];
                  f.edges.clear();
                  for (int e = 0; e < cnt && k + 2 + size_t(e) < vals.size(); ++e)
                     f.edges.push_back(int(num(vals[k + 2 + size_t(e)])));
                  k += 2 + size_t(std::max(cnt, 0));
                  ++face;
               }
               else if (key == "mu" || key == "mf" || key == "h" || key == "mh" || key == "fc" || key == "mc")
               {
                  // mu SET N uv... (UV set 0 only); h N e... (a hole: left out); colours skipped
                  const bool uvKey = key == "mu";
                  const size_t at = k + ((uvKey || key == "mc") ? 2 : 1);
                  if (at >= vals.size())
                     break;
                  const int cnt = int(num(vals[at]));
                  if (uvKey && num(vals[k + 1]) == 0.0 && face > 0 && size_t(face - 1) < n.faces.size())
                  {
                     auto& f = n.faces[size_t(face - 1)];
                     f.uvs.clear();
                     for (int e = 0; e < cnt && at + 1 + size_t(e) < vals.size(); ++e)
                        f.uvs.push_back(int(num(vals[at + 1 + size_t(e)])));
                  }
                  k = at + 1 + size_t(std::max(cnt, 0));
               }
               else
                  ++k;
            }
         }
         return;
      }

      if (t == "skinCluster")
      {
         // .wl[a:b].w sparse: per vertex "count (influence weight)*"; or .wl[v].w[i:j] values
         const Ref r = splitIndex(attr);
         const string_view rest = r.lo >= 0 ? attr.substr(attr.find(']') + 1) : string_view();
         if (r.base == "wl" && rest == ".w" && type.empty())
         {
            size_t k = 0;
            for (long v = r.lo; v <= r.hi && k < vals.size(); ++v)
            {
               const int cnt = int(num(vals[k++]));
               auto& list = n.weights[v];
               list.clear();
               for (int e = 0; e < cnt && k + 1 < vals.size(); ++e, k += 2)
                  list.push_back({ int(num(vals[k])), float(num(vals[k + 1])) });
            }
         }
         else if (r.base == "wl" && rest.size() > 3 && rest.substr(0, 3) == ".w[")
         {
            const Ref ir = splitIndex(rest.substr(1));
            auto& list = n.weights[r.lo];
            for (long i2 = ir.lo; i2 <= ir.hi && size_t(i2 - ir.lo) < vals.size(); ++i2)
               list.push_back({ int(i2), float(num(vals[size_t(i2 - ir.lo)])) });
         }
         else if (r.base == "pm" && type == "matrix" && vals.size() >= 16)
         {
            Mat4 m;
            for (size_t k = 0; k < 16; ++k)
               m.m[k] = num(vals[k]);
            n.pm[r.lo] = m;
         }
         else if (attr == "gm" && type == "matrix" && vals.size() >= 16)
         {
            for (size_t k = 0; k < 16; ++k)
               n.gm.m[k] = num(vals[k]);
         }
         return;
      }

      if (t == "blendShape")
      {
         // .it[0].itg[k].iti[6000].ipt pointArray N (x y z w)*; .it[0].itg[k].iti[6000].ict componentList N "vtx[a:b]"...
         if (attr.substr(0, 10) == "it[0].itg[")
         {
            const Ref r = splitIndex(attr.substr(6));
            const size_t close = attr.find(']', 6);
            const string_view tail = close == string_view::npos ? string_view() : attr.substr(close + 1);
            if (tail != ".iti[6000].ipt" && tail != ".iti[6000].ict")
               return;                                 // only the full target (weight 1) is read
            auto& tg = n.targets[r.lo];
            if (tail == ".iti[6000].ipt" && type == "pointArray" && !vals.empty())
            {
               const size_t cnt = size_t(num(vals[0]));
               tg.offsets.clear();
               for (size_t p = 0; p < cnt && 1 + p * 4 + 2 < vals.size(); ++p)
                  for (size_t c = 0; c < 3; ++c)
                     tg.offsets.push_back(float(num(vals[1 + p * 4 + c])));
            }
            else if (tail == ".iti[6000].ict" && type == "componentList")
            {
               tg.verts.clear();
               for (size_t k = 1; k < vals.size(); ++k)
               {
                  if (vals[k].substr(0, 4) != "vtx[")
                     continue;
                  const Ref v = splitIndex(vals[k]);
                  for (long x = v.lo; x <= v.hi; ++x)
                     tg.verts.push_back(int(x));
               }
            }
         }
         else if (type == "attributeAlias" || attr == "aal")
         {
            // {"name","weight[k]",...}: the quoted words in order, however the line breaks fall
            std::vector<string> q;
            for (auto v : vals)
            {
               const string x(v);
               for (size_t a2 = x.find('"'); a2 != string::npos; a2 = x.find('"', a2))
               {
                  const size_t b2 = x.find('"', a2 + 1);
                  if (b2 == string::npos)
                     break;
                  q.push_back(x.substr(a2 + 1, b2 - a2 - 1));
                  a2 = b2 + 1;
               }
            }
            // the backslashes MEL writes before the inner quotes stay on the names
            for (auto& s : q)
               while (!s.empty() && s.back() == '\\')
                  s.pop_back();
            for (size_t k = 0; k + 1 < q.size(); k += 2)
               if (q[k + 1].rfind("weight[", 0) == 0)
                  n.alias[std::strtol(q[k + 1].c_str() + 7, nullptr, 10)] = q[k];
         }
         else
         {
            const Ref r = splitIndex(attr);
            if (r.base == "w")
               for (long x = r.lo; x <= r.hi && size_t(x - r.lo) < vals.size(); ++x)
                  n.w[x] = float(num(vals[size_t(x - r.lo)]));
         }
         return;
      }

      if (t == "groupParts" && attr == "ic" && type == "componentList")
      {
         for (size_t k = 1; k < vals.size(); ++k)
         {
            if (vals[k].substr(0, 2) != "f[")
               continue;
            const Ref f = splitIndex(vals[k]);
            n.faceRanges.push_back({ f.lo, f.hi });
         }
         return;
      }

      if (isShader(t))
      {
         if (attr == colorAttr(t) && vals.size() >= 3)
         {
            for (size_t k = 0; k < 3; ++k)
               n.color[k] = float(num(vals[k]));
            n.hasColor = true;
         }
         return;
      }

      if (t == "file" && attr == "ftn" && !vals.empty()) { n.fileName = unescape(vals[0]); return; }
      if (t == "bump2d" && attr == "bi" && !vals.empty()) { n.bumpInterp = int(num(vals[0])); return; }
      if (t == "script" && attr == "b" && !vals.empty()) { n.script = string(vals[0]); return; }

      if (t == "unitConversion" && attr == "cf" && !vals.empty()) { n.cf = num(vals[0]); return; }
      if (t == "blendWeighted")
      {
         const Ref r = splitIndex(attr);
         if (r.base == "w" && r.lo >= 0)
            for (long k = r.lo; k <= r.hi && size_t(k - r.lo) < vals.size(); ++k)
               n.w[k] = float(num(vals[size_t(k - r.lo)]));
         return;
      }

      if (isCurve(t) || isDrivenCurve(t))
      {
         const Ref r = splitIndex(attr);
         if (attr == "tan") { if (!vals.empty()) n.tan = int(num(vals[0])); return; }
         if (r.lo < 0)
            return;
         if (r.base == "ktv")
         {
            for (long k = r.lo; k <= r.hi && size_t(k - r.lo) * 2 + 1 < vals.size(); ++k)
               n.keys[k] = { num(vals[size_t(k - r.lo) * 2]), num(vals[size_t(k - r.lo) * 2 + 1]) };
            return;
         }
         auto ints = [&](std::map<long, int>& into)
         {
            for (long k = r.lo; k <= r.hi && size_t(k - r.lo) < vals.size(); ++k)
               into[k] = int(num(vals[size_t(k - r.lo)]));
         };
         auto reals = [&](std::map<long, double>& into)
         {
            for (long k = r.lo; k <= r.hi && size_t(k - r.lo) < vals.size(); ++k)
               into[k] = num(vals[size_t(k - r.lo)]);
         };
         if (r.base == "kit") ints(n.kit);
         else if (r.base == "kot") ints(n.kot);
         else if (r.base == "kix") reals(n.kix);
         else if (r.base == "kiy") reals(n.kiy);
         else if (r.base == "kox") reals(n.kox);
         else if (r.base == "koy") reals(n.koy);
      }
   }

   double linearUnitToCm(string_view u)
   {
      if (u == "mm" || u == "millimeter") return 0.1;
      if (u == "m" || u == "meter") return 100.0;
      if (u == "km" || u == "kilometer") return 100000.0;
      if (u == "in" || u == "inch") return 2.54;
      if (u == "ft" || u == "foot") return 30.48;
      if (u == "yd" || u == "yard") return 91.44;
      if (u == "mi" || u == "mile") return 160934.4;
      return 1.0;                                     // cm, centimeter
   }

   double timeUnitFps(string_view u, double fallback)
   {
      static const std::pair<const char*, double> named[] = { { "game", 15 }, { "film", 24 }, { "pal", 25 },
         { "ntsc", 30 }, { "show", 48 }, { "palf", 50 }, { "ntscf", 60 }, { "sec", 1 }, { "millisec", 1000 },
         { "min", 1.0 / 60.0 }, { "hour", 1.0 / 3600.0 } };
      for (const auto& p : named)
         if (u == p.first)
            return p.second;
      if (u.size() > 3 && u.substr(u.size() - 3) == "fps")
      {
         const double v = num(u.substr(0, u.size() - 3));
         if (v > 0.0)
            return v;
      }
      return fallback;
   }

   void parseStatements(string_view text, RawScene& sc)
   {
      Lexer lx(text);
      std::vector<string_view> w;
      RawNode* cur = nullptr;
      while (lx.next(w))
      {
         const string_view cmd = w[0];
         if (cmd == "createNode" && w.size() >= 2)
         {
            const string type(w[1]);
            string name, parent;
            for (size_t i = 2; i + 1 < w.size(); ++i)
            {
               if (w[i] == "-n" || w[i] == "-name") name = RawScene::leaf(w[++i]);
               else if (w[i] == "-p" || w[i] == "-parent") parent = RawScene::leaf(w[++i]);
            }
            if (name.empty() || !kept(type)) { cur = nullptr; continue; }
            if (!sc.nodes.count(name))
               sc.order.push_back(name);
            RawNode& n = sc.nodes[name];
            n = RawNode{};
            n.type = type;
            n.parent = parent;
            cur = &n;
         }
         else if (cmd == "setAttr")
         {
            if (cur)
               setAttr(*cur, w);
         }
         else if (cmd == "addAttr" && cur)
         {
            // addAttr -ci true -k true -sn "blink" -ln "blink" -min 0 -max 1 -dv 0 -at "double"
            string ln, sn;
            double dv = 0.0;
            bool numeric = true;
            for (size_t i = 1; i + 1 < w.size(); ++i)
            {
               if (w[i] == "-ln" || w[i] == "-longName") ln = string(w[++i]);
               else if (w[i] == "-sn" || w[i] == "-shortName") sn = string(w[++i]);
               else if (w[i] == "-dv" || w[i] == "-defaultValue") dv = num(w[++i]);
               else if (w[i] == "-dt" || w[i] == "-dataType") { numeric = false; ++i; }
            }
            if (ln.empty()) ln = sn;
            if (sn.empty()) sn = ln;
            if (numeric && !ln.empty())
            {
               if (!cur->custom.count(ln) && !cur->custom.count(sn))
                  cur->custom[ln] = dv;
               cur->otherName[ln] = sn;
               cur->otherName[sn] = ln;
            }
         }
         else if (cmd == "select")
         {
            cur = nullptr;
            for (size_t i = 1; i < w.size(); ++i)
               if (!w[i].empty() && w[i][0] != '-') { cur = sc.find(RawScene::leaf(w[i])); break; }
         }
         else if (cmd == "connectAttr" && w.size() >= 3)
         {
            std::vector<string_view> p;
            for (size_t i = 1; i < w.size(); ++i)
               if (!w[i].empty() && w[i][0] != '-') p.push_back(w[i]);
            if (p.size() < 2)
               continue;
            const auto a = RawScene::plug(p[0]), b = RawScene::plug(p[1]);
            const string s = a.first + "." + a.second, d = b.first + "." + b.second;
            sc.src[d] = s;
            sc.dst.insert({ s, d });
         }
         else if (cmd == "parent" && w.size() >= 3)
         {
            // parent [-s] [-nc] [-r] [-a] "child" "parent"
            std::vector<string_view> p;
            for (size_t i = 1; i < w.size(); ++i)
               if (!w[i].empty() && w[i][0] != '-') p.push_back(w[i]);
            if (p.size() >= 2)
               if (RawNode* c = sc.find(RawScene::leaf(p[0])))
                  c->parent = RawScene::leaf(p[1]);
         }
         else if (cmd == "currentUnit")
         {
            for (size_t i = 1; i + 1 < w.size(); ++i)
            {
               if (w[i] == "-l" || w[i] == "-linear") sc.linearToCm = linearUnitToCm(w[++i]);
               else if (w[i] == "-a" || w[i] == "-angle")
               {
                  const string_view a = w[++i];
                  sc.angleToRadians = (a == "rad" || a == "radian") ? 1.0 : 3.14159265358979323846 / 180.0;
               }
               else if (w[i] == "-t" || w[i] == "-time") sc.fps = timeUnitFps(w[++i], sc.fps);
            }
         }
      }
   }

   /// the playback range the scene keeps in its configuration script ("playbackOptions -min 1 -max 24 ..."), frames
   bool playbackRange(const RawScene& sc, double& lo, double& hi)
   {
      for (const auto& [name, n] : sc.nodes)
      {
         if (n.type != "script")
            continue;
         const size_t at = n.script.find("playbackOptions");
         if (at == string::npos)
            continue;
         Lexer lx(string_view(n.script).substr(at));
         std::vector<string_view> w;
         if (!lx.next(w))
            continue;
         bool haveLo = false, haveHi = false;
         for (size_t i = 1; i + 1 < w.size(); ++i)
         {
            if (w[i] == "-min" || w[i] == "-minTime") { lo = num(w[i + 1]); haveLo = true; }
            else if (w[i] == "-max" || w[i] == "-maxTime") { hi = num(w[i + 1]); haveHi = true; }
         }
         if (haveLo && haveHi && hi > lo)
            return true;
      }
      return false;
   }

   //--------------------------------------------------------------------------
   // Curves: keys in seconds, the tangents as slopes

   /// a curve's keys: a time curve's in seconds and its values in the reader's units, or (asWritten) in the file's
   /// units, as a set driven key's input reads them; a driven key curve's keyed on the driving value as written
   void buildCurve(const RawScene& sc, const string& name, const RawNode& n, Curve& c, bool asWritten = false)
   {
      c.name = name;
      const bool driven = isDrivenCurve(n.type);
      const bool angle = n.type == "animCurveTA", linear = n.type == "animCurveTL";
      const double toValue = (asWritten || driven) ? 1.0 : (angle ? sc.angleToRadians : (linear ? sc.linearToCm : 1.0));
      const double unitBack = asWritten ? 1.0 / (angle ? sc.angleToRadians : (linear ? sc.linearToCm : 1.0)) : 1.0;
      const double keyScale = driven ? 1.0 : 1.0 / sc.fps;
      std::vector<long> ids;
      for (const auto& [k, tv] : n.keys)
         ids.push_back(k);
      std::sort(ids.begin(), ids.end(), [&](long a, long b) { return n.keys.at(a).first < n.keys.at(b).first; });
      const int fallback = n.tan > 0 ? n.tan : TangentAuto;
      for (long k : ids)
      {
         c.time.push_back(n.keys.at(k).first * keyScale);
         c.value.push_back(n.keys.at(k).second * toValue);
         auto it = n.kit.find(k), ot = n.kot.find(k);
         c.inType.push_back(it != n.kit.end() ? it->second : fallback);
         c.outType.push_back(ot != n.kot.end() ? ot->second : fallback);
      }
      const size_t cnt = c.time.size();
      c.inSlope.assign(cnt, 0.0);
      c.outSlope.assign(cnt, 0.0);
      auto slopeTo = [&](size_t a, size_t b)
      {
         const double dt = c.time[b] - c.time[a];
         return dt > 0.0 ? (c.value[b] - c.value[a]) / dt : 0.0;
      };
      for (size_t i = 0; i < cnt; ++i)
      {
         const bool first = i == 0, last = i + 1 == cnt;
         const double left = first ? 0.0 : slopeTo(i - 1, i), right = last ? 0.0 : slopeTo(i, i + 1);
         for (int side = 0; side < 2; ++side)
         {
            const int type = side == 0 ? c.inType[i] : c.outType[i];
            double slope = 0.0;
            switch (type)
            {
            case TangentLinear:
               slope = side == 0 ? (first ? right : left) : (last ? left : right);
               break;
            case TangentFlat: case TangentStep: case TangentStepNext:
               slope = 0.0;
               break;
            default:
            {
               // spline: the neighbours' slope; at an end, toward the one neighbour
               if (first && last) slope = 0.0;
               else if (first) slope = right;
               else if (last) slope = left;
               else
               {
                  const double dt = c.time[i + 1] - c.time[i - 1];
                  slope = dt > 0.0 ? (c.value[i + 1] - c.value[i - 1]) / dt : 0.0;
               }
               const bool limited = type == TangentClamped || type == TangentAuto || type == TangentPlateau;
               if (limited)
               {
                  // flat at a peak, a dip or a held value; flat at the ends for auto and plateau; no overshoot
                  if ((type != TangentClamped && (first || last)) || (!first && !last && left * right <= 0.0))
                     slope = 0.0;
                  else
                  {
                     const double cap = 3.0 * std::min(first ? std::fabs(right) : std::fabs(left),
                                                       last ? std::fabs(left) : std::fabs(right));
                     slope = std::max(-cap, std::min(cap, slope));
                  }
               }
               break;
            }
            }
            // a fixed tangent the file spells out: its direction (x in seconds, y in the curve's internal unit)
            if (type == TangentFixed)
            {
               const auto& xs = side == 0 ? n.kix : n.kox;
               const auto& ys = side == 0 ? n.kiy : n.koy;
               const long id = ids[i];
               auto xi = xs.find(id), yi = ys.find(id);
               if (xi != xs.end() && yi != ys.end() && std::fabs(xi->second) > 1e-12)
                  slope = yi->second / xi->second * unitBack;
            }
            (side == 0 ? c.inSlope[i] : c.outSlope[i]) = slope;
         }
      }
   }

   //--------------------------------------------------------------------------
   // Meshes

   struct Chain { string base; std::vector<string> skins, blends; };

   /// the deformer chain behind a mesh: from its inMesh back to the shape it starts from
   Chain chainOf(const RawScene& sc, const string& mesh)
   {
      Chain c;
      string at = sc.source(mesh, "i");
      for (int guard = 0; !at.empty() && guard < 64; ++guard)
      {
         const auto pr = RawScene::plug(at);
         const string& node = pr.first;
         auto it = sc.nodes.find(node);
         if (it == sc.nodes.end())
         {
            // a node not kept (tweak, polySmoothFace ...): look through its usual inputs
            string next = sc.source(node, "ip[0].ig");
            if (next.empty()) next = sc.source(node, "input[0].inputGeometry");
            if (next.empty()) next = sc.source(node, "ig");
            if (next.empty()) next = sc.source(node, "ip");
            at = next;
            continue;
         }
         const RawNode& n = it->second;
         if (n.type == "mesh") { c.base = node; break; }
         if (n.type == "skinCluster") c.skins.push_back(node);
         if (n.type == "blendShape") c.blends.push_back(node);
         at = n.type == "groupParts" ? sc.source(node, "ig") : sc.source(node, "ip[0].ig");
      }
      return c;
   }

   struct Builder
   {
      RawScene& sc;
      Scene& out;
      std::unordered_map<string, int> transformOf;       ///< raw name -> out.transforms
      std::unordered_map<string, int> curveOf;           ///< raw name -> out.curves
      std::unordered_map<string, int> materialOf;        ///< shading group -> out.materials
      std::unordered_map<string, int> driverOf;          ///< source plug -> out.drivers
      std::unordered_map<string, int> drivenCurveOf;     ///< driven key curve -> out.curves
      std::unordered_map<string, std::vector<std::pair<long, string>>> blendInputs;   ///< blendWeighted -> (k, i[k]'s source)

      Builder(RawScene& s, Scene& o) : sc(s), out(o) {}

      int addDriver(Driver d)
      {
         out.drivers.push_back(std::move(d));
         return int(out.drivers.size()) - 1;
      }

      /// a channel's names, short and long, or a node's own attribute and its other name
      static std::vector<string> namesOf(const RawNode& n, const string& attr)
      {
         static const char* const pairs[][2] = { { "tx", "translateX" }, { "ty", "translateY" }, { "tz", "translateZ" },
            { "rx", "rotateX" }, { "ry", "rotateY" }, { "rz", "rotateZ" }, { "sx", "scaleX" }, { "sy", "scaleY" },
            { "sz", "scaleZ" } };
         for (const auto& p : pairs)
            if (attr == p[0] || attr == p[1])
               return { p[0], p[1] };
         auto it = n.otherName.find(attr);
         if (it != n.otherName.end() && it->second != attr)
            return { attr, it->second };
         return { attr };
      }

      /// the value a plug carries, as an expression: what drives a blend shape weight in a face rig. Nodes
      /// the reader doesn't evaluate end it (-1), and so does a loop.
      int driverFor(const string& plugText, int depth = 0)
      {
         if (plugText.empty() || depth > 24)
            return -1;
         auto known = driverOf.find(plugText);
         if (known != driverOf.end())
            return known->second;
         driverOf[plugText] = -1;                         // while it is worked out: a loop ends here
         const auto [node, attr] = RawScene::plug(plugText);
         const RawNode* n = sc.find(node);
         int made = -1;
         if (n && isDrivenCurve(n->type))
         {
            string in = sc.source(node, "i");
            if (in.empty()) in = sc.source(node, "input");
            const int arg = driverFor(in, depth + 1);
            if (arg >= 0 && !n->keys.empty())
            {
               auto c = drivenCurveOf.find(node);
               if (c == drivenCurveOf.end())
               {
                  Curve curve;
                  buildCurve(sc, node, *n, curve);
                  out.curves.push_back(std::move(curve));
                  c = drivenCurveOf.emplace(node, int(out.curves.size()) - 1).first;
               }
               Driver d;
               d.kind = Driver::Keyed;
               d.curve = c->second;
               d.args = { arg };
               made = addDriver(d);
            }
         }
         else if (n && n->type == "blendWeighted")
         {
            if (blendInputs.empty())                       // every blendWeighted's inputs, in one pass
               for (const auto& [dst, src] : sc.src)
               {
                  const auto pd = RawScene::plug(dst);
                  const RawNode* b = sc.find(pd.first);
                  if (b && b->type == "blendWeighted" && pd.second.rfind("i[", 0) == 0)
                     blendInputs[pd.first].push_back({ std::strtol(pd.second.c_str() + 2, nullptr, 10), src });
               }
            Driver d;
            d.kind = Driver::Sum;
            auto ins = blendInputs[node];
            std::sort(ins.begin(), ins.end());
            bool whole = true;
            for (const auto& [k, src] : ins)
            {
               const int arg = driverFor(src, depth + 1);
               if (arg < 0) { whole = false; break; }
               d.args.push_back(arg);
               auto wi = n->w.find(k);
               d.weights.push_back(wi != n->w.end() ? wi->second : 1.0);
            }
            if (whole)
               made = addDriver(d);
         }
         else if (n && n->type == "unitConversion")
         {
            string in = sc.source(node, "i");
            if (in.empty()) in = sc.source(node, "input");
            const int arg = driverFor(in, depth + 1);
            if (arg >= 0)
            {
               Driver d;
               d.kind = Driver::Scale;
               d.value = n->cf;
               d.args = { arg };
               made = addDriver(d);
            }
         }
         else if (n && (n->type == "transform" || n->type == "joint"))
         {
            // a control: its channel or its own attribute, as the file sets it, keyed over time if a curve drives it
            DriverInput in;
            in.node = node;
            in.attr = attr;
            const std::vector<string> names = namesOf(*n, attr);
            static const char* const channels[] = { "tx", "ty", "tz", "rx", "ry", "rz", "sx", "sy", "sz" };
            bool found = false;
            for (int ch = 0; ch < 9 && !found; ++ch)
               if (names[0] == channels[ch])
               {
                  in.value = ch < 3 ? n->t[ch] : (ch < 6 ? n->r[ch - 3] : n->s[ch - 6]);
                  found = true;
               }
            for (const string& a : names)
               if (!found && n->custom.count(a)) { in.value = n->custom.at(a); found = true; }
            if (found)
            {
               for (const string& a : names)
               {
                  const string k = sc.source(node, a);
                  const RawNode* kc = k.empty() ? nullptr : sc.find(RawScene::plug(k).first);
                  if (kc && isCurve(kc->type) && !kc->keys.empty())
                  {
                     Curve curve;
                     buildCurve(sc, RawScene::plug(k).first, *kc, curve, true);
                     out.curves.push_back(std::move(curve));
                     in.curve = int(out.curves.size()) - 1;
                     break;
                  }
               }
               out.driverInputs.push_back(in);
               Driver d;
               d.kind = Driver::Input;
               d.input = int(out.driverInputs.size()) - 1;
               made = addDriver(d);
            }
         }
         driverOf[plugText] = made;
         return made;
      }

      bool hidden(string name)
      {
         for (int guard = 0; !name.empty() && guard < 4096; ++guard)
         {
            RawNode* n = sc.find(name);
            if (!n)
               return false;
            if (n->hidden)
               return true;
            name = n->parent;
         }
         return false;
      }

      int curveDriving(const string& node, std::initializer_list<const char*> attrs)
      {
         for (const char* a : attrs)
         {
            const string s = sc.source(node, a);
            if (s.empty())
               continue;
            auto it = curveOf.find(RawScene::plug(s).first);
            if (it != curveOf.end())
               return it->second;
         }
         return -1;
      }

      /// the file texture feeding node.attr: straight from a file node, through a bump2d (normal maps only when it
      /// reads normals) or an aiNormalMap, or through a few hops of utility nodes the reader doesn't keep
      string fileOn(const string& node, const string& attr, bool normal)
      {
         string at = sc.source(node, attr);
         for (int hop = 0; !at.empty() && hop < 6; ++hop)
         {
            const string n = RawScene::plug(at).first;
            const RawNode* r = sc.find(n);
            if (r && r->type == "file")
               return r->fileName;
            if (r && r->type == "bump2d")
            {
               if (normal && r->bumpInterp == 0)
                  return string();                   // a height bump, not a normal map
               at = sc.source(n, "bv");
               if (at.empty()) at = sc.source(n, "bumpValue");
               continue;
            }
            if (r && r->type == "aiNormalMap")
            {
               at = sc.source(n, "input");
               continue;
            }
            if (r)
               return string();                      // another kept node (a shader ...): no file here
            string next;
            for (const char* in : { "i", "input", "input1", "inputValue", "inColor", "ic", "color", "c" })
               if (next.empty())
                  next = sc.source(n, in);
            at = next;
         }
         return string();
      }

      int material(const string& shadingGroup)
      {
         auto it = materialOf.find(shadingGroup);
         if (it != materialOf.end())
            return it->second;
         Material m;
         const string shader = shadingGroup.empty() ? string() : RawScene::plug(sc.source(shadingGroup, "ss")).first;
         const RawNode* s = shader.empty() ? nullptr : sc.find(shader);
         m.name = s ? shader : (shadingGroup.empty() ? string("lambert1") : shadingGroup);
         if (s)
         {
            if (s->hasColor)
               for (int k = 0; k < 3; ++k)
                  m.color[k] = s->color[k];
            m.shaderType = s->type;
            for (int slot = 0; slot < MapSlotCount; ++slot)
               for (const char* a : slotAttrs(s->type, slot))
                  if (m.maps[slot].empty())
                     m.maps[slot] = fileOn(shader, a, slot == MapNormal);
            // one file on roughness and metalness (and occlusion) is a packed map
            string& r = m.maps[MapRoughness];
            if (!r.empty() && r == m.maps[MapMetalness])
            {
               if (m.maps[MapORM].empty())
                  m.maps[MapORM] = r;
               if (m.maps[MapAO] == r)
                  m.maps[MapAO].clear();
               m.maps[MapMetalness].clear();
               r.clear();
            }
         }
         out.materials.push_back(m);
         return materialOf[shadingGroup] = int(out.materials.size() - 1);
      }

      void mesh(const string& name);
   };

   void Builder::mesh(const string& name)
   {
      RawNode& sh = sc.nodes[name];
      auto tf = transformOf.find(sh.parent);
      if (tf == transformOf.end())
         return;
      const Chain ch = chainOf(sc, name);
      RawNode* base = ch.base.empty() ? &sh : sc.find(ch.base);
      if (!base || base->vt.empty() || base->faces.empty())
         return;
      RawNode* skin = ch.skins.empty() ? nullptr : sc.find(ch.skins.front());
      const size_t nv = base->vt.size() / 3;

      Mesh mesh;
      mesh.name = sh.parent;
      mesh.transform = tf->second;
      mesh.skinned = skin != nullptr;

      // positions with their tweaks; a skin's in world space at bind (its geomMatrix), the rest in the shape's own
      const Mat4 place = skin ? skin->gm : Mat4::identity();
      Mat4 placeNormal = place.inverse();             // inverse transpose, read transposed below
      std::vector<std::array<double, 3>> pos(nv), placed(nv);
      for (size_t v = 0; v < nv; ++v)
      {
         for (size_t k = 0; k < 3; ++k)
            pos[v][k] = base->vt[v * 3 + k] + (base->pt.size() >= (v + 1) * 3 ? base->pt[v * 3 + k] : 0.0f);
         place.transformPoint(pos[v].data(), placed[v].data());
      }
      auto placeN = [&](const double in[3], float outN[3])
      {
         double r[3];
         for (int row = 0; row < 3; ++row)
            r[row] = placeNormal.m[row * 4 + 0] * in[0] + placeNormal.m[row * 4 + 1] * in[1] + placeNormal.m[row * 4 + 2] * in[2];
         const double l = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
         for (int k = 0; k < 3; ++k)
            outN[k] = float(l > 0.0 ? r[k] / l : 0.0);
      };

      // the faces' materials: instObjGroups[0].objectGroups[k] -> a shading group; its faces from the groupId's
      // groupParts. Faces also go to selection and deformer sets, which aren't materials.
      std::vector<int> faceSet(base->faces.size(), -1);
      std::vector<string> sets;
      auto setIndex = [&](const string& s)
      {
         auto it = std::find(sets.begin(), sets.end(), s);
         if (it != sets.end())
            return int(it - sets.begin());
         sets.push_back(s);
         return int(sets.size() - 1);
      };
      auto setAt = [&](const string& plug)
      {
         for (const char* io : { ".iog[0]", ".iog" })
            for (auto [it, e] = sc.dst.equal_range(name + io + plug); it != e; ++it)
            {
               if (it->second.find(".dsm") == string::npos)
                  continue;
               const string set = RawScene::plug(it->second).first;
               if (RawNode* n = sc.find(set))
                  if (n->type == "shadingEngine")
                     return set;
            }
         return string();
      };
      for (int k = 0; k < 256; ++k)
      {
         const string og = ".og[" + std::to_string(k) + "]";
         const string se = setAt(og);
         if (se.empty())
            continue;
         string gid = RawScene::plug(sc.source(name, "iog[0]" + og + ".gid")).first;
         if (gid.empty())
            gid = RawScene::plug(sc.source(name, "iog" + og + ".gid")).first;
         const int si = setIndex(se);
         for (auto [it, e] = sc.dst.equal_range(gid + ".id"); it != e; ++it)
         {
            RawNode* g = sc.find(RawScene::plug(it->second).first);
            if (!g || g->type != "groupParts")
               continue;
            for (auto [lo, hi] : g->faceRanges)
               for (long fi = std::max(lo, 0L); fi <= hi && fi < long(faceSet.size()); ++fi)
                  faceSet[size_t(fi)] = si;
         }
      }
      if (std::find(faceSet.begin(), faceSet.end(), -1) != faceSet.end())
      {
         const string whole = setAt("");                // the whole shape in one set
         const int wi = setIndex(whole);
         for (auto& s : faceSet)
            if (s < 0)
               s = wi;
      }

      // the skin's joints: influence -> Mesh::joints
      std::map<long, int> jointOf;
      if (skin)
      {
         std::set<long> influences;
         for (const auto& [i, m] : skin->pm)
            influences.insert(i);
         for (const auto& d : sc.src)                  // influences connected but without a written pm
         {
            const auto pr = RawScene::plug(d.first);
            if (pr.first == ch.skins.front() && pr.second.rfind("ma[", 0) == 0)
               influences.insert(std::strtol(pr.second.c_str() + 3, nullptr, 10));
         }
         for (long i : influences)
         {
            const string jn = RawScene::plug(sc.source(ch.skins.front(), "ma[" + std::to_string(i) + "]")).first;
            auto jt = transformOf.find(jn);
            if (jt == transformOf.end())
               continue;
            auto pm = skin->pm.find(i);
            jointOf[i] = int(mesh.joints.size());
            mesh.joints.push_back(jt->second);
            mesh.inverseBind.push_back(pm != skin->pm.end() ? pm->second : out.worldMatrix(jt->second, false, 0.0).inverse());
         }
      }

      // the blend shapes' targets on this base: (vertex, offset), named
      struct Target { string name; float w0 = 0.0f; int curve = -1, driver = -1; std::vector<std::pair<int, std::array<double, 3>>> d; };
      std::vector<Target> targets;
      for (const string& bn : ch.blends)
      {
         RawNode* bs = sc.find(bn);
         for (auto& [k, tg] : bs->targets)
         {
            if (tg.verts.empty() || tg.offsets.size() < tg.verts.size() * 3)
               continue;
            Target t;
            const string wattr = "w[" + std::to_string(k) + "]";
            const string driver = RawScene::plug(sc.source(bn, wattr)).first;
            if (bs->alias.count(k))
               t.name = bs->alias[k];
            else
            {
               string s = driver;
               if (s.rfind(bn + "_", 0) == 0)
                  s = s.substr(bn.size() + 1);
               t.name = s.empty() ? bn + " " + std::to_string(k) : s;
            }
            t.w0 = bs->w.count(k) ? bs->w[k] : 0.0f;
            t.curve = curveDriving(bn, { wattr.c_str() });
            if (t.curve < 0)
            {
               // a face rig's set driven keys: the weight worked out from the controls
               t.driver = driverFor(sc.source(bn, wattr));
               if (t.driver >= 0)
                  t.w0 = float(out.evaluateDriver(t.driver, false, 0.0));
            }
            for (size_t p = 0; p < tg.verts.size(); ++p)
               t.d.push_back({ tg.verts[p], { tg.offsets[p * 3], tg.offsets[p * 3 + 1], tg.offsets[p * 3 + 2] } });
            targets.push_back(std::move(t));
         }
      }

      // normals: .n holds one per face corner only when it has exactly that many (shorter, it is Maya's shared
      // normals in an order the file doesn't give). Corners without one (none written, or Maya's 1e20 "not set")
      // take Maya's rule: the faces round the vertex averaged by area, as far as soft edges join them
      size_t corners = 0;
      for (auto& fc : base->faces)
         corners += fc.edges.size();
      const bool perCorner = base->n.size() == corners * 3;
      auto validEdge = [&](int e) { const size_t ei = e >= 0 ? size_t(e) : size_t(-e - 1); return ei * 2 + 1 < base->ed.size(); };
      auto cornerVertex = [&](const RawNode::Face& fc, size_t c)
      {
         const int e = fc.edges[c];
         return e >= 0 ? base->ed[size_t(e) * 2] : base->ed[size_t(-e - 1) * 2 + 1];
      };
      auto given = [&](size_t ni)
      {
         if (!perCorner)
            return false;
         for (size_t k = 0; k < 3; ++k)
            if (!(std::fabs(base->n[ni * 3 + k]) < 1e19f))
               return false;
         return true;
      };
      // faces whose edges aren't all in the edge list are left out
      std::vector<char> faceOk(base->faces.size(), 1);
      for (size_t fi = 0; fi < base->faces.size(); ++fi)
      {
         const auto& fc = base->faces[fi];
         if (fc.edges.size() < 3)
            faceOk[fi] = 0;
         for (int e : fc.edges)
            if (!validEdge(e)) { faceOk[fi] = 0; break; }
         if (faceOk[fi])
            for (size_t c = 0; c < fc.edges.size(); ++c)
               if (size_t(cornerVertex(fc, c)) >= nv) { faceOk[fi] = 0; break; }
      }
      std::vector<std::array<double, 3>> smooth;
      {
         bool any = false;
         for (size_t ni = 0; ni < corners && !any; ++ni)
            any = !given(ni);
         if (any)
         {
            std::vector<size_t> up(corners), first(base->faces.size());
            std::vector<std::array<double, 3>> faceN(base->faces.size(), { 0, 0, 0 });
            for (size_t i = 0; i < corners; ++i)
               up[i] = i;
            std::function<size_t(size_t)> root = [&](size_t i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; };
            std::unordered_map<uint64_t, size_t> seen;  // (vertex, edge) -> a corner there
            size_t ni = 0;
            for (size_t fi = 0; fi < base->faces.size(); ++fi)
            {
               const auto& fc = base->faces[fi];
               const size_t cn = fc.edges.size();
               first[fi] = ni;
               if (!faceOk[fi]) { ni += cn; continue; }
               std::array<double, 3> fn = { 0, 0, 0 };  // Newell's normal: area weighted, any polygon
               for (size_t c = 0; c < cn; ++c)
               {
                  const auto& a = pos[size_t(cornerVertex(fc, c))];
                  const auto& b = pos[size_t(cornerVertex(fc, (c + 1) % cn))];
                  fn[0] += (a[1] - b[1]) * (a[2] + b[2]);
                  fn[1] += (a[2] - b[2]) * (a[0] + b[0]);
                  fn[2] += (a[0] - b[0]) * (a[1] + b[1]);
               }
               faceN[fi] = fn;
               for (size_t c = 0; c < cn; ++c, ++ni)
               {
                  const uint64_t v = uint64_t(cornerVertex(fc, c));
                  for (int e : { fc.edges[c], fc.edges[(c + cn - 1) % cn] })
                  {
                     const size_t ei = e >= 0 ? size_t(e) : size_t(-e - 1);
                     if (ei < base->soft.size() && !base->soft[ei])
                        continue;
                     auto [it, fresh] = seen.emplace((v << 32) | ei, ni);
                     if (!fresh)
                        up[root(ni)] = root(it->second);
                  }
               }
            }
            std::vector<std::array<double, 3>> sum(corners, { 0, 0, 0 });
            for (size_t fi = 0; fi < base->faces.size(); ++fi)
               for (size_t c = 0; c < base->faces[fi].edges.size(); ++c)
               {
                  const size_t r = root(first[fi] + c);
                  for (int k = 0; k < 3; ++k)
                     sum[r][size_t(k)] += faceN[fi][size_t(k)];
               }
            smooth.resize(corners);
            for (size_t i = 0; i < corners; ++i)
            {
               const auto& s = sum[root(i)];
               const double l = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
               smooth[i] = l > 0.0 ? std::array<double, 3>{ s[0] / l, s[1] / l, s[2] / l } : s;
            }
         }
      }

      // one part per material: corners (vertex, uv, normal) made unique, faces fanned into triangles
      for (int si = 0; si < int(sets.size()); ++si)
      {
         MeshPart part;
         part.material = material(sets[size_t(si)]);
         std::map<std::tuple<int, int, int32_t, int32_t, int32_t>, uint32_t> corner;
         size_t ni = 0;                                // face-corner index (counts every face)
         for (size_t fi = 0; fi < base->faces.size(); ++fi)
         {
            const auto& fc = base->faces[fi];
            const size_t cn = fc.edges.size();
            if (faceSet[fi] != si || !faceOk[fi]) { ni += cn; continue; }
            std::vector<uint32_t> ids(cn);
            for (size_t c = 0; c < cn; ++c, ++ni)
            {
               const int v = cornerVertex(fc, c);
               const int uvi = c < fc.uvs.size() ? fc.uvs[c] : -1;
               std::array<double, 3> nn = { 0, 0, 0 };
               if (given(ni)) nn = { base->n[ni * 3], base->n[ni * 3 + 1], base->n[ni * 3 + 2] };
               else if (ni < smooth.size()) nn = smooth[ni];
               const auto key = std::make_tuple(v, uvi, int32_t(std::lround(nn[0] * 1000)), int32_t(std::lround(nn[1] * 1000)),
                                                int32_t(std::lround(nn[2] * 1000)));
               auto it = corner.find(key);
               if (it == corner.end())
               {
                  Vertex vx;
                  for (int k = 0; k < 3; ++k)
                     vx.pos[k] = float(placed[size_t(v)][size_t(k)]);
                  placeN(nn.data(), vx.normal);
                  vx.uv[0] = vx.uv[1] = 0.0f;
                  if (uvi >= 0 && base->uv.size() >= size_t(uvi + 1) * 2)
                  {
                     vx.uv[0] = base->uv[size_t(uvi) * 2];
                     vx.uv[1] = base->uv[size_t(uvi) * 2 + 1];
                  }
                  vx.source = v;
                  it = corner.emplace(key, uint32_t(part.vertices.size())).first;
                  part.vertices.push_back(vx);
               }
               ids[c] = it->second;
            }
            for (size_t c = 1; c + 1 < cn; ++c)
            {
               part.indices.push_back(ids[0]);
               part.indices.push_back(ids[c]);
               part.indices.push_back(ids[c + 1]);
            }
         }
         if (part.indices.empty())
            continue;

         if (skin)
         {
            // the strongest four influences, summing to 1
            part.skinJoint.assign(part.vertices.size(), { 0, 0, 0, 0 });
            part.skinWeight.assign(part.vertices.size(), { 0, 0, 0, 0 });
            for (size_t ov = 0; ov < part.vertices.size(); ++ov)
            {
               auto it = skin->weights.find(part.vertices[ov].source);
               if (it == skin->weights.end())
                  continue;
               auto ws = it->second;
               std::stable_sort(ws.begin(), ws.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
               float sum = 0.0f;
               for (size_t k = 0, slot = 0; k < ws.size() && slot < 4; ++k)
               {
                  auto jt = jointOf.find(ws[k].first);
                  if (jt == jointOf.end() || ws[k].second <= 0.0f)
                     continue;
                  part.skinJoint[ov][slot] = jt->second;
                  part.skinWeight[ov][slot] = ws[k].second;
                  sum += ws[k].second;
                  ++slot;
               }
               if (sum > 0.0f)
                  for (auto& wv : part.skinWeight[ov])
                     wv /= sum;
               else
                  part.skinWeight[ov] = { 1, 0, 0, 0 };
            }
         }

         // the targets that move this part's vertices
         if (!targets.empty())
         {
            std::vector<std::vector<int>> outsOf(nv);
            for (size_t ov = 0; ov < part.vertices.size(); ++ov)
               outsOf[size_t(part.vertices[ov].source)].push_back(int(ov));
            for (const auto& t : targets)
            {
               bool moves = false;
               for (const auto& [v, d] : t.d)
                  if (v >= 0 && size_t(v) < nv && !outsOf[size_t(v)].empty() && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 1e-12)
                  { moves = true; break; }
               if (!moves)
                  continue;
               Morph m;
               m.name = t.name;
               m.weight = t.w0;
               m.curve = t.curve;
               m.driver = t.driver;
               m.offset.assign(part.vertices.size(), { 0, 0, 0 });
               for (const auto& [v, d] : t.d)
               {
                  if (v < 0 || size_t(v) >= nv)
                     continue;
                  double pd[3];
                  place.transformVector(d.data(), pd);
                  for (int ov : outsOf[size_t(v)])
                     m.offset[size_t(ov)] = { float(pd[0]), float(pd[1]), float(pd[2]) };
               }
               part.morphs.push_back(std::move(m));
            }
         }
         mesh.parts.push_back(std::move(part));
      }
      // only the joints this mesh is weighted to: a character's pieces are usually each bound to the whole
      // skeleton, and Torque skins a mesh with a limited number of bones
      if (skin && !mesh.parts.empty())
      {
         std::vector<int> remap(mesh.joints.size(), -1);
         for (const MeshPart& p : mesh.parts)
            for (size_t v = 0; v < p.skinJoint.size(); ++v)
               for (int k = 0; k < 4; ++k)
                  if (p.skinWeight[v][k] > 0.0f)
                     remap[size_t(p.skinJoint[v][k])] = 0;
         std::vector<int> joints;
         std::vector<Mat4> inverseBind;
         for (size_t j = 0; j < remap.size(); ++j)
            if (remap[j] == 0)
            {
               remap[j] = int(joints.size());
               joints.push_back(mesh.joints[j]);
               inverseBind.push_back(mesh.inverseBind[j]);
            }
         for (MeshPart& p : mesh.parts)
            for (size_t v = 0; v < p.skinJoint.size(); ++v)
               for (int k = 0; k < 4; ++k)
                  p.skinJoint[v][k] = p.skinWeight[v][k] > 0.0f ? remap[size_t(p.skinJoint[v][k])] : 0;
         mesh.joints = std::move(joints);
         mesh.inverseBind = std::move(inverseBind);
      }
      if (!mesh.parts.empty())
         out.meshes.push_back(std::move(mesh));
   }
}

//-----------------------------------------------------------------------------

bool parse(const std::string& text, Scene& out, std::string* error)
{
   out = Scene{};
   if (text.compare(0, 6, "//Maya") != 0)
   {
      if (error) *error = "not a Maya ASCII file (it doesn't start with //Maya)";
      return false;
   }
   RawScene sc;
   parseStatements(text, sc);
   out.fps = sc.fps > 0.0 ? sc.fps : 24.0;
   out.metersPerUnit = 0.01;                           // everything below is kept in centimetres
   Builder b(sc, out);

   // the curves driven by time (a connected input makes it a driven key: not read)
   for (const string& name : sc.order)
   {
      const RawNode& n = sc.nodes[name];
      if (!isCurve(n.type) || n.keys.empty() || !sc.source(name, "i").empty())
         continue;
      Curve c;
      buildCurve(sc, name, n, c);
      b.curveOf[name] = int(out.curves.size());
      out.curves.push_back(std::move(c));
   }

   // every transform and joint, in creation order; parents by name
   std::vector<string> rawOf;
   for (const string& name : sc.order)
   {
      const RawNode& n = sc.nodes[name];
      if (n.type != "transform" && n.type != "joint")
         continue;
      Transform x;
      x.name = name;
      x.joint = n.type == "joint";
      x.hidden = n.hidden;
      for (int k = 0; k < 3; ++k)
      {
         x.channel[TX + k] = n.t[k] * sc.linearToCm;
         x.channel[RX + k] = n.r[k] * sc.angleToRadians;
         x.channel[SX + k] = n.s[k];
         x.jointOrient[k] = n.jo[k] * sc.angleToRadians;
         x.rotateAxis[k] = n.ra[k] * sc.angleToRadians;
      }
      x.rotateOrder = n.ro;
      static const char* const shortNames[NumChannels] = { "tx", "ty", "tz", "rx", "ry", "rz", "sx", "sy", "sz" };
      static const char* const longNames[NumChannels] = { "translateX", "translateY", "translateZ", "rotateX",
         "rotateY", "rotateZ", "scaleX", "scaleY", "scaleZ" };
      for (int ch = 0; ch < NumChannels; ++ch)
         x.curve[ch] = b.curveDriving(name, { shortNames[ch], longNames[ch] });
      b.transformOf[name] = int(out.transforms.size());
      out.transforms.push_back(x);
      rawOf.push_back(name);
   }
   for (size_t i = 0; i < out.transforms.size(); ++i)
   {
      auto it = b.transformOf.find(sc.nodes[rawOf[i]].parent);
      out.transforms[i].parent = it == b.transformOf.end() ? -1 : it->second;
   }
   // a parent cycle (a damaged file) would hang the matrix walks: cut it
   for (size_t i = 0; i < out.transforms.size(); ++i)
   {
      int p = out.transforms[i].parent;
      for (size_t steps = 0; p >= 0; p = out.transforms[size_t(p)].parent)
         if (++steps > out.transforms.size()) { out.transforms[i].parent = -1; break; }
   }

   // joints a rig drives through constraints: the file holds no values for their driven channels, so their rest
   // pose comes from the bind pose each joint keeps (parents first, as a child's local matrix needs its parent's)
   {
      static const char* const driven[] = { "t", "translate", "tx", "translateX", "ty", "translateY", "tz",
         "translateZ", "r", "rotate", "rx", "rotateX", "ry", "rotateY", "rz", "rotateZ" };
      std::vector<char> done(out.transforms.size(), 0);
      std::function<void(int)> settle = [&](int i)
      {
         if (done[size_t(i)])
            return;
         done[size_t(i)] = 1;
         Transform& x = out.transforms[size_t(i)];
         if (x.parent >= 0)
            settle(x.parent);
         const RawNode& n = sc.nodes[rawOf[size_t(i)]];
         if (!x.joint || !n.hasBindPose || out.transformAnimated(i))
            return;
         bool byOthers = false;
         for (const char* a : driven)
            byOthers |= !sc.source(x.name, a).empty();
         if (!byOthers)
            return;
         Mat4 world = n.bindPose;
         world.m[12] *= sc.linearToCm; world.m[13] *= sc.linearToCm; world.m[14] *= sc.linearToCm;
         const Mat4 parentWorld = x.parent >= 0 ? out.worldMatrix(x.parent, false, 0.0) : Mat4::identity();
         x.bindLocal = parentWorld.inverse() * world;
         x.fromBindPose = true;
      };
      for (size_t i = 0; i < out.transforms.size(); ++i)
         settle(int(i));
   }

   // the meshes that show
   for (const string& name : sc.order)
   {
      const RawNode& n = sc.nodes[name];
      if (n.type != "mesh" || n.intermediate || b.hidden(name))
         continue;
      b.mesh(name);
   }
   if (out.meshes.empty())
   {
      if (error) *error = "no visible polygon mesh in the file";
      return false;
   }

   // keep the transforms a mesh or a joint needs (cameras and empty groups go), parents first
   std::vector<char> keep(out.transforms.size(), 0);
   auto keepUp = [&](int i) { for (; i >= 0 && !keep[size_t(i)]; i = out.transforms[size_t(i)].parent) keep[size_t(i)] = 1; };
   for (const Mesh& m : out.meshes)
   {
      keepUp(m.transform);
      for (int j : m.joints)
         keepUp(j);
   }
   for (size_t i = 0; i < out.transforms.size(); ++i)
      if (out.transforms[i].joint)
         keepUp(int(i));
   std::vector<int> order, placed(out.transforms.size(), 0), moved(out.transforms.size(), -1);
   std::function<void(int)> visit = [&](int i)
   {
      if (placed[size_t(i)]) return;
      placed[size_t(i)] = 1;
      if (out.transforms[size_t(i)].parent >= 0) visit(out.transforms[size_t(i)].parent);
      order.push_back(i);
   };
   for (size_t i = 0; i < out.transforms.size(); ++i)
      if (keep[i])
         visit(int(i));
   std::vector<Transform> kept;
   for (int i : order)
   {
      moved[size_t(i)] = int(kept.size());
      kept.push_back(out.transforms[size_t(i)]);
   }
   for (auto& x : kept)
      x.parent = x.parent >= 0 ? moved[size_t(x.parent)] : -1;
   out.transforms = std::move(kept);
   for (Mesh& m : out.meshes)
   {
      m.transform = moved[size_t(m.transform)];
      for (int& j : m.joints)
         j = moved[size_t(j)];
   }

   // the animation's span
   double lo = 0.0, hi = 0.0;
   bool any = false;
   auto widen = [&](int ci)
   {
      if (ci < 0) return;
      const Curve& c = out.curves[size_t(ci)];
      if (c.time.empty()) return;
      if (!any) { lo = c.time.front(); hi = c.time.back(); any = true; }
      lo = std::min(lo, c.time.front());
      hi = std::max(hi, c.time.back());
   };
   for (const Transform& x : out.transforms)
      for (int ch = 0; ch < NumChannels; ++ch)
         widen(x.curve[ch]);
   for (const Mesh& m : out.meshes)
      for (const MeshPart& p : m.parts)
         for (const Morph& mo : p.morphs)
            widen(mo.curve);
   for (const DriverInput& in : out.driverInputs)       // face controls keyed over time
      widen(in.curve);
   double pmin = 0.0, pmax = 0.0;
   if (any && playbackRange(sc, pmin, pmax))
   {
      lo = pmin / out.fps;
      hi = pmax / out.fps;
   }
   out.animated = any && hi > lo;
   out.animStart = lo;
   out.animEnd = hi;
   return true;
}

//-----------------------------------------------------------------------------
// Textures on this machine

namespace
{
   namespace fs = std::filesystem;

   string lower(string s)
   {
      for (char& c : s)
         c = char(std::tolower((unsigned char)c));
      return s;
   }

   bool isImage(const string& ext)
   {
      static const std::set<string> e = { ".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp", ".tif", ".tiff", ".exr",
         ".hdr", ".psd", ".webp" };
      return e.count(lower(ext)) > 0;
   }

   /// the image files under the model's folder, by lower-case stem, nearest first
   struct ImageIndex
   {
      std::multimap<string, std::pair<int, string>> byStem;   ///< stem -> (depth, path)
      std::multimap<string, std::pair<int, string>> byName;   ///< file name -> (depth, path)

      explicit ImageIndex(const string& dir)
      {
         std::error_code ec;
         const fs::path root(dir);
         if (!fs::is_directory(root, ec))
            return;
         size_t seen = 0;
         for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
              it != end && seen < 50000; it.increment(ec))
         {
            if (ec)
               break;
            if (it.depth() > 6)
            {
               it.disable_recursion_pending();
               continue;
            }
            if (!it->is_regular_file(ec) || !isImage(it->path().extension().string()))
               continue;
            ++seen;
            const int depth = int(it.depth());
            byStem.insert({ lower(it->path().stem().string()), { depth, it->path().string() } });
            byName.insert({ lower(it->path().filename().string()), { depth, it->path().string() } });
         }
      }

      /// the nearest match, one in `prefer` (a folder) before any other
      static string best(const std::multimap<string, std::pair<int, string>>& m, const string& key, const string& prefer)
      {
         string found;
         int bestRank = 1 << 30;
         for (auto [it, e] = m.equal_range(key); it != e; ++it)
         {
            const bool same = !prefer.empty() && fs::path(it->second.second).parent_path() == fs::path(prefer);
            const int rank = same ? -1 : it->second.first;
            if (rank < bestRank) { bestRank = rank; found = it->second.second; }
         }
         return found;
      }
   };

   string resolveTexture(const string& raw, const string& modelDir, const ImageIndex& index)
   {
      if (raw.empty())
         return string();
      string p = raw;
      std::replace(p.begin(), p.end(), '\\', '/');
      std::error_code ec;
      const fs::path given(p);
      if (given.is_absolute() && fs::is_regular_file(given, ec))
         return given.string();
      if (!given.is_absolute() && fs::is_regular_file(fs::path(modelDir) / given, ec))
         return (fs::path(modelDir) / given).string();
      // a path on another machine (C:/..., D:\...): the file name under the model's folder
      const string name = p.substr(p.find_last_of('/') == string::npos ? 0 : p.find_last_of('/') + 1);
      string found = ImageIndex::best(index.byName, lower(name), string());
      if (found.empty())                                // the same picture saved as another format
         found = ImageIndex::best(index.byStem, lower(fs::path(name).stem().string()), string());
      return found;
   }

   /// a map's name suffixes, lower case, longest first where one ends another
   const std::vector<const char*>& suffixes(int slot)
   {
      static const std::vector<const char*> s[MapSlotCount] = {
         { "basecolor", "base_color", "bacecolor", "albedo", "diffuse", "colour", "color", "diff", "alb", "dif", "col", "bc" },
         { "normal_opengl", "normalgl", "normal", "norm", "nrm", "nor" },
         { "roughness", "rough", "rgh" },
         { "metallic", "metalness", "metal" },
         { "ambientocclusion", "occlusion", "ao" },
         { "occlusionroughnessmetallic", "ormconfig", "composite", "orm", "pbr" },
         { "emissive", "emission", "glow" },
         { "opacity", "alpha", "transparency" } };
      return s[slot];
   }
}

std::vector<TextureSet> findTextures(const Scene& scene, const std::string& modelDir)
{
   std::vector<TextureSet> out(scene.materials.size());
   bool any = false;
   for (const Material& m : scene.materials)
      for (const string& raw : m.maps)
         any |= !raw.empty();
   if (!any)
      return out;
   const ImageIndex index(modelDir);
   for (size_t i = 0; i < scene.materials.size(); ++i)
   {
      TextureSet& t = out[i];
      for (int slot = 0; slot < MapSlotCount; ++slot)
         t.maps[slot] = resolveTexture(scene.materials[i].maps[slot], modelDir, index);

      // the maps the shader leaves out, from files that share the base colour's name
      const string& base = t.maps[MapBaseColor];
      if (base.empty())
         continue;
      const fs::path bp(base);
      const string stem = bp.stem().string(), lowStem = lower(stem), dir = bp.parent_path().string();
      string prefix;
      for (const char* suf : suffixes(MapBaseColor))
      {
         const string sf(suf);
         if (lowStem.size() > sf.size() + 1 && lowStem.compare(lowStem.size() - sf.size(), sf.size(), sf) == 0)
         {
            const char sep = lowStem[lowStem.size() - sf.size() - 1];
            if (sep == '_' || sep == '-' || sep == ' ' || sep == '.')
            {
               prefix = lowStem.substr(0, lowStem.size() - sf.size());   // keeps the separator
               break;
            }
         }
      }
      if (prefix.empty())
         continue;
      auto sibling = [&](int slot)
      {
         for (const char* suf : suffixes(slot))
         {
            const string f = ImageIndex::best(index.byStem, prefix + suf, dir);
            if (!f.empty())
               return f;
         }
         return string();
      };
      if (t.maps[MapORM].empty() && t.maps[MapRoughness].empty() && t.maps[MapMetalness].empty())
         t.maps[MapORM] = sibling(MapORM);
      for (int slot : { MapNormal, MapEmissive, MapOpacity })
         if (t.maps[slot].empty())
            t.maps[slot] = sibling(slot);
      if (t.maps[MapORM].empty())
         for (int slot : { MapRoughness, MapMetalness, MapAO })
            if (t.maps[slot].empty())
               t.maps[slot] = sibling(slot);
   }
   return out;
}

//-----------------------------------------------------------------------------

bool loadFile(const std::string& path, Scene& out, std::string* error)
{
   std::ifstream f(path, std::ios::binary);
   if (!f)
   {
      if (error) *error = "unable to open \"" + path + "\"";
      return false;
   }
   const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
   return parse(text, out, error);
}

} // namespace MayaAscii
