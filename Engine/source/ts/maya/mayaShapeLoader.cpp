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

// Maya ASCII (.ma) import: MayaAscii runs the file's commands into a scene, and the classes here hand that scene
// to TSShapeLoader as the other importers do (nodes, meshes, skins, morphs, one sequence). The shape is cached as
// a .cached.dts next to the .ma, and a TSShapeConstructor's import options (up axis, unit, LOD, never-import lists,
// material prefix) apply. See ts/maya/README.md.

#include "platform/platform.h"
#include "ts/maya/mayaShapeLoader.h"
#include "ts/maya/mayaAppNode.h"
#include "ts/maya/mayaAppMesh.h"

#include "core/stream/fileStream.h"
#include "core/strings/findMatch.h"
#include "core/volume.h"
#include "ts/collada/colladaUtils.h"
#include "ts/tsShape.h"
#include <functional>
#include <map>
#include "ts/tsShapeConstruct.h"

#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#ifdef new
#undef new
#endif
#endif
#include "ts/maya/mayaAscii.h"
#include <cctype>
#include <set>
#include <string>
#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#  define _new new(__FILE__, __LINE__)
#  define new  _new
#endif

static bool sReadMaya(const Torque::Path& path, TSShape*& shape);

static struct _privateRegisterMaya
{
   _privateRegisterMaya()
   {
      TSShape::ShapeRegistration reg;
      reg.extensions.push_back({ String("Maya ASCII"), String("ma") });
      reg.readFunc = sReadMaya;
      reg.writeFunc = NULL;
      TSShape::sRegisterFormat(reg);
   }
} sStaticRegisterMaya;

/// Torque's node names don't tell case apart, and the first node of a name keeps it while the later ones get a
/// letter on the end. A rig built with a template skeleton (Advanced Skeleton's FitSkeleton has "Root", "Head" ...)
/// would leave the skinning joints as "rootB", "headB": an animation or a mount naming "head" would move the
/// template, and the meshes on the real joint would never follow. The joints a mesh is skinned to keep their
/// names, and so does the skeleton above them: another transform of the same name, case aside, takes a number.
static void sKeepJointNames(MayaAscii::Scene& scene)
{
   auto lower = [](std::string s)
   {
      for (char& c : s)
         c = (char)std::tolower((unsigned char)c);
      return s;
   };
   std::set<int> joints;                     // the skinning joints and the skeleton above them
   for (const MayaAscii::Mesh& m : scene.meshes)
      for (int j : m.joints)
         for (int k = j, guard = 0; k >= 0 && k < (int)scene.transforms.size() && guard < 1024; k = scene.transforms[k].parent, guard++)
            joints.insert(k);
   std::set<std::string> kept, used;
   for (int j : joints)
      if (j >= 0 && j < (int)scene.transforms.size())
         kept.insert(lower(scene.transforms[j].name));
   for (const MayaAscii::Transform& x : scene.transforms)
      used.insert(lower(x.name));
   for (int i = 0; i < (int)scene.transforms.size(); i++)
   {
      std::string& name = scene.transforms[i].name;
      if (joints.count(i) || !kept.count(lower(name)))
         continue;
      std::string renamed;
      for (int n = 1; renamed.empty() || used.count(lower(renamed)); n++)
         renamed = name + "_" + std::to_string(n);
      Con::printf("[MAYA] %s is renamed %s: a skinning joint has its name", name.c_str(), renamed.c_str());
      used.insert(lower(renamed));
      name = renamed;
   }
}

//-----------------------------------------------------------------------------

MayaAppSequence::MayaAppSequence(F32 start, F32 end, F32 framesPerSecond)
   : mStart(start), mEnd(end)
{
   fps = mClampF(framesPerSecond, (F32)TSShapeLoader::MinFrameRate, (F32)TSShapeLoader::MaxFrameRate);
}

void MayaAppSequence::setActive(bool active)
{
   MayaAppNode::sAnimationActive = active;
}

//-----------------------------------------------------------------------------

MayaShapeLoader::MayaShapeLoader() : mScene(new MayaAscii::Scene)
{
}

MayaShapeLoader::~MayaShapeLoader()
{
   // the nodes and meshes point at the scene: let them go first
   for (S32 iSub = 0; iSub < subshapes.size(); iSub++)
      delete subshapes[iSub];
   subshapes.clear();
   delete boundsNode;
   boundsNode = NULL;
   delete mScene;
}

bool MayaShapeLoader::ignoreNode(const String& name)
{
   if (FindMatch::isMatchMultipleExprs(ColladaUtils::getOptions().alwaysImport, name, false))
      return false;
   return FindMatch::isMatchMultipleExprs(ColladaUtils::getOptions().neverImport, name, false);
}

bool MayaShapeLoader::ignoreMesh(const String& name)
{
   if (FindMatch::isMatchMultipleExprs(ColladaUtils::getOptions().alwaysImportMesh, name, false))
      return false;
   return FindMatch::isMatchMultipleExprs(ColladaUtils::getOptions().neverImportMesh, name, false);
}

void MayaShapeLoader::detectDetails()
{
   // Torque reads a trailing number on a mesh name as its detail size, but Maya numbers every new node (pCube1,
   // joint2): trailing numbers are taken as sizes only below a top-level base## -> start## pair, Torque's LOD
   // layout, or when a TSShapeConstructor sets lodType to TrailingNumber and the file has that layout. Otherwise
   // every mesh gets the one size (singleDetailSize).
   bool lodLayout = false;
   for (U32 i = 0; i < mScene->transforms.size() && !lodLayout; i++)
   {
      const MayaAscii::Transform& x = mScene->transforms[i];
      if (x.parent >= 0 || dStrnicmp(x.name.c_str(), "base", 4) != 0)
         continue;
      for (U32 c = 0; c < mScene->transforms.size(); c++)
         if (mScene->transforms[c].parent == (S32)i && dStrnicmp(mScene->transforms[c].name.c_str(), "start", 5) == 0)
         {
            lodLayout = true;
            break;
         }
   }
   const bool single = ColladaUtils::getOptions().lodType == ColladaUtils::ImportOptions::SingleSize || !lodLayout;
   MayaAppMesh::fixDetailSize(single, ColladaUtils::getOptions().singleDetailSize);
}

void MayaShapeLoader::enumerateScene()
{
   TSShapeLoader::updateProgress(TSShapeLoader::Load_ReadFile, "Reading File");
   const String fullPath = shapePath.getFullPath();

   void* data = NULL;
   U32 size = 0;
   if (!Torque::FS::ReadFile(shapePath, data, size, false) || !data)
   {
      Con::errorf("[MAYA] Could not read %s", fullPath.c_str());
      return;
   }
   std::string text((const char*)data, size);
   delete[] (char*)data;

   TSShapeLoader::updateProgress(TSShapeLoader::Load_ParseFile, "Parsing File");
   std::string error;
   if (!MayaAscii::parse(text, *mScene, &error))
   {
      Con::errorf("[MAYA] %s: %s", fullPath.c_str(), error.c_str());
      return;
   }
   text.clear();
   sKeepJointNames(*mScene);

   // the scene's frame: Maya's Y up (unless a TSShapeConstructor says otherwise) turned to Torque's Z up,
   // Maya's front (+Z) to Torque's -Y; the unit from the constructor, or centimetres
   ColladaUtils::ImportOptions& opts = ColladaUtils::getOptions();
   if (opts.upAxis == UPAXISTYPE_COUNT)
      opts.upAxis = UPAXISTYPE_Y_UP;
   MatrixF axis(true);
   if (opts.upAxis == UPAXISTYPE_Y_UP)
   {
      axis.setRow(0, Point4F(1, 0, 0, 0));
      axis.setRow(1, Point4F(0, 0, -1, 0));
      axis.setRow(2, Point4F(0, 1, 0, 0));
   }
   else if (opts.upAxis == UPAXISTYPE_X_UP)
   {
      axis.setRow(0, Point4F(0, -1, 0, 0));
      axis.setRow(1, Point4F(0, 0, -1, 0));
      axis.setRow(2, Point4F(1, 0, 0, 0));
   }
   opts.axisCorrectionMat = axis;
   const F32 unit = opts.unit > 0.0f ? opts.unit : (F32)mScene->metersPerUnit;
   MatrixF scale(true);
   scale.scale(Point3F(unit, unit, unit));
   MayaAppNode::sRootTransform = axis * scale;
   MayaAppNode::sAnimationActive = false;

   U32 parts = 0, skins = 0;
   for (const MayaAscii::Mesh& m : mScene->meshes)
   {
      parts += (U32)m.parts.size();
      skins += m.skinned ? 1 : 0;
   }
   Con::printf("[MAYA] %s: %d transforms, %d meshes (%d parts, %d skinned), %d materials, %d curves",
      fullPath.c_str(), (S32)mScene->transforms.size(), (S32)mScene->meshes.size(), parts, skins,
      (S32)mScene->materials.size(), (S32)mScene->curves.size());

   // materials, as the shape's material list will hold them
   MayaAppMesh::smMaterialRemap.setSize((U32)mScene->materials.size());
   for (U32 i = 0; i < mScene->materials.size(); i++)
   {
      const String name = opts.matNamePrefix + String(mScene->materials[i].name.c_str());
      if (FindMatch::isMatchMultipleExprs(opts.neverImportMat, name, false))
      {
         MayaAppMesh::smMaterialRemap[i] = TSDrawPrimitive::NoMaterial;
         continue;
      }
      MayaAppMesh::smMaterialRemap[i] = AppMesh::appMaterials.size();
      AppMesh::appMaterials.push_back(new MayaAppMaterial(name));
   }

   detectDetails();

   // each top-level transform is a branch of the shape; a bounds node is added when the scene has none
   bool hasBounds = false;
   for (U32 i = 0; i < mScene->transforms.size(); i++)
   {
      if (mScene->transforms[i].parent >= 0)
         continue;
      MayaAppNode* node = new MayaAppNode(mScene, i);
      hasBounds |= node->isBounds();
      if (!processNode(node))
         delete node;
   }
   if (!hasBounds)
   {
      MayaAppNode* bounds = new MayaAppNode(mScene, -1);
      if (!processNode(bounds))
         delete bounds;
   }

   if (mScene->animated)
      appSequences.push_back(new MayaAppSequence((F32)mScene->animStart, (F32)mScene->animEnd, (F32)mScene->fps));
}

bool MayaShapeLoader::getMaterialMaps(const Torque::Path& path, Vector<MaterialMaps>& out)
{
   out.clear();
   char osPath[1024];
   // the file on disk: a relative path is from Torque's working folder, as the shape itself is read, and a
   // mounted one (game:/...) goes through its file system
   Torque::Path torquePath = path;
   if (torquePath.isRelative())
      torquePath = Torque::Path::Join(Torque::FS::GetCwd().getFullPath(), '/', path.getFullPath());
   Torque::FS::FileSystemRef fs = Torque::FS::GetFileSystem(torquePath);
   const String native = fs ? fs->mapTo(torquePath).getFullPath() : String(path.getFullPath());
   Platform::makeFullPathName(native.c_str(), osPath, sizeof(osPath));
   MayaAscii::Scene scene;
   std::string error;
   if (!MayaAscii::loadFile(osPath, scene, &error))
   {
      Con::warnf("[MAYA] %s: %s", osPath, error.c_str());
      return false;
   }
   const Torque::Path full(osPath);
   const std::vector<MayaAscii::TextureSet> found = MayaAscii::findTextures(scene, full.getPath().c_str());
   const String prefix = ColladaUtils::getOptions().matNamePrefix;
   for (U32 i = 0; i < scene.materials.size() && i < found.size(); i++)
   {
      const std::string* m = found[i].maps;
      MaterialMaps maps;
      maps.name = prefix + String(scene.materials[i].name.c_str());
      maps.albedo = m[MayaAscii::MapBaseColor].c_str();
      maps.normal = m[MayaAscii::MapNormal].c_str();
      maps.ormConfig = m[MayaAscii::MapORM].c_str();
      maps.roughness = m[MayaAscii::MapRoughness].c_str();
      maps.metalness = m[MayaAscii::MapMetalness].c_str();
      maps.ao = m[MayaAscii::MapAO].c_str();
      maps.glow = m[MayaAscii::MapEmissive].c_str();
      maps.opacity = m[MayaAscii::MapOpacity].c_str();
      for (S32 k = 0; k < MayaAscii::MapSlotCount; k++)
         if (!scene.materials[i].maps[k].empty() && m[k].empty())
            Con::warnf("[MAYA] %s: material %s names \"%s\", which isn't under %s", osPath, maps.name.c_str(),
               scene.materials[i].maps[k].c_str(), full.getPath().c_str());
      out.push_back(maps);
   }
   return true;
}

//-----------------------------------------------------------------------------

static bool sReadMaya(const Torque::Path& path, TSShape*& resShape)
{
   if (!Torque::FS::IsFile(path))
      return false;

   // a TSShapeConstructor for the file may set the import options
   ColladaUtils::getOptions().reset();
   TSShapeConstructor* tscon = TSShapeConstructor::findShapeConstructorByFilename(path.getFullPath());
   bool autoDetectUpAxis = true;
   if (tscon)
   {
      ColladaUtils::getOptions() = tscon->mOptions;
      autoDetectUpAxis = (tscon->mOptions.upAxis == UPAXISTYPE_COUNT);
   }

   TSShape* tss = NULL;
   {
      MayaShapeLoader loader;
      tss = loader.generateShape(path);
   }
   MayaAppNode::sAnimationActive = false;

   if (tscon && autoDetectUpAxis)
      tscon->mOptions = ColladaUtils::getOptions();

   if (!tss)
      return false;

   TSShapeLoader::updateProgress(TSShapeLoader::Load_Complete, "Import complete");
   Con::printf("[MAYA] Shape created: %d nodes, %d objects, %d meshes, %d sequences", tss->nodes.size(),
      tss->objects.size(), tss->meshes.size(), tss->sequences.size());

   // cache the shape as a DTS beside the file, and the sequence as a DSQ, as the other importers do
   Torque::Path cachedPath(path);
   cachedPath.setExtension("cached.dts");
   FileStream dtsStream;
   if (dtsStream.open(cachedPath.getFullPath(), Torque::FS::File::Write))
   {
      Con::printf("Writing cached shape to %s", cachedPath.getFullPath().c_str());
      tss->write(&dtsStream);
   }
   for (S32 i = 0; i < tss->sequences.size(); i++)
   {
      Torque::Path dsqPath(cachedPath);
      dsqPath.setExtension("dsq");
      dsqPath.setFileName(cachedPath.getFileName() + "_" + tss->getName(tss->sequences[i].nameIndex));
      FileStream animOutStream;
      if (animOutStream.open(dsqPath.getFullPath(), Torque::FS::File::Write))
      {
         tss->exportSequence(&animOutStream, tss->sequences[i], false);
         animOutStream.close();
      }
   }

   resShape = tss;
   return true;
}

//-----------------------------------------------------------------------------
// Set driven keys: the face controls, kept on the shape so they can be set in Torque

void MayaShapeLoader::generateMorphControls()
{
   using namespace MayaAscii;
   if (!mScene || mScene->drivers.empty() || !shape->hasMorphs())
      return;

   std::map<int, S32> driverMap, curveMap, controlMap;
   // each control's span: where the key curves that read it straight (or through a unit conversion) have keys
   std::map<S32, std::pair<F32, F32> > spans;

   std::function<S32(int)> add = [&](int index) -> S32
   {
      auto known = driverMap.find(index);
      if (known != driverMap.end())
         return known->second;
      const Driver& d = mScene->drivers[(size_t)index];
      TSShape::MorphDriver md;
      md.value = (F32)d.value;
      for (int a : d.args)
      {
         const S32 arg = add(a);
         if (arg < 0)
            return driverMap[index] = -1;
         md.args.push_back(arg);
      }
      for (double w : d.weights)
         md.weights.push_back((F32)w);
      switch (d.kind)
      {
      case Driver::Input:
      {
         auto c = controlMap.find(d.input);
         if (c == controlMap.end())
         {
            const DriverInput& in = mScene->driverInputs[(size_t)d.input];
            TSShape::MorphControl mc;
            mc.name = String::ToString("%s.%s", in.node.c_str(), in.attr.c_str());
            mc.rest = mc.min = mc.max = (F32)in.value;
            shape->morphControls.push_back(mc);
            c = controlMap.emplace(d.input, shape->morphControls.size() - 1).first;
         }
         md.kind = TSShape::MorphDriver::Control;
         md.index = c->second;
         break;
      }
      case Driver::Keyed:
      {
         auto c = curveMap.find(d.curve);
         const Curve& curve = mScene->curves[(size_t)d.curve];
         if (c == curveMap.end())
         {
            // sampled evenly over its keys: exact for the linear keys face rigs mostly use
            TSShape::MorphCurve mc;
            if (!curve.time.empty())
            {
               mc.start = (F32)curve.time.front();
               mc.end = (F32)curve.time.back();
               const S32 n = curve.time.size() > 1 ? 64 : 1;
               for (S32 k = 0; k < n; k++)
                  mc.values.push_back((F32)curve.evaluate(n > 1 ? mc.start + (mc.end - mc.start) * k / (n - 1) : mc.start));
            }
            shape->morphCurves.push_back(mc);
            c = curveMap.emplace(d.curve, shape->morphCurves.size() - 1).first;
         }
         md.kind = TSShape::MorphDriver::Curve;
         md.index = c->second;
         // the control it reads, straight or through a unit conversion: the keys' span is where it acts
         const TSShape::MorphDriver* arg = &shape->morphDrivers[md.args[0]];
         F32 factor = 1.0f;
         if (arg->kind == TSShape::MorphDriver::Scale && arg->value != 0.0f)
         {
            factor = arg->value;
            arg = &shape->morphDrivers[arg->args[0]];
         }
         if (arg->kind == TSShape::MorphDriver::Control && !curve.time.empty())
         {
            const F32 a = (F32)curve.time.front() / factor, b = (F32)curve.time.back() / factor;
            auto& sp = spans.emplace(arg->index, std::make_pair(getMin(a, b), getMax(a, b))).first->second;
            sp.first = getMin(sp.first, getMin(a, b));
            sp.second = getMax(sp.second, getMax(a, b));
         }
         break;
      }
      case Driver::Sum:      md.kind = TSShape::MorphDriver::Sum; break;
      case Driver::Scale:    md.kind = TSShape::MorphDriver::Scale; break;
      default:               md.kind = TSShape::MorphDriver::Constant; break;
      }
      shape->morphDrivers.push_back(md);
      return driverMap[index] = shape->morphDrivers.size() - 1;
   };

   shape->morphDriverOf.setSize(shape->morphNames.size());
   for (S32 i = 0; i < shape->morphDriverOf.size(); i++)
      shape->morphDriverOf[i] = -1;
   bool any = false;
   for (const Mesh& mesh : mScene->meshes)
      for (const MeshPart& part : mesh.parts)
         for (const Morph& mo : part.morphs)
         {
            const S32 morph = shape->findMorph(mo.name.c_str());
            if (mo.driver < 0 || morph < 0 || shape->morphDriverOf[morph] >= 0)
               continue;
            shape->morphDriverOf[morph] = add(mo.driver);
            any |= shape->morphDriverOf[morph] >= 0;
         }
   if (!any)
   {
      shape->clearMorphControls();
      return;
   }
   for (S32 c = 0; c < shape->morphControls.size(); c++)
   {
      TSShape::MorphControl& mc = shape->morphControls[c];
      auto sp = spans.find(c);
      if (sp != spans.end())
      {
         mc.min = getMin(mc.min, sp->second.first);
         mc.max = getMax(mc.max, sp->second.second);
      }
      if (mc.max <= mc.min)
         mc.max = mc.min + 1.0f;
   }
   S32 driven = 0;
   for (S32 d : shape->morphDriverOf)
      driven += d >= 0;
   Con::printf("[MAYA] %d morph controls drive %d morphs", shape->morphControls.size(), driven);
}
