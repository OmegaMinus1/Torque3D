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
#include "ts/tsShapeConstruct.h"

#if !defined(TORQUE_DISABLE_MEMORY_MANAGER)
#ifdef new
#undef new
#endif
#endif
#include "ts/maya/mayaAscii.h"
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
