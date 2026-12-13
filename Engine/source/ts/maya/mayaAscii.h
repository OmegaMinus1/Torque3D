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

// A Maya ASCII file holds no stored model: it is MEL, the commands that rebuild the scene (createNode, setAttr,
// connectAttr, parent, currentUnit ...). This reader runs the part of that language a game shape needs and
// evaluates the result into plain geometry, joints and curves. It is written from Autodesk's description of the
// format and needs nothing but the C++ standard library (the Torque side is MayaShapeLoader), so it can be built
// and tested on its own (see ts/maya/README.md).
//
// Read:
//   - transforms and joints: translate, rotate (with rotate order), scale, joint orient, rotate axis; parent
//     relations from createNode -p and the parent command; visibility
//   - meshes that show: the shape a deformer chain starts from ("...ShapeOrig") with its tweaks (pnts), map1 UVs,
//     per face-corner normals (or normals made from the faces and the soft/hard edges where the file has none),
//     polygons fanned into triangles, split into parts by the per-face material groups
//   - skinClusters: per vertex weights (the strongest four), the joints on the cluster's matrix inputs and their
//     bind matrices (pm[i] and the cluster's geomMatrix)
//   - blendShapes: each full-weight target's offsets, named from the alias list or the node driving the weight
//   - set driven keys on blend shape weights: driven key curves (animCurveU*, L*, A*) read from the face controls'
//     channels and their own attributes, through blendWeighted sums and unitConversions
//   - materials: a shading group's surface shader, its colour, and the file textures on its base colour, normal
//     (through bump2d or aiNormalMap), roughness, metalness, occlusion, emission and opacity
//   - animation curves driven by time (animCurveTL / TA / TU) on translate, rotate, scale, and blend shape weights,
//     with the playback range from the scene's playbackOptions
//
// Not read: Maya Binary (.mb), NURBS and subdivision surfaces, constraints, IK, expressions, driven keys
// (animCurveU*), character sets and animation layers, deformers other than skinCluster and blendShape, pivots and
// shear, segment scale compensation, UV sets other than map1, vertex colours, and referenced files. Nodes are found
// by their leaf name, so two DAG nodes sharing a leaf name under different parents are not told apart.

#ifndef _MAYA_ASCII_H_
#define _MAYA_ASCII_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace MayaAscii
{
   /// A 4x4 matrix for column vectors, stored column by column (m[col * 4 + row]). The 16 numbers Maya writes for
   /// a matrix attribute (meant for row vectors) are exactly this in file order.
   struct Mat4
   {
      double m[16];

      static Mat4 identity();
      Mat4 operator*(const Mat4& b) const;
      Mat4 inverse() const;                                       ///< general inverse (identity if singular)
      void transformPoint(const double in[3], double out[3]) const;
      void transformVector(const double in[3], double out[3]) const;
   };

   enum Channel { TX, TY, TZ, RX, RY, RZ, SX, SY, SZ, NumChannels };

   /// Maya's key tangent types, as a .ma file writes them
   enum TangentType
   {
      TangentFixed = 1, TangentLinear = 2, TangentFlat = 3, TangentStep = 5, TangentSlow = 6, TangentFast = 7,
      TangentSpline = 9, TangentClamped = 10, TangentPlateau = 16, TangentStepNext = 17, TangentAuto = 18
   };

   /// An animation curve driven by time. Translation values are in the file's linear unit, rotations in radians.
   struct Curve
   {
      std::string name;
      std::vector<double> time;      ///< seconds, ascending (a driven key curve: the driving value, as written)
      std::vector<double> value;
      std::vector<int> inType, outType;
      std::vector<double> inSlope, outSlope;    ///< value per second, worked out from the tangent types

      double evaluate(double t) const;
   };

   struct Transform
   {
      std::string name;
      int parent = -1;               ///< index in Scene::transforms, -1 at the top
      bool joint = false;
      bool hidden = false;
      /// The channels are driven by nodes the reader doesn't run (constraints, a control rig): the rest pose is
      /// this local matrix, taken from the joint's bind pose, in place of the channels
      bool fromBindPose = false;
      Mat4 bindLocal = Mat4::identity();
      double channel[NumChannels] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };   ///< translate, rotate (radians), scale
      double jointOrient[3] = { 0, 0, 0 };                           ///< radians
      double rotateAxis[3] = { 0, 0, 0 };                            ///< radians
      int rotateOrder = 0;           ///< 0 xyz, 1 yzx, 2 zxy, 3 xzy, 4 yxz, 5 zyx
      int curve[NumChannels] = { -1, -1, -1, -1, -1, -1, -1, -1, -1 }; ///< index in Scene::curves
   };

   /// The texture slots a material's shader can have a file on
   enum MapSlot
   {
      MapBaseColor, MapNormal, MapRoughness, MapMetalness, MapAO, MapORM, MapEmissive, MapOpacity, MapSlotCount
   };

   struct Material
   {
      std::string name;              ///< the surface shader's name (or the shading group's, without a shader)
      std::string shaderType;        ///< lambert, aiStandardSurface, StingrayPBS ...
      float color[3] = { 0.5f, 0.5f, 0.5f };
      /// The file texture on each slot, as the file names it (often a path on another machine). A normal map is
      /// read through a bump2d set to tangent or object space normals (or an aiNormalMap); a bump2d used as a
      /// height bump is not a normal map. Packed maps: one file on roughness, metalness and occlusion is MapORM.
      std::string maps[MapSlotCount];
   };

   struct Vertex
   {
      float pos[3];
      float normal[3];
      float uv[2];                   ///< as Maya keeps them: v = 0 at the bottom
      int source;                    ///< the vertex of the Maya mesh it came from
   };

   struct Morph
   {
      std::string name;
      float weight = 0.0f;           ///< the blend shape weight before any animation
      int curve = -1;                ///< the curve keying the weight (Scene::curves), or -1
      int driver = -1;               ///< else what works the weight out from the face controls (Scene::drivers), or -1
      std::vector<std::array<float, 3>> offset;   ///< per vertex of the part, in the vertices' space
   };

   struct MeshPart
   {
      int material = -1;             ///< Scene::materials, -1 for none
      std::vector<Vertex> vertices;
      std::vector<uint32_t> indices; ///< triangles, counter-clockwise seen from the front (Maya's winding)
      std::vector<std::array<int, 4>> skinJoint;     ///< per vertex: indices into Mesh::joints (skinned meshes)
      std::vector<std::array<float, 4>> skinWeight;  ///< per vertex, summing to 1
      std::vector<Morph> morphs;
   };

   struct Mesh
   {
      std::string name;              ///< the shape's transform
      int transform = -1;            ///< Scene::transforms
      bool skinned = false;
      /// Unskinned, the vertices are in the transform's space. Skinned, they are in world space at bind
      /// (the cluster's geomMatrix applied) and each joint's inverse bind takes world space to the joint's.
      std::vector<int> joints;       ///< Scene::transforms
      std::vector<Mat4> inverseBind;
      std::vector<MeshPart> parts;
   };

   /// An attribute a driven value is worked out from: a control's channel (tx, ry ...) or one of its own
   /// attributes (addAttr), with its value in the file and, if it is keyed, the curve keying it
   struct DriverInput
   {
      std::string node, attr;
      double value = 0.0;            ///< as written, in the file's units
      int curve = -1;                ///< Scene::curves keyed over time (values as written), or -1
   };

   /// Maya's set driven keys: a value as an expression of other attributes, a tree of these
   struct Driver
   {
      enum Kind { Input, Keyed, Sum, Scale, Constant };
      Kind kind = Constant;
      int input = -1;                ///< Input: Scene::driverInputs
      int curve = -1;                ///< Keyed: a driven key curve (Scene::curves) read at args[0]'s value
      std::vector<int> args;         ///< Keyed: the driving value; Sum: the terms (Scene::drivers)
      std::vector<double> weights;   ///< Sum: each term's weight (blendWeighted)
      double value = 0.0;            ///< Scale: the factor (unitConversion); Constant: the value
   };

   struct Scene
   {
      double metersPerUnit = 0.01;   ///< the file's linear unit (currentUnit -l), centimetres unless it says
      double fps = 24.0;             ///< the file's time unit (currentUnit -t)
      char upAxis = 'y';
      std::vector<Transform> transforms;
      std::vector<Mesh> meshes;
      std::vector<Material> materials;
      std::vector<Curve> curves;
      /// The span the animation covers, in seconds: playbackOptions -min/-max when the file has them, else the keys'
      double animStart = 0.0, animEnd = 0.0;
      bool animated = false;         ///< true when a curve drives a transform or a blend shape weight

      /// A transform's local matrix (pivots left out); animated, the curves at time t (seconds) replace the
      /// channels they drive, otherwise the values the file sets
      std::vector<DriverInput> driverInputs;
      std::vector<Driver> drivers;

      Mat4 localMatrix(int transform, bool animated, double t) const;
      /// a driver's value: its inputs as the file sets them, or as their curves key them at t when animated
      double evaluateDriver(int driver, bool animated, double t) const;
      /// whether one of a driver's inputs is keyed over time
      bool driverAnimated(int driver) const;
      Mat4 worldMatrix(int transform, bool animated, double t) const;
      bool transformAnimated(int transform) const;
      int find(const std::string& name) const;   ///< a transform by name, -1 if none
   };

   /// Where a material's maps are on this machine (empty where none was found), one per Scene::materials
   struct TextureSet
   {
      std::string maps[MapSlotCount];
   };

   /// Find the scene's textures under the model's folder (an OS path). A path the file names is used when it
   /// exists, else the same file name (or the same name with another image extension) anywhere under the folder,
   /// nearest first, as a model moved off the artist's disk needs. Slots the shader leaves empty are filled from
   /// files beside the base colour that share its name with another map's suffix: Hero_mtrl_BaseColor.png brings
   /// Hero_mtrl_Normal, Hero_mtrl_OcclusionRoughnessMetallic (or _ORM, or separate _Roughness / _Metallic / _AO),
   /// Hero_mtrl_Emissive and Hero_mtrl_Opacity. A packed map found this way stands for roughness, metalness and AO.
   std::vector<TextureSet> findTextures(const Scene& scene, const std::string& modelDir);

   /// Read a .ma file's text into a scene. False with a reason when it isn't a Maya ASCII file or shows no mesh.
   bool parse(const std::string& text, Scene& out, std::string* error);
   bool loadFile(const std::string& path, Scene& out, std::string* error);
}

#endif // _MAYA_ASCII_H_
