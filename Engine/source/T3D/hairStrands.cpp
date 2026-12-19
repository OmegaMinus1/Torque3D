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
#include "T3D/hairStrands.h"

#include "console/consoleTypes.h"
#include "core/stream/fileStream.h"
#include "T3D/shapeBase.h"
#include "T3D/tsStatic.h"
#include "ts/tsShapeInstance.h"
#include "ts/tsMesh.h"
#include "platform/threads/parallelFor.h"
#include "console/engineAPI.h"
#include "core/stream/bitStream.h"
#include "gfx/gfxDevice.h"
#include "materials/baseMatInstance.h"
#include "materials/materialDefinition.h"
#include "materials/materialManager.h"
#include "math/mathIO.h"
#include "math/mRandom.h"
#include "renderInstance/renderPassManager.h"
#include "scene/sceneRenderState.h"
#include "materials/shaderData.h"
#include "console/simBase.h"
#include "platform/profiler.h"
#include "T3D/fx/particleEmitter.h"
#include "sim/netConnection.h"
#include <algorithm>

IMPLEMENT_CO_NETOBJECT_V1(HairStrands);

bool HairStrands::smGpuSkinning = true;
F32 HairStrands::smWindRate = 30.0f;

GFXImplementVertexFormat( GFXVertexHair )
{
   addElement( "POSITION", GFXDeclType_Float3 );
   addElement( "NORMAL", GFXDeclType_Float3 );
   addElement( "COLOR", GFXDeclType_Color );
   addElement( "TANGENT", GFXDeclType_Float3 );
   addElement( "HAIROFFSET", GFXDeclType_Float4, 0 );
}

ConsoleDocClass(HairStrands,
   "@brief Strands of hair: a ball of fur grown from a seed, or strands read from a .hair file.\n\n"
   "The ray traced views and the path tracer see each strand as round segments that taper from root to "
   "tip (triangle ribbons on every device; the device's curves where it has them and "
   "$pref::Video::RT::hairCurves asks). Raster views draw each segment as two crossed ribbons (rasterLines "
   "for one-pixel lines), shaded as fibres in the deferred lights, see-through where the file says so, and "
   "far hair with fewer strands (rasterLod).\n\n"
   "Mount it on a shape (%shape.mountObject(%hair, 0)) and set attachNode to one of the shape's nodes to "
   "have it follow that node as the shape animates; mountPos and mountRot place it in the node's space.\n\n"
   "@ingroup enviroMisc\n");

HairStrands::HairStrands()
{
   mNetFlags.set(Ghostable | ScopeAlways);
   mTypeMask |= StaticObjectType | StaticShapeObjectType;

   mStrandCount = 6000;
   mSegments = 10;
   mBallRadius = 0.25f;
   mLength = 0.2f;
   mLengthJitter = 0.3f;
   mRootRadius = 0.0012f;
   mTipRadius = 0.0003f;
   mDroop = 1.5f;
   mCurl = 0.15f;
   mSeed = 1;
   mHairFile = StringTable->EmptyString();
   mFileScale = 1.0f;
   mFileYUp = false;
   mAttachNode = StringTable->EmptyString();
   mSkinned = false;
   mMatColored = false;
   mBendWithSkin = false;
   mSkinBend = false;
   mSkinShape = NULL;
   mSkinVersion = 0;
   mLinePose = 0;
   mRasterLines = false;
   mRasterLod = true;
   mLineLod = true;
   mWindScale = 1.0f;
   mGpuRigid = false;
   mRigidVersion = U32_MAX;
   mWindMaxWeight = 0.0f;
   mWindVersion = U32_MAX;
   mWindBaseBox = Box3F::Invalid;
   mWindSmoothed.zero();
   mWindTime = 0.0f;
   mWindSinceStep = 0.0f;
   mWindOn = false;
   mWindSeenMs = 0;
   mGpuWindA.set(0.0f, 0.0f, 0.0f, 0.0f);
   mGpuWindB.set(0.0f, 0.0f, 0.0f, 0.0f);
   mRibbonVersion = U32_MAX;
   mRibbonPose = U32_MAX;
   mLineRibbons = false;
   mGpuSkin = false;
   mGpuStrandIndexOffset = mGpuStrandOffset = 0;
   mGpuPose = mGpuRasterPose = 0;
   mLineGpu = false;
   mGpuConstsShader = NULL;
   mGpuCenter.zero();
   mHairColor.set(0.30f, 0.17f, 0.08f, 1.0f);
   mRoughness = 0.3f;
   mAzimuthalRoughness = 0.3f;
   mDirty = true;
   mMaterial = NULL;
   mMatInst = NULL;
}

HairStrands::~HairStrands()
{
}

void HairStrands::initPersistFields()
{
   docsURL;
   Con::addVariable("$pref::HairStrands::gpuSkinning", TypeBool, &smGpuSkinning,
                    "Skinned hair moves in a compute shader where the device reaches buffers by address (Vulkan); "
                    "off, or elsewhere, on the CPU. Takes effect as hair next binds to its shape.\n"
                    "@ingroup Rendering");
   Con::addVariable("$pref::HairStrands::windRate", TypeF32, &smWindRate,
                    "The most times a second the wind moves hair (each a new pose for the raster and the ray traced "
                    "views); 0, every frame. Its sway is slow: 30 (the default) looks the same for less work.\n"
                    "@ingroup Rendering");
   addGroup("Strands");
   addField("strandCount", TypeS32, Offset(mStrandCount, HairStrands), "Strands on the ball.");
   addField("segments", TypeS32, Offset(mSegments, HairStrands), "Segments per strand.");
   addField("ballRadius", TypeF32, Offset(mBallRadius, HairStrands), "Radius of the ball they grow from (metres).");
   addField("length", TypeF32, Offset(mLength, HairStrands), "Strand length (metres).");
   addField("lengthJitter", TypeF32, Offset(mLengthJitter, HairStrands), "0-1: strands up to this much shorter.");
   addField("rootRadius", TypeF32, Offset(mRootRadius, HairStrands), "Strand radius at the root (metres).");
   addField("tipRadius", TypeF32, Offset(mTipRadius, HairStrands), "Strand radius at the tip (metres).");
   addField("droop", TypeF32, Offset(mDroop, HairStrands), "How far gravity bends the strands.");
   addField("curl", TypeF32, Offset(mCurl, HairStrands), "Random turn per segment (radians).");
   addField("seed", TypeS32, Offset(mSeed, HairStrands), "Seed of the random layout.");
   addField("hairFile", TypeFilename, Offset(mHairFile, HairStrands),
            "A .hair file (Cem Yuksel's format) to read the strands from in place of the ball. Its thickness "
            "is taken as each point's diameter; points with none take its default, or rootRadius.");
   addField("fileScale", TypeF32, Offset(mFileScale, HairStrands), "The file's units in metres (0.01: centimetres).");
   addField("fileYUp", TypeBool, Offset(mFileYUp, HairStrands), "The file's y axis is up (most are z up or y up).");
   endGroup("Strands");
   addGroup("Attach");
   addField("attachNode", TypeString, Offset(mAttachNode, HairStrands),
            "Mounted on a shape: the shape's node (bone) to follow as it animates, e.g. \"Head\". Empty: the "
            "mount point the mount node names.");
   addField("skinned", TypeBool, Offset(mSkinned, HairStrands),
            "Mounted on a skinned shape: the strands bend with its skin. Each takes the bone weights of the skin "
            "vertex nearest its root; the strands are placed in the shape's space (by mountPos and mountRot) as "
            "it stands at bind. attachNode is then unused.");
   addField("bendWithSkin", TypeBool, Offset(mBendWithSkin, HairStrands),
            "Skinned: each strand's tip takes the bone weights of the skin vertex nearest it too, and its points "
            "blend from the root's bones to the tip's along it, so strands that reach across a joint bend with "
            "it. Off, each strand moves as one, by its root's bones.");
   endGroup("Attach");
   addGroup("Wind");
   addField("windScale", TypeF32, Offset(mWindScale, HairStrands),
            "How far the level's wind (its global ForestWindEmitter, as particles and trees take it) moves the "
            "strands: 1 about a quarter of a strand's length at the tip in a strong wind, with a flutter of "
            "each strand's own; roots stay put. 0: the wind leaves them be.");
   endGroup("Wind");
   addGroup("Look");
   addField("hairColor", TypeColorF, Offset(mHairColor, HairStrands), "Colour of the strands.");
   addField("rasterLines", TypeBool, Offset(mRasterLines, HairStrands),
            "The raster draws the strands as one-pixel lines. Off (the default) it draws them with their width, "
            "as the ray traced views trace them: two crossed ribbons a segment.");
   addField("rasterLod", TypeBool, Offset(mRasterLod, HairStrands),
            "Ribbons whose strands are under a pixel wide on screen (or in a shadow map) draw a share of their "
            "strands, as much as a pixel holds of them, each strand drawn covering that much more of its pixels, "
            "so the hair looks the same for fewer pixels' work. Decided a strand at a time in the vertex shader, "
            "by the hair's distance and the strand's root width; in the camera's view the strands it would drop "
            "aren't drawn at all.");
   addField("roughness", TypeF32, Offset(mRoughness, HairStrands),
            "0-1: longitudinal roughness, how far highlights spread along the strands.");
   addField("azimuthalRoughness", TypeF32, Offset(mAzimuthalRoughness, HairStrands),
            "0-1: azimuthal roughness, how far light spreads around each strand (low: sharp glints, high: soft).");
   endGroup("Look");
   Parent::initPersistFields();
}

bool HairStrands::onAdd()
{
   if (!Parent::onAdd())
      return false;
   _updateBox();
   if (isClientObject())
      _updateMaterial();
   addToScene();
   return true;
}

void HairStrands::onRemove()
{
   SAFE_DELETE(mMatInst);
   if (mMaterial)
   {
      mMaterial->deleteObject();
      mMaterial = NULL;
   }
   removeFromScene();
   Parent::onRemove();
}

void HairStrands::inspectPostApply()
{
   Parent::inspectPostApply();
   setMaskBits(TransformMask | StrandsMask);
}

void HairStrands::setTransform(const MatrixF& mat)
{
   Parent::setTransform(mat);
   setMaskBits(TransformMask);
}

void HairStrands::setScale(const VectorF& scale)
{
   Parent::setScale(scale);
   setMaskBits(TransformMask);
}

U32 HairStrands::packUpdate(NetConnection* conn, U32 mask, BitStream* stream)
{
   U32 retMask = Parent::packUpdate(conn, mask, stream);
   if (stream->writeFlag(mask & TransformMask))
   {
      mathWrite(*stream, getTransform());
      mathWrite(*stream, getScale());
   }
   if (stream->writeFlag(mask & StrandsMask))
   {
      stream->write(mStrandCount);
      stream->write(mSegments);
      stream->write(mBallRadius);
      stream->write(mLength);
      stream->write(mLengthJitter);
      stream->write(mRootRadius);
      stream->write(mTipRadius);
      stream->write(mDroop);
      stream->write(mCurl);
      stream->write(mSeed);
      stream->writeString(mHairFile);
      stream->write(mFileScale);
      stream->writeFlag(mFileYUp);
      stream->writeString(mAttachNode);
      stream->writeFlag(mSkinned);
      stream->writeFlag(mBendWithSkin);
      stream->writeFlag(mRasterLines);
      stream->writeFlag(mRasterLod);
      stream->write(mHairColor.red);
      stream->write(mHairColor.green);
      stream->write(mHairColor.blue);
      stream->write(mRoughness);
      stream->write(mAzimuthalRoughness);
      stream->write(mWindScale);
   }
   return retMask;
}

void HairStrands::unpackUpdate(NetConnection* conn, BitStream* stream)
{
   Parent::unpackUpdate(conn, stream);
   if (stream->readFlag())
   {
      MatrixF mat;
      VectorF scale;
      mathRead(*stream, &mat);
      mathRead(*stream, &scale);
      Parent::setScale(scale);
      Parent::setTransform(mat);
   }
   if (stream->readFlag())
   {
      stream->read(&mStrandCount);
      stream->read(&mSegments);
      stream->read(&mBallRadius);
      stream->read(&mLength);
      stream->read(&mLengthJitter);
      stream->read(&mRootRadius);
      stream->read(&mTipRadius);
      stream->read(&mDroop);
      stream->read(&mCurl);
      stream->read(&mSeed);
      mHairFile = stream->readSTString();
      stream->read(&mFileScale);
      mFileYUp = stream->readFlag();
      mAttachNode = stream->readSTString();
      mSkinned = stream->readFlag();
      mBendWithSkin = stream->readFlag();
      mRasterLines = stream->readFlag();
      mRasterLod = stream->readFlag();
      stream->read(&mHairColor.red);
      stream->read(&mHairColor.green);
      stream->read(&mHairColor.blue);
      stream->read(&mRoughness);
      stream->read(&mAzimuthalRoughness);
      // Demos recorded before hair took the wind have none.
      if (!conn->demoLacks("HairWind"))
         stream->read(&mWindScale);
      mDirty = true;
      _updateBox();
      if (isProperlyAdded())
         _updateMaterial();
   }
}

void HairStrands::_updateBox()
{
   if (mHairFile && mHairFile[0])
   {
      // The file's own extent, read now.
      const Curves& curves = getCurves();
      Box3F box(Point3F::Zero, Point3F::Zero);
      if (!curves.points.empty())
      {
         box.minExtents = box.maxExtents = curves.points[0];
         for (U32 i = 1; i < curves.points.size(); i++)
            box.extend(curves.points[i]);
         F32 r = 0.0f;
         for (U32 i = 0; i < curves.radii.size(); i++)
            r = getMax(r, curves.radii[i]);
         box.minExtents -= Point3F(r, r, r);
         box.maxExtents += Point3F(r, r, r);
      }
      mObjBox = box;
      mWindBaseBox = box;
      resetWorldBox();
      resetRenderWorldBox();
      return;
   }
   const F32 r = getMax(mBallRadius, 0.0f) + getMax(mLength, 0.0f) + getMax(mRootRadius, mTipRadius);
   mObjBox.set(Point3F(-r, -r, -r), Point3F(r, r, r));
   mWindBaseBox = mObjBox;
   resetWorldBox();
   resetRenderWorldBox();
}

void HairStrands::_generate()
{
   mDirty = false;
   mCurves.points.clear();
   mCurves.radii.clear();
   mCurves.colors.clear();
   mCurves.transparency.clear();
   mCurves.segments.clear();
   mCurves.version++;
   mLineVerts = NULL;
   mLineIndices = NULL;

   if (mHairFile && mHairFile[0])
   {
      if (!_loadFile())
      {
         mCurves.points.clear();
         mCurves.radii.clear();
         mCurves.colors.clear();
         mCurves.transparency.clear();
         mCurves.segments.clear();
      }
      return;
   }

   const S32 strands = mClamp(mStrandCount, 0, 1000000);
   const S32 segments = mClamp(mSegments, 1, 64);
   if (!strands || mLength <= 0.0f)
      return;
   mCurves.points.reserve(strands * (segments + 1));
   mCurves.radii.reserve(strands * (segments + 1));
   mCurves.segments.reserve(strands * segments);

   MRandomLCG rand(mSeed);
   for (S32 s = 0; s < strands; s++)
   {
      // A root spread evenly over the ball, growing out along its normal.
      const F32 z = 1.0f - 2.0f * rand.randF();
      const F32 phi = M_2PI_F * rand.randF();
      const F32 rxy = mSqrt(getMax(1.0f - z * z, 0.0f));
      Point3F dir(rxy * mCos(phi), rxy * mSin(phi), z);
      Point3F p = dir * mBallRadius;
      const F32 length = mLength * (1.0f - mClampF(mLengthJitter, 0.0f, 1.0f) * rand.randF());
      const F32 step = length / segments;

      const U32 first = mCurves.points.size();
      for (S32 k = 0; k <= segments; k++)
      {
         const F32 t = (F32)k / segments;
         mCurves.points.push_back(p);
         mCurves.radii.push_back(mRootRadius + (mTipRadius - mRootRadius) * t);
         if (k < segments)
            mCurves.segments.push_back(first + k);
         // Gravity pulls the next segment down, and a random turn curls it.
         Point3F turn(rand.randF() * 2.0f - 1.0f, rand.randF() * 2.0f - 1.0f, rand.randF() * 2.0f - 1.0f);
         dir += turn * mCurl + Point3F(0.0f, 0.0f, -mDroop * step);
         dir.normalizeSafe();
         p += dir * step;
      }
   }
}

// Cem Yuksel's .hair format: a 128-byte header, then the arrays its bits
// name, each in this order: segments a strand (U16), points (3 F32),
// thickness, transparency (F32 a point), colours (3 F32 a point).
namespace
{
   enum
   {
      HairHasSegments = BIT(0),
      HairHasPoints = BIT(1),
      HairHasThickness = BIT(2),
      HairHasTransparency = BIT(3),
      HairHasColors = BIT(4),
   };
   struct HairFileHeader
   {
      char signature[4];
      U32 strands;
      U32 points;
      U32 arrays;
      U32 defaultSegments;
      F32 defaultThickness;
      F32 defaultTransparency;
      F32 defaultColor[3];
      char info[88];
   };
}

bool HairStrands::_loadFile()
{
   FileStream* stream = FileStream::createAndOpen(mHairFile, Torque::FS::File::Read);
   if (!stream)
   {
      Con::errorf("HairStrands: can't open %s", mHairFile);
      return false;
   }
   HairFileHeader header;
   bool ok = stream->read(sizeof(header), &header) && dStrncmp(header.signature, "HAIR", 4) == 0 &&
             (header.arrays & HairHasPoints) && header.points > 0 && header.strands > 0 &&
             header.points <= 64000000 && header.strands <= 16000000;
   Vector<U16> segs;
   Vector<F32> pts, thick, colors;
   if (ok && (header.arrays & HairHasSegments))
   {
      segs.setSize(header.strands);
      ok = stream->read(header.strands * sizeof(U16), segs.address());
   }
   if (ok)
   {
      pts.setSize(header.points * 3);
      ok = stream->read(header.points * 3 * sizeof(F32), pts.address());
   }
   if (ok && (header.arrays & HairHasThickness))
   {
      thick.setSize(header.points);
      ok = stream->read(header.points * sizeof(F32), thick.address());
   }
   Vector<F32> transparency;
   if (ok && (header.arrays & HairHasTransparency))
   {
      transparency.setSize(header.points);
      ok = stream->read(header.points * sizeof(F32), transparency.address());
   }
   if (ok && (header.arrays & HairHasColors))
   {
      colors.setSize(header.points * 3);
      ok = stream->read(header.points * 3 * sizeof(F32), colors.address());
   }
   delete stream;
   if (!ok)
   {
      Con::errorf("HairStrands: %s isn't a .hair file this can read", mHairFile);
      return false;
   }

   // Each strand's points follow on: segments + 1 of them.
   U32 total = 0;
   for (U32 s = 0; s < header.strands; s++)
      total += (segs.empty() ? header.defaultSegments : segs[s]) + 1;
   if (total != header.points)
   {
      Con::errorf("HairStrands: %s: its strands have %u points, it holds %u", mHairFile, total, header.points);
      return false;
   }
   const F32 scale = mFileScale > 0.0f ? mFileScale : 1.0f;
   const F32 defaultRadius = header.defaultThickness > 0.0f ? header.defaultThickness * 0.5f * scale : mRootRadius;
   mCurves.points.setSize(header.points);
   mCurves.radii.setSize(header.points);
   for (U32 i = 0; i < header.points; i++)
   {
      const Point3F p(pts[i * 3], pts[i * 3 + 1], pts[i * 3 + 2]);
      // Y up turns to z up (and y forward), keeping its handedness.
      mCurves.points[i] = (mFileYUp ? Point3F(p.x, -p.z, p.y) : p) * scale;
      mCurves.radii[i] = thick.empty() ? defaultRadius : getMax(thick[i] * 0.5f * scale, 1e-6f);
   }
   // Colours, as hairColor takes them (linear, 0-1).
   if (!colors.empty())
   {
      mCurves.colors.setSize(header.points);
      for (U32 i = 0; i < header.points; i++)
         mCurves.colors[i].set(mClampF(colors[i * 3], 0.0f, 1.0f), mClampF(colors[i * 3 + 1], 0.0f, 1.0f),
                               mClampF(colors[i * 3 + 2], 0.0f, 1.0f), 1.0f);
   }
   // Transparency, 0 opaque: the file's a point, or its default throughout.
   if (!transparency.empty() || header.defaultTransparency > 0.0f)
   {
      mCurves.transparency.setSize(header.points);
      for (U32 i = 0; i < header.points; i++)
         mCurves.transparency[i] = mClampF(transparency.empty() ? header.defaultTransparency : transparency[i], 0.0f, 1.0f);
   }
   mCurves.segments.reserve(header.points - header.strands);
   U32 first = 0;
   for (U32 s = 0; s < header.strands; s++)
   {
      const U32 n = segs.empty() ? header.defaultSegments : segs[s];
      for (U32 k = 0; k < n; k++)
         mCurves.segments.push_back(first + k);
      first += n + 1;
   }
   return true;
}

bool HairStrands::writeHairFile(const char* path)
{
   const Curves& curves = getCurves();
   if (curves.segments.empty())
      return false;
   // Strands: runs of segments whose points follow on.
   Vector<U16> segs;
   Vector<U32> firsts;
   for (U32 i = 0; i < curves.segments.size(); i++)
   {
      if (i == 0 || curves.segments[i] != curves.segments[i - 1] + 1)
      {
         segs.push_back(0);
         firsts.push_back(curves.segments[i]);
      }
      segs.last()++;
   }
   Vector<F32> pts, thick, colors, transparency;
   const bool hasColors = curves.colors.size() == curves.points.size();
   const bool hasTransparency = curves.isTransparent();
   for (U32 s = 0; s < segs.size(); s++)
      for (U32 k = 0; k <= segs[s]; k++)
      {
         const U32 i = firsts[s] + k;
         if (hasColors)
         {
            colors.push_back(curves.colors[i].red);
            colors.push_back(curves.colors[i].green);
            colors.push_back(curves.colors[i].blue);
         }
         pts.push_back(curves.points[i].x);
         pts.push_back(curves.points[i].y);
         pts.push_back(curves.points[i].z);
         thick.push_back(curves.radii[i] * 2.0f);
         if (hasTransparency)
            transparency.push_back(curves.transparency[i]);
      }
   HairFileHeader header;
   dMemset(&header, 0, sizeof(header));
   dMemcpy(header.signature, "HAIR", 4);
   header.strands = segs.size();
   header.points = thick.size();
   header.arrays = HairHasSegments | HairHasPoints | HairHasThickness | (hasColors ? HairHasColors : 0) |
                   (hasTransparency ? HairHasTransparency : 0);
   header.defaultThickness = mRootRadius * 2.0f;
   header.defaultTransparency = 0.0f;
   header.defaultColor[0] = mHairColor.red;
   header.defaultColor[1] = mHairColor.green;
   header.defaultColor[2] = mHairColor.blue;
   dStrncpy(header.info, "Torque3D HairStrands", sizeof(header.info) - 1);
   FileStream* stream = FileStream::createAndOpen(path, Torque::FS::File::Write);
   if (!stream)
      return false;
   bool ok = stream->write(sizeof(header), &header) && stream->write(segs.size() * sizeof(U16), segs.address()) &&
             stream->write(pts.size() * sizeof(F32), pts.address()) &&
             stream->write(thick.size() * sizeof(F32), thick.address()) &&
             (!hasTransparency || stream->write(transparency.size() * sizeof(F32), transparency.address())) &&
             (!hasColors || stream->write(colors.size() * sizeof(F32), colors.address()));
   delete stream;
   return ok;
}

void HairStrands::advanceTime(F32 timeDelta)
{
   // Once a frame, before the ray traced scene gathers (and the shapes
   // pose again as they draw): the pose its skinned shapes take too.
   if (!isClientObject())
      return;
   if (!isMounted())
   {
      _applyWind(timeDelta);
      return;
   }
   SceneObject* mount = getObjectMount();
   TSShapeInstance* shape = NULL;
   if (ShapeBase* sb = dynamic_cast<ShapeBase*>(mount))
      shape = sb->getShapeInstance();
   else if (TSStatic* ts = dynamic_cast<TSStatic*>(mount))
      shape = ts->getShapeInstance();
   if (mSkinned && shape && _bindSkin(shape))
      _skin(shape, mount);
   else
      _followMount();
   _applyWind(timeDelta);
}

bool HairStrands::_bindSkin(TSShapeInstance* si)
{
   const Curves& curves = getCurves();
   const TSShape* shape = si->getShape();
   if (curves.segments.empty() || si->mNodeTransforms.empty())
      return false;
   if (mSkinShape == shape && mSkinVersion == curves.version && mSkinBend == mBendWithSkin && !mStrandSkin.empty())
      return true;
   mSkinShape = shape;
   mSkinVersion = curves.version;
   mSkinBend = mBendWithSkin;
   mSkinBones.clear();
   mStrandSkin.clear();
   mRestPoints.clear();
   mLastBones.clear();

   // The skins' vertices at bind (each object's finest mesh), and their weights.
   struct SkinVert
   {
      const TSSkinMesh* mesh;
      const TSSkinMesh::BatchData::BatchedVertex* op;
   };
   Vector<SkinVert> verts;
   for (S32 o = 0; o < shape->objects.size(); o++)
   {
      const TSShape::Object& obj = shape->objects[o];
      if (obj.numMeshes <= 0)
         continue;
      TSMesh* mesh = shape->meshes[obj.startMeshIndex];
      if (!mesh || mesh->getMeshType() != TSMesh::SkinMeshType)
         continue;
      TSSkinMesh* skin = static_cast<TSSkinMesh*>(mesh);
      skin->createSkinBatchData();
      for (S32 v = 0; v < skin->batchData.vertexBatchOperations.size(); v++)
      {
         const TSSkinMesh::BatchData::BatchedVertex& op = skin->batchData.vertexBatchOperations[v];
         if (op.vertexIndex >= 0 && op.vertexIndex < skin->batchData.initialVerts.size() && op.transformCount > 0)
            verts.push_back({ skin, &op });
      }
   }
   if (verts.empty())
   {
      Con::warnf("HairStrands %d: skinned, but its mount has no skin", getId());
      return false;
   }

   // The skins' vertices are kept in their meshes' own space (before the
   // shape's axis turn, say); the bones take them to the shape's. Where
   // they stand in it at rest, posed by the shape's default transforms.
   Vector<Point3F> restVerts;
   restVerts.setSize(verts.size());
   for (S32 v = 0; v < verts.size(); v++)
   {
      const TSSkinMesh::BatchData& bd = verts[v].mesh->batchData;
      const TSSkinMesh::BatchData::BatchedVertex& op = *verts[v].op;
      const Point3F& src = bd.initialVerts[op.vertexIndex];
      Point3F sum(0, 0, 0);
      F32 total = 0.0f;
      for (S32 t = 0; t < op.transformCount; t++)
      {
         const S32 ti = op.transform[t].transformIndex;
         if (ti < 0 || ti >= bd.nodeIndex.size())
            continue;
         MatrixF m;
         shape->getNodeWorldTransform(bd.nodeIndex[ti], &m);
         m.mul(bd.initialTransforms[ti]);
         Point3F p;
         m.mulP(src, &p);
         sum += p * op.transform[t].weight;
         total += op.transform[t].weight;
      }
      restVerts[v] = total > 0.0f ? sum / total : src;
   }

   // The strands in the shape's space, at rest (without the wind).
   const Vector<Point3F>& resting = _restingPoints();
   mRestPoints.setSize(curves.points.size());
   for (U32 i = 0; i < curves.points.size(); i++)
      mMount.xfm.mulP(resting[i], &mRestPoints[i]);
   // The wind's share of each, by its way along its strand there.
   _windWeights(mRestPoints);
   mWindBase.clear();
   mWindVersion = U32_MAX;
   mGpuRigid = false;

   // Strands: runs of segments whose points follow on.
   for (U32 i = 0; i < curves.segments.size(); i++)
   {
      if (i == 0 || curves.segments[i] != curves.segments[i - 1] + 1)
      {
         StrandSkin st;
         dMemset(&st, 0, sizeof(st));
         st.first = curves.segments[i];
         st.count = 1;
         mStrandSkin.push_back(st);
      }
      mStrandSkin.last().count++;
   }

   // The nearest skin vertex to each root (and with bendWithSkin, tip).
   const bool bend = mBendWithSkin;
   Vector<S32> nearest, nearestTip;
   nearest.setSize(mStrandSkin.size());
   nearestTip.setSize(bend ? mStrandSkin.size() : 0);
   parallelFor(0, mStrandSkin.size() - 1, [&](S32 from, S32 to)
   {
      for (S32 s = from; s <= to; s++)
      {
         for (U32 end = 0; end < (bend ? 2u : 1u); end++)
         {
            const StrandSkin& st = mStrandSkin[s];
            const Point3F& at = mRestPoints[end ? st.first + st.count - 1 : st.first];
            F32 best = F32_MAX;
            S32 bestV = 0;
            for (S32 v = 0; v < verts.size(); v++)
            {
               const F32 d = (restVerts[v] - at).lenSquared();
               if (d < best)
               {
                  best = d;
                  bestV = v;
               }
            }
            (end ? nearestTip : nearest)[s] = bestV;
         }
      }
   }, 64);

   // A skin vertex's four heaviest bones, by node (shared by all the skins).
   auto takeBones = [&](const SkinVert& sv, U32& count, U16* bone, F32* weight)
   {
      const TSSkinMesh::BatchData::BatchedVertex& op = *sv.op;
      const TSSkinMesh::BatchData& bd = sv.mesh->batchData;
      count = 0;
      for (S32 t = 0; t < op.transformCount; t++)
      {
         const S32 ti = op.transform[t].transformIndex;
         const F32 w = op.transform[t].weight;
         if (ti < 0 || ti >= bd.nodeIndex.size() || w <= 0.0f)
            continue;
         // Lightest out when full.
         U32 slot = count;
         if (count == 4)
         {
            slot = 0;
            for (U32 k = 1; k < 4; k++)
               if (weight[k] < weight[slot])
                  slot = k;
            if (weight[slot] >= w)
               continue;
         }
         else
            count++;
         const S32 node = bd.nodeIndex[ti];
         U32 b = 0;
         while (b < mSkinBones.size() && mSkinBones[b].node != node)
            b++;
         if (b == mSkinBones.size())
            mSkinBones.push_back({ node, bd.initialTransforms[ti] });
         bone[slot] = (U16)b;
         weight[slot] = w;
      }
      F32 total = 0.0f;
      for (U32 k = 0; k < count; k++)
         total += weight[k];
      for (U32 k = 0; k < count; k++)
         weight[k] = total > 0.0f ? weight[k] / total : 1.0f / count;
   };
   for (U32 s = 0; s < mStrandSkin.size(); s++)
   {
      StrandSkin& st = mStrandSkin[s];
      takeBones(verts[nearest[s]], st.bones, st.bone, st.weight);
      if (bend)
         takeBones(verts[nearestTip[s]], st.tipBones, st.tipBone, st.tipWeight);
   }

   // Each point's way along its strand, by length: its blend goes from the
   // root's bones (0) to the tip's (1).
   mPointT.setSize(mRestPoints.size());
   dMemset(mPointT.address(), 0, mPointT.memSize());
   if (bend)
      for (U32 s = 0; s < mStrandSkin.size(); s++)
      {
         const StrandSkin& st = mStrandSkin[s];
         F32 length = 0.0f;
         for (U32 i = st.first + 1; i < st.first + st.count; i++)
         {
            length += (mRestPoints[i] - mRestPoints[i - 1]).len();
            mPointT[i] = length;
         }
         for (U32 i = st.first; i < st.first + st.count; i++)
            mPointT[i] = length > 0.0f ? mPointT[i] / length : 0.0f;
      }

   // Skinned on the GPU: the ribbons, built here at rest where the strands
   // stand, go into the skin's space with their points.
   const bool gpu = _gpuSkinUsable();
   Vector<Point3F> corners;
   if (gpu)
   {
      Curves rest;
      rest.points = mRestPoints;
      rest.radii = curves.radii;
      rest.segments = curves.segments;
      Vector<U32> indices;
      buildRibbons(rest, corners, indices);
   }

   // Each point in its skin's own space: undone by its blend of bones at
   // rest, so its pose's blend puts it back where the skin went.
   Vector<MatrixF> restBones;
   restBones.setSize(mSkinBones.size());
   for (U32 b = 0; b < mSkinBones.size(); b++)
   {
      shape->getNodeWorldTransform(mSkinBones[b].node, &restBones[b]);
      restBones[b].mul(mSkinBones[b].invBind);
   }
   parallelFor(0, mStrandSkin.size() - 1, [&](S32 from, S32 to)
   {
      for (S32 s = from; s <= to; s++)
      {
         const StrandSkin& st = mStrandSkin[s];
         MatrixF toSkin;
         for (U32 i = st.first; i < st.first + st.count; i++)
         {
            // Without a tip blend the strand's points share one.
            if (i == st.first || st.tipBones)
            {
               F32 m[16];
               blendStrand(st, mPointT[i], restBones, m);
               dMemcpy((F32*)toSkin, m, sizeof(m));
               if (!toSkin.fullInverse())
                  toSkin.identity();
            }
            toSkin.mulP(mRestPoints[i]);
            if (gpu && corners.size() == mRestPoints.size() * 4)
               for (U32 k = 0; k < 4; k++)
                  toSkin.mulP(corners[i * 4 + k]);
         }
      }
   }, 16);
   mGpuSkin = gpu && _initGpuSkin(corners);
   Con::printf("HairStrands %d: skinned %u strands to %u bones over %u skin vertices, on the %s", getId(),
               mStrandSkin.size(), mSkinBones.size(), verts.size(), mGpuSkin ? "GPU" : "CPU");
   return true;
}

void HairStrands::blendStrand(const StrandSkin& st, F32 t, const Vector<MatrixF>& mats, F32 out[16])
{
   dMemset(out, 0, 16 * sizeof(F32));
   const F32 rootShare = st.tipBones ? 1.0f - t : 1.0f;
   for (U32 k = 0; k < st.bones; k++)
   {
      const F32* src = mats[st.bone[k]];
      const F32 w = st.weight[k] * rootShare;
      for (U32 e = 0; e < 16; e++)
         out[e] += src[e] * w;
   }
   if (!st.tipBones || t <= 0.0f)
      return;
   for (U32 k = 0; k < st.tipBones; k++)
   {
      const F32* src = mats[st.tipBone[k]];
      const F32 w = st.tipWeight[k] * t;
      for (U32 e = 0; e < 16; e++)
         out[e] += src[e] * w;
   }
}

void HairStrands::_skin(TSShapeInstance* si, SceneObject* mount)
{
   // The bones as posed, from bind.
   static Vector<MatrixF> mats;
   mats.setSize(mSkinBones.size());
   for (U32 b = 0; b < mSkinBones.size(); b++)
   {
      const S32 node = mSkinBones[b].node;
      if (node >= 0 && node < si->mNodeTransforms.size())
         mats[b].mul(si->mNodeTransforms[node], mSkinBones[b].invBind);
      else
         mats[b].identity();
   }
   const Point3F scale = mount->getScale();
   // Posed as last time: the strands stand as they are.
   const MatrixF& world = mount->getRenderTransform();
   bool same = mats.size() == mLastBones.size() && mLastScale == scale;
   for (U32 b = 0; same && b < mats.size(); b++)
      for (U32 e = 0; same && e < 16; e++)
         same = ((const F32*)mats[b])[e] == ((const F32*)mLastBones[b])[e];
   if (same)
   {
      bool moved = false;
      for (U32 e = 0; !moved && e < 16; e++)
         moved = ((const F32*)world)[e] != ((const F32*)getRenderTransform())[e];
      if (moved)
      {
         Parent::setTransform(world);
         setRenderTransform(world);
      }
      return;
   }
   mLastBones = mats;
   mLastScale = scale;
   if (mGpuSkin)
   {
      // The bones (scaled) for the compute shader, which moves the strands
      // as it is asked for them (getGpuSkin, the raster); the box holds
      // every bone's move of the rest box, which holds any blend of them.
      mGpuBones.setSize(mats.size() * 12);
      Box3F box;
      // Where the raster's normals face out of: the rest middle, moved as
      // the strands move on the whole (as the CPU's, the posed middle).
      mGpuCenter.zero();
      const Point3F restMiddle = mGpuRestBox.getCenter();
      for (U32 b = 0; b < mats.size(); b++)
      {
         MatrixF m = mats[b];
         F32* r = m;
         for (U32 row = 0; row < 3; row++)
            for (U32 c = 0; c < 4; c++)
               r[row * 4 + c] *= scale[row];
         dMemcpy(mGpuBones.address() + b * 12, r, 12 * sizeof(F32));
         Point3F middle;
         m.mulP(restMiddle, &middle);
         mGpuCenter += middle * (b < mGpuBoneShare.size() ? mGpuBoneShare[b] : 0.0f);
         Box3F moved = mGpuRestBox;
         m.mul(moved);
         if (b == 0)
            box = moved;
         else
         {
            box.extend(moved.minExtents);
            box.extend(moved.maxExtents);
         }
      }
      mCurves.pose++;
      if (mCurves.pose == 0)
         mCurves.pose = 1;
      mObjBox = box;
      mWindBaseBox = box;
      Parent::setTransform(world);
      setRenderTransform(world);
      return;
   }
   Vector<Point3F>& out = mCurves.points;
   parallelFor(0, mStrandSkin.size() - 1, [&](S32 from, S32 to)
   {
      for (S32 s = from; s <= to; s++)
      {
         const StrandSkin& st = mStrandSkin[s];
         // A strand moves as one, by its root's blend of bones, or each
         // point by its way from the root's to the tip's.
         MatrixF blend;
         for (U32 i = st.first; i < st.first + st.count; i++)
         {
            if (i == st.first || st.tipBones)
            {
               F32 m[16];
               blendStrand(st, mPointT[i], mats, m);
               dMemcpy((F32*)blend, m, sizeof(m));
            }
            Point3F p;
            blend.mulP(mRestPoints[i], &p);
            p.convolve(scale);
            out[i] = p;
         }
      }
   }, 16);
   mCurves.pose++;
   if (mCurves.pose == 0)
      mCurves.pose = 1;

   // Its box, as it stands.
   Box3F box(out[0], out[0]);
   F32 r = 0.0f;
   for (U32 i = 1; i < out.size(); i++)
      box.extend(out[i]);
   for (U32 i = 0; i < mCurves.radii.size(); i++)
      r = getMax(r, mCurves.radii[i]);
   box.minExtents -= Point3F(r, r, r);
   box.maxExtents += Point3F(r, r, r);
   mObjBox = box;
   mWindBaseBox = box;
   // The wind moves them from here.
   if (mWindScale > 0.0f)
      mWindBase = out;
   Parent::setTransform(world);
   setRenderTransform(world);
}

void HairStrands::_followMount()
{
   SceneObject* mount = getObjectMount();
   if (!mount)
      return;
   TSShapeInstance* shape = NULL;
   if (ShapeBase* sb = dynamic_cast<ShapeBase*>(mount))
      shape = sb->getShapeInstance();
   else if (TSStatic* ts = dynamic_cast<TSStatic*>(mount))
      shape = ts->getShapeInstance();
   MatrixF world;
   S32 node = -1;
   if (shape && mAttachNode && mAttachNode[0])
   {
      node = shape->getShape()->findNode(mAttachNode);
      if (node >= shape->mNodeTransforms.size())
         node = -1;
   }
   if (node >= 0)
   {
      // The node as the shape was last posed (as the ray traced copy of its
      // skin is too), in the shape's scaled space, then the mount's offset.
      MatrixF nodeMat = shape->mNodeTransforms[node];
      Point3F pos = nodeMat.getPosition();
      pos.convolve(mount->getScale());
      nodeMat.setPosition(pos);
      world.mul(mount->getRenderTransform(), nodeMat);
      world.mul(mMount.xfm);
   }
   else
      mount->getRenderMountTransform(0.0f, getMountNode(), mMount.xfm, &world);
   Parent::setTransform(world);
   setRenderTransform(world);
}

DefineEngineMethod(HairStrands, writeHairFile, bool, (const char* path), ,
   "Write the strands to a .hair file (Cem Yuksel's format): thickness as each point's diameter, in "
   "metres, z up.\n"
   "@return True if it wrote them.")
{
   return object->writeHairFile(path);
}

const HairStrands::Curves& HairStrands::getCurves()
{
   if (mDirty)
      _generate();
   return mCurves;
}

const Vector<Point3F>& HairStrands::_restingPoints()
{
   // Unskinned strands the wind has moved: as they were made.
   if (mWindVersion == mCurves.version && mWindBase.size() == mCurves.points.size())
      return mWindBase;
   return mCurves.points;
}

void HairStrands::_windWeights(const Vector<Point3F>& points)
{
   mWindWeight.setSize(points.size());
   mWindPhase.setSize(points.size());
   if (!points.empty())
   {
      dMemset(mWindWeight.address(), 0, mWindWeight.memSize());
      dMemset(mWindPhase.address(), 0, mWindPhase.memSize());
   }
   mWindMaxWeight = 0.0f;
   const Vector<U32>& seg = mCurves.segments;
   U32 strand = 0;
   for (U32 i = 0; i < seg.size();)
   {
      // A strand: a run of segments whose points follow on.
      U32 j = i;
      while (j + 1 < seg.size() && seg[j + 1] == seg[j] + 1)
         j++;
      const U32 first = seg[i], last = seg[j] + 1;
      i = j + 1;
      if (last >= points.size())
         break;
      F32 length = 0.0f;
      for (U32 k = first + 1; k <= last; k++)
      {
         length += (points[k] - points[k - 1]).len();
         mWindWeight[k] = length;
      }
      // Bent more toward the tip: the way along, squared, times the length
      // (a tip moves as far as its strand is long, times the wind's a).
      const F32 phase = mFmod(0.5f + strand * 0.6180339887f, 1.0f) * M_2PI_F;
      for (U32 k = first; k <= last; k++)
      {
         const F32 t = length > 0.0f ? mWindWeight[k] / length : 0.0f;
         mWindWeight[k] = t * t * length;
         mWindPhase[k] = phase;
         mWindMaxWeight = getMax(mWindMaxWeight, mWindWeight[k]);
      }
      strand++;
   }
}

bool HairStrands::_bindRigid()
{
   mRigidVersion = mCurves.version;
   mGpuSkin = mGpuRigid = false;
   const Vector<Point3F>& resting = _restingPoints();
   if (resting.empty() || mCurves.radii.size() != resting.size() || mCurves.segments.empty())
      return false;
   mRestPoints = resting;

   // One bone that stays put; every strand all of it.
   mSkinBones.clear();
   SkinBone bone;
   bone.node = -1;
   bone.invBind.identity();
   mSkinBones.push_back(bone);
   mStrandSkin.clear();
   for (U32 i = 0; i < mCurves.segments.size(); i++)
   {
      if (i == 0 || mCurves.segments[i] != mCurves.segments[i - 1] + 1)
      {
         StrandSkin st;
         dMemset(&st, 0, sizeof(st));
         st.first = mCurves.segments[i];
         st.count = 1;
         st.bones = 1;
         st.weight[0] = 1.0f;
         mStrandSkin.push_back(st);
      }
      mStrandSkin.last().count++;
   }
   mPointT.setSize(mRestPoints.size());
   dMemset(mPointT.address(), 0, mPointT.memSize());
   _windWeights(mRestPoints);

   Curves rest;
   rest.points = mRestPoints;
   rest.radii = mCurves.radii;
   rest.segments = mCurves.segments;
   Vector<Point3F> corners;
   Vector<U32> indices;
   buildRibbons(rest, corners, indices);
   if (!_initGpuSkin(corners))
   {
      mStrandSkin.clear();
      return false;
   }
   mGpuSkin = mGpuRigid = true;
   static const F32 identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   mGpuBones.setSize(12);
   dMemcpy(mGpuBones.address(), identity, sizeof(identity));
   mGpuCenter = mWindBaseBox.isValidBox() ? mWindBaseBox.getCenter() : mGpuRestBox.getCenter();
   mSkinShape = NULL;
   mLastBones.clear();
   Con::printf("HairStrands %d: %u strands move in the wind on the GPU", getId(), mStrandSkin.size());
   return true;
}

void HairStrands::_applyWind(F32 timeDelta)
{
   const Curves& curves = getCurves();
   if (curves.segments.empty() || curves.points.empty())
      return;
   const bool skinned = mSkinned && isMounted() && !mStrandSkin.empty() && !mGpuRigid;

   // The level's wind, eased over half a second: its gusts step a tick at a
   // time, and the strands sway smoothly.
   const F32 dt = mClampF(timeDelta, 0.0f, 0.25f);
   mWindSmoothed += (ParticleEmitter::mWindVelocity - mWindSmoothed) * (1.0f - mExp(-dt / 0.5f));
   mWindTime += dt;
   const F32 speed = mWindSmoothed.len();
   const bool on = mWindScale > 0.0f && speed > 0.01f;
   if (!on && !mWindOn)
      return;
   // No sooner than windRate allows (the first step, and the last, at once).
   mWindSinceStep += dt;
   if (on && mWindOn && smWindRate > 0.0f && mWindSinceStep < 1.0f / smWindRate)
      return;
   mWindSinceStep = 0.0f;
   // Out of every view (raster and traced) for a second: held as it is,
   // which saves the moves and the structure's refits.
   if (on && mWindOn && Platform::getVirtualMilliseconds() - mWindSeenMs > 1000)
      return;

   // The points without the wind, and each one's share of it.
   if (!skinned)
   {
      if (mWindVersion != curves.version || mWindBase.size() != curves.points.size())
      {
         mWindVersion = curves.version;
         mWindBase = curves.points;
         _windWeights(mWindBase);
      }
   }
   else if (!mGpuSkin && mWindBase.size() != curves.points.size())
   {
      // Skinned on the CPU, without the posed points kept yet: skin again.
      mLastBones.clear();
      return;
   }
   // Unskinned on a device that skins on the GPU: there too.
   bool gpu = skinned && mGpuSkin;
   if (!skinned)
   {
      if (mGpuSkin && (!mGpuRigid || mRigidVersion != curves.version))
      {
         // A binding of before (the shape's, or older strands').
         mGpuSkin = mGpuRigid = false;
         mStrandSkin.clear();
         mLineVerts = NULL;
      }
      if (!mGpuSkin && on && !mSkinned && mRigidVersion != curves.version && _gpuSkinUsable())
         _bindRigid();
      gpu = mGpuSkin;
   }
   if (mWindWeight.size() != curves.points.size())
      return;

   // Toward the wind (a) and across it (b), in the points' space: the
   // object's, or for skinned strands the mount's (its scale in them).
   Point3F a(0.0f, 0.0f, 0.0f), b(0.0f, 0.0f, 0.0f);
   if (on)
   {
      // About a quarter of a strand's length at the tip in a strong wind.
      const F32 k = mWindScale * 0.3f * (1.0f - mExp(-speed / 8.0f));
      MatrixF toLocal = getRenderTransform();
      toLocal.inverse();
      Point3F dir = mWindSmoothed / speed;
      Point3F up(0.0f, 0.0f, 1.0f);
      toLocal.mulV(dir);
      toLocal.mulV(up);
      F32 scale = 1.0f;
      if (skinned)
      {
         const Point3F sc = getObjectMount()->getScale();
         scale = (sc.x + sc.y + sc.z) / 3.0f;
      }
      a = dir * (k * scale);
      b = mCross(dir, up) * (0.35f * k * scale);
   }
   mWindOn = on;

   if (gpu)
   {
      // The compute shader moves them as it skins them.
      mGpuWindA.set(a.x, a.y, a.z, mWindTime);
      mGpuWindB.set(b.x, b.y, b.z, on ? 1.0f : 0.0f);
   }
   else
   {
      Vector<Point3F>& out = mCurves.points;
      const Point3F* base = mWindBase.address();
      const F32* weight = mWindWeight.address();
      const F32* phase = mWindPhase.address();
      const F32 time = mWindTime;
      parallelFor(0, (S32)out.size() - 1, [&](S32 from, S32 to)
      {
         if (!on)
         {
            dMemcpy(&out[from], &base[from], (to - from + 1) * sizeof(Point3F));
            return;
         }
         // A strand's points share its phase: its move a unit of weight,
         // once a strand.
         F32 lastPhase = -1.0f;
         Point3F unit(0.0f, 0.0f, 0.0f);
         for (S32 i = from; i <= to; i++)
         {
            if (phase[i] != lastPhase)
            {
               lastPhase = phase[i];
               unit = windOffset(a, b, time, 1.0f, lastPhase);
            }
            out[i] = base[i] + unit * weight[i];
         }
      }, 4096);
   }
   mCurves.pose++;
   if (mCurves.pose == 0)
      mCurves.pose = 1;

   // The box, as far as the wind can reach.
   if (mWindBaseBox.isValidBox())
   {
      const F32 pad = (a.len() * 1.37f + b.len()) * mWindMaxWeight;
      mObjBox = mWindBaseBox;
      mObjBox.minExtents -= Point3F(pad, pad, pad);
      mObjBox.maxExtents += Point3F(pad, pad, pad);
      resetWorldBox();
      resetRenderWorldBox();
   }
}

void HairStrands::_updateMaterial()
{
   SAFE_DELETE(mMatInst);
   if (!mMaterial)
   {
      mMaterial = new Material();
      if (!mMaterial->registerObject())
      {
         delete mMaterial;
         mMaterial = NULL;
         return;
      }
   }
   // Strands with colours of their own: the vertices carry them.
   mMatColored = !mCurves.colors.empty();
   mMaterial->mDiffuse[0] = mMatColored ? LinearColorF::WHITE : mHairColor;
   mMaterial->mVertColor[0] = true;
   // Lit as fibres along the vertices' tangents.
   mMaterial->mHairShading = true;
   mMaterial->mRoughness[0] = mClampF(mRoughness, 0.0f, 1.0f);
   mMaterial->mMetalness[0] = 0.0f;
   // Ribbons are seen from either face.
   mMaterial->mDoubleSided = true;
   mMaterial->flush();
   mMatInst = mMaterial->createMatInstance();
   mMatInst->init(MATMGR->getDefaultFeatures(), getGFXVertexFormat<GFXVertexHair>());
   if (!mMatInst->isValid())
      SAFE_DELETE(mMatInst);
}

void HairStrands::buildRibbons(const Curves& curves, Vector<Point3F>& positions, Vector<U32>& indices)
{
   // Two ribbons a point, through the strand's axis and square to each
   // other: four corners a point, the ribbons' sides. Their frame is
   // carried along each strand (turned only as much as the strand turns),
   // so neighbouring segments meet edge to edge. Seen from the side, two
   // ribbons of half width w show between 0.71 w and w (0.90 w on average):
   // a little wider than the strand, they show its width on average.
   const F32 widen = 1.1f;
   const Vector<Point3F>& pts = curves.points;
   const Vector<U32>& segs = curves.segments;
   positions.setSize(pts.size() * 4);
   for (U32 i = 0; i < pts.size(); i++)
      for (U32 k = 0; k < 4; k++)
         positions[i * 4 + k] = pts[i];
   indices.setSize(segs.size() * 12);
   // Strand by strand, on as many threads as there are (skinned hair does
   // this every frame).
   Vector<U32> strands;
   for (U32 s = 0; s < segs.size(); s++)
      if (s == 0 || segs[s - 1] + 1 != segs[s])
         strands.push_back(s);
   strands.push_back(segs.size());
   parallelFor(0, (S32)strands.size() - 2, [&](S32 from, S32 to)
   {
   for (S32 strand = from; strand <= to; strand++)
   {
   Point3F ref(0, 0, 1);
   for (U32 s = strands[strand]; s < strands[strand + 1]; s++)
   {
      const U32 p = segs[s];
      const bool start = s == strands[strand];
      const bool goesOn = s + 1 < segs.size() && segs[s + 1] == p + 1;
      Point3F dir = pts[p + 1] - pts[p];
      if (dir.lenSquared() < 1e-20f)
         dir.set(0, 0, 1);
      dir.normalize();
      // The point's own direction: between its segments.
      for (U32 end = start ? 0 : 1; end < 2; end++)
      {
         const U32 q = p + end;
         Point3F t = dir;
         if (end == 1 && goesOn)
         {
            Point3F next = pts[q + 1] - pts[q];
            if (next.lenSquared() > 1e-20f)
            {
               next.normalize();
               t += next;
               if (t.lenSquared() < 1e-12f)
                  t = dir;
               t.normalize();
            }
         }
         if (end == 0)
            ref = mFabs(t.z) < 0.9f ? Point3F(0, 0, 1) : Point3F(1, 0, 0);
         Point3F e1 = ref - t * mDot(ref, t);
         if (e1.lenSquared() < 1e-12f)
            e1 = mFabs(t.z) < 0.9f ? mCross(t, Point3F(0, 0, 1)) : mCross(t, Point3F(1, 0, 0));
         e1.normalize();
         ref = e1;
         Point3F e2 = mCross(t, e1);
         const F32 w = curves.radii[q] * widen;
         positions[q * 4 + 0] = pts[q] + e1 * w;
         positions[q * 4 + 1] = pts[q] - e1 * w;
         positions[q * 4 + 2] = pts[q] + e2 * w;
         positions[q * 4 + 3] = pts[q] - e2 * w;
      }
      const U32 a = p * 4, b = (p + 1) * 4;
      U32* idx = indices.address() + s * 12;
      for (U32 r = 0; r < 2; r++)
      {
         const U32 o = r * 2;
         idx[r * 6 + 0] = a + o;
         idx[r * 6 + 1] = a + o + 1;
         idx[r * 6 + 2] = b + o;
         idx[r * 6 + 3] = a + o + 1;
         idx[r * 6 + 4] = b + o + 1;
         idx[r * 6 + 5] = b + o;
      }
   }
   }
   }, 64);
}

bool HairStrands::_gpuSkinUsable() const
{
   return smGpuSkinning && GFXDevice::devicePresent() && GFX->supportsCompute() &&
          GFX->getRayTracingCaps().bufferDeviceAddress;
}

bool HairStrands::_initGpuSkin(const Vector<Point3F>& corners)
{
   mGpuInput = NULL;
   mGpuOutput = NULL;
   mGpuBones.clear();
   mGpuPose = mGpuRasterPose = 0;
   const U32 points = mRestPoints.size();
   if (!points || mCurves.radii.size() != points || mStrandSkin.empty())
      return false;

   // The ribbons at rest, in the skin's space (each corner by its point's
   // blend): they move with their points.
   if (corners.size() != points * 4 || mPointT.size() != points)
      return false;

   mGpuStrandIndexOffset = points * 64;
   mGpuStrandOffset = (mGpuStrandIndexOffset + points * 16 + 15) & ~15u;
   Vector<U8> data;
   data.setSize(mGpuStrandOffset + mStrandSkin.size() * 64);
   dMemset(data.address(), 0, data.size());
   F32 maxRadius = 0.0f;
   for (U32 i = 0; i < points; i++)
   {
      F32* rec = (F32*)(data.address() + i * 64);
      rec[0] = mRestPoints[i].x;
      rec[1] = mRestPoints[i].y;
      rec[2] = mRestPoints[i].z;
      rec[3] = mCurves.radii[i];
      for (U32 c = 0; c < 4; c++)
      {
         rec[4 + c * 3 + 0] = corners[i * 4 + c].x;
         rec[4 + c * 3 + 1] = corners[i * 4 + c].y;
         rec[4 + c * 3 + 2] = corners[i * 4 + c].z;
      }
      maxRadius = getMax(maxRadius, mCurves.radii[i]);
   }
   U32* strandOf = (U32*)(data.address() + mGpuStrandIndexOffset);
   mGpuBoneShare.setSize(mSkinBones.size());
   dMemset(mGpuBoneShare.address(), 0, mGpuBoneShare.memSize());
   for (U32 s = 0; s < mStrandSkin.size(); s++)
   {
      const StrandSkin& st = mStrandSkin[s];
      for (U32 k = 0; k < st.bones; k++)
         mGpuBoneShare[st.bone[k]] += st.weight[k] / mStrandSkin.size();
      for (U32 i = st.first; i < st.first + st.count && i < points; i++)
      {
         strandOf[i * 4] = s;
         dMemcpy(&strandOf[i * 4 + 1], &mPointT[i], sizeof(F32));
         const F32 windWeight = i < mWindWeight.size() ? mWindWeight[i] : 0.0f;
         const F32 windPhase = i < mWindPhase.size() ? mWindPhase[i] : 0.0f;
         dMemcpy(&strandOf[i * 4 + 2], &windWeight, sizeof(F32));
         dMemcpy(&strandOf[i * 4 + 3], &windPhase, sizeof(F32));
      }
      // Root bones and weights, then the tip's (weights 0: none). The
      // root's weights are scaled down along the strand in the shader.
      U32* rec = (U32*)(data.address() + mGpuStrandOffset + s * 64);
      for (U32 k = 0; k < st.bones; k++)
      {
         rec[k] = st.bone[k];
         dMemcpy(&rec[4 + k], &st.weight[k], sizeof(F32));
      }
      for (U32 k = 0; k < st.tipBones; k++)
      {
         rec[8 + k] = st.tipBone[k];
         dMemcpy(&rec[12 + k], &st.tipWeight[k], sizeof(F32));
      }
   }
   mGpuRestBox = Box3F(mRestPoints[0], mRestPoints[0]);
   for (U32 i = 1; i < points; i++)
      mGpuRestBox.extend(mRestPoints[i]);
   // The ribbons reach a little past the strands.
   const F32 pad = maxRadius * 1.5f;
   mGpuRestBox.minExtents -= Point3F(pad, pad, pad);
   mGpuRestBox.maxExtents += Point3F(pad, pad, pad);

   mGpuInput = GFX->createStorageBuffer(data.address(), data.size());
   Vector<U8> zeros;
   zeros.setSize(points * 64);
   dMemset(zeros.address(), 0, zeros.size());
   mGpuOutput = GFX->createStorageBuffer(zeros.address(), zeros.size());
   if (!mGpuInput || !mGpuOutput)
   {
      mGpuInput = NULL;
      mGpuOutput = NULL;
      return false;
   }
   // The raster's buffer is remade as one the GPU writes.
   mLineVerts = NULL;
   return true;
}

static Point2I hairAddressConst(U64 address)
{
   return Point2I((S32)(U32)address, (S32)(U32)(address >> 32));
}

bool HairStrands::_dispatchSkin()
{
   if (!mGpuSkin || !mGpuInput || !mGpuOutput || mGpuBones.empty())
      return false;
   PROFILE_SCOPE(HairStrands_dispatchSkin);
   ShaderData* shaderData = NULL;
   GFXShader* shader = Sim::findObject("HairSkinComputeShader", shaderData) ? shaderData->getShader() : NULL;
   if (!shader || !shader->isComputeShader())
   {
      // No shader: back to the CPU, from the next pose (the raster's buffer
      // remade for it).
      Con::errorf("HairStrands %d: HairSkinComputeShader isn't there or didn't compile; skinning on the CPU", getId());
      mGpuSkin = false;
      mLastBones.clear();
      mLineVerts = NULL;
      return false;
   }
   if (!mGpuConsts || mGpuConstsShader != shader)
   {
      mGpuConsts = shader->allocConstBuffer();
      mGpuConstsShader = shader;
   }
   const U64 bones = GFX->allocFrameStorage(mGpuBones.address(), mGpuBones.memSize());
   if (!bones)
      return false;
   const U32 points = mCurves.points.size();
   const U64 raster = mLineGpu && mLineVerts.getPointer() ? mLineVerts->getDeviceAddress() : 0;

   // Earlier work (last frame's rays and draws) reads what this rewrites.
   GFX->storageBufferWriteBarrier();
   GFX->setShader(shader);
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairInput"), hairAddressConst(mGpuInput->getAddress()));
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairBones"), hairAddressConst(bones));
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairOutput"), hairAddressConst(mGpuOutput->getAddress()));
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairRaster"), hairAddressConst(raster));
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairLayout"),
                       Point4I(points, mGpuStrandIndexOffset, mGpuStrandOffset, mLineRibbons ? 4 : 1));
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairCenter"), mGpuCenter);
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairWindA"), mGpuWindA);
   mGpuConsts->setSafe(shader->getShaderConstHandle("$hairWindB"), mGpuWindB);
   GFX->setShaderConstBuffer(mGpuConsts);
   GFX->dispatch((points + 63) / 64, 1, 1);
   // For the structure builds, the rays and the draws.
   GFX->storageBufferBarrier();
   mGpuPose = mCurves.pose;
   if (raster)
      mGpuRasterPose = mCurves.pose;
   return true;
}

bool HairStrands::getGpuSkin(U64& ribbons, U64& points)
{
   if (!mGpuSkin || !mGpuOutput || mCurves.pose == 0)
      return false;
   if (mGpuPose != mCurves.pose && !_dispatchSkin())
      return false;
   ribbons = mGpuOutput->getAddress();
   points = ribbons + (U64)mCurves.points.size() * 48;
   return true;
}

void HairStrands::_updateRibbons()
{
   const Curves& curves = getCurves();
   if (mRibbonVersion == curves.version && mRibbonPose == curves.pose)
      return;
   // Skinned on the GPU: the indices hold, the positions are the GPU's.
   if (mGpuSkin && mRibbonVersion == curves.version && !mRibbonIndices.empty())
      return;
   mRibbonVersion = curves.version;
   mRibbonPose = curves.pose;
   buildRibbons(curves, mRibbonPositions, mRibbonIndices);
}

const Vector<Point3F>& HairStrands::getRibbonPositions()
{
   _updateRibbons();
   return mRibbonPositions;
}

const Vector<U32>& HairStrands::getRibbonIndices()
{
   _updateRibbons();
   return mRibbonIndices;
}

void HairStrands::_buildLines()
{
   const Curves& curves = getCurves();
   mLineBatches.clear();
   if (curves.segments.empty())
      return;
   // Lines: a vertex a point, two indices a segment. Ribbons: four corners
   // a point, two ribbons (four triangles) a segment.
   mLineRibbons = !mRasterLines;
   mLineLod = mRasterLod;
   const U32 perPoint = mLineRibbons ? 4 : 1;
   const U32 perSeg = mLineRibbons ? 12 : 2;
   mLineGpu = false;
   if (mGpuSkin && curves.pose)
   {
      // Skinned on the GPU: a buffer the compute shader writes.
      Vector<GFXVertexHair> verts;
      verts.setSize(curves.points.size() * perPoint);
      _fillLineVerts(verts.address());
      GFXVertexBuffer* vb = GFX->allocComputeVertexBuffer(verts.size(), getGFXVertexFormat<GFXVertexHair>(),
                                                          sizeof(GFXVertexHair), verts.address());
      if (vb && vb->getDeviceAddress())
      {
         static_cast<StrongRefPtr<GFXVertexBuffer>&>(mLineVerts) = vb;
         mLineGpu = true;
         mGpuRasterPose = 0;
      }
      else
      {
         // Nowhere for it to write: skin on the CPU from the next pose.
         Con::warnf("HairStrands %d: no vertex buffer the GPU can write; skinning on the CPU", getId());
         mGpuSkin = false;
         mLastBones.clear();
      }
   }
   if (!mLineGpu)
   {
      mLineVerts.set(GFX, curves.points.size() * perPoint, curves.pose ? GFXBufferTypeDynamic : GFXBufferTypeStatic);
      _fillLineVerts(mLineVerts.lock());
      mLineVerts.unlock();
   }
   mLinePose = curves.pose;

   // Segments run strand by strand: a batch ends before the strand that
   // would take it past 16-bit indices.
   mLineLodRand.clear();
   mLineLodSegments.clear();
   LineBatch batch = { curves.segments[0], 0, 0, 0, 0, 0, 0.0f };
   for (U32 i = 0; i < curves.segments.size(); i++)
   {
      const U32 first = curves.segments[i];
      const bool newStrand = i > 0 && first != curves.segments[i - 1] + 1;
      if (newStrand && (first + 2 - batch.firstPoint) * perPoint > 0xFFFF)
      {
         batch.pointCount = curves.segments[i - 1] + 2 - batch.firstPoint;
         mLineBatches.push_back(batch);
         batch.firstPoint = first;
         batch.firstIndex = i * perSeg;
         batch.segmentCount = 0;
      }
      batch.segmentCount++;
   }
   batch.pointCount = curves.segments.last() + 2 - batch.firstPoint;
   mLineBatches.push_back(batch);

   // Each point's strand and its root's half width, numbered as
   // _fillLineVerts numbers them (the vertex shader's LOD reads those).
   static Vector<U8> hasNext;
   hasNext.setSize(mCurves.points.size());
   dMemset(hasNext.address(), 0, hasNext.size());
   for (U32 k = 0; k < mCurves.segments.size(); k++)
      if (mCurves.segments[k] < hasNext.size())
         hasNext[mCurves.segments[k]] = 1;
   const Vector<Point3F>* ribbons = mLineRibbons && mLineLod ? &getRibbonPositions() : NULL;
   Vector<U32> strandOf;
   Vector<F32> rootHalfOf;
   strandOf.setSize(mCurves.points.size());
   rootHalfOf.setSize(mCurves.points.size());
   {
      U32 strand = 0;
      F32 rootHalf = 0.0f;
      for (U32 i = 0; i < mCurves.points.size(); i++)
      {
         if (i > 0 && !hasNext[i - 1])
            strand++;
         if (i == 0 || !hasNext[i - 1])
            rootHalf = ribbons && i * 4 < ribbons->size() ?
               mClampF(mFloor(((*ribbons)[i * 4] - mCurves.points[i]).len() * 1e5f), 0.0f, 16383.0f) * 1e-5f : 0.0f;
         strandOf[i] = strand;
         rootHalfOf[i] = rootHalf;
      }
   }

   // A strand: its number and its segments (consecutive, from first).
   struct StrandRun { F32 rand; U32 firstSegment, segmentCount; };
   Vector<StrandRun> runs;
   mLineIndices.set(GFX, curves.segments.size() * perSeg, 0, GFXBufferTypeStatic);
   U16* idx;
   mLineIndices.lock(&idx);
   U32 segment = 0;
   for (U32 b = 0; b < mLineBatches.size(); b++)
   {
      LineBatch& lb = mLineBatches[b];
      runs.clear();
      lb.maxRootHalf = 0.0f;
      for (U32 i = segment; i < segment + lb.segmentCount; i++)
      {
         const U32 first = curves.segments[i];
         if (i == segment || first != curves.segments[i - 1] + 1)
         {
            const U32 strand = first < strandOf.size() ? strandOf[first] : 0;
            StrandRun run = { mFmod(0.5f + strand * 0.6180339887f, 1.0f), i, 0 };
            runs.push_back(run);
            if (first < rootHalfOf.size())
               lb.maxRootHalf = getMax(lb.maxRootHalf, rootHalfOf[first]);
         }
         runs.last().segmentCount++;
      }
      // With LOD, by number: the strands the shader keeps come first.
      if (lb.maxRootHalf > 0.0f)
         dQsort(runs.address(), runs.size(), sizeof(StrandRun), [](const void* x, const void* y) -> S32
         {
            const F32 a = ((const StrandRun*)x)->rand, c = ((const StrandRun*)y)->rand;
            return a < c ? -1 : (a > c ? 1 : 0);
         });
      lb.firstStrand = mLineLodRand.size();
      lb.strandCount = runs.size();
      U32 written = 0;
      for (U32 r = 0; r < runs.size(); r++)
      {
         for (U32 i = runs[r].firstSegment; i < runs[r].firstSegment + runs[r].segmentCount; i++, written++)
         {
            const U32 first = curves.segments[i];
            U16* out = idx + lb.firstIndex + written * perSeg;
            if (!mLineRibbons)
            {
               out[0] = (U16)(first - lb.firstPoint);
               out[1] = (U16)(first + 1 - lb.firstPoint);
            }
            else
            {
               // As buildRibbons lays them out.
               const U32 a = (first - lb.firstPoint) * 4, c = a + 4;
               for (U32 k = 0; k < 2; k++)
               {
                  const U32 o = k * 2;
                  out[k * 6 + 0] = (U16)(a + o);
                  out[k * 6 + 1] = (U16)(a + o + 1);
                  out[k * 6 + 2] = (U16)(c + o);
                  out[k * 6 + 3] = (U16)(a + o + 1);
                  out[k * 6 + 4] = (U16)(c + o + 1);
                  out[k * 6 + 5] = (U16)(c + o);
               }
            }
         }
         mLineLodRand.push_back(runs[r].rand);
         mLineLodSegments.push_back(written);
      }
      segment += lb.segmentCount;
   }
   mLineIndices.unlock();
}

F32 HairStrands::_lineLodShare(SceneRenderState* state, const MatrixF& objectToWorld, F32 maxRootHalf) const
{
   // As the vertex shader: the hair's middle and a centimetre along each of
   // its axes on screen, in pixels; a strand is kept below twice its root's
   // half width in pixels. Shadow passes take the camera's screen, not
   // their map's, so only the camera's view is trimmed here (the shader
   // still trims the shadows'). A quarter more, for rounding.
   if (maxRootHalf <= 0.0f || !state->isDiffusePass())
      return 1.0f;
   const RectI& viewport = state->getViewport();
   MatrixF wvp = state->getProjectionMatrix();
   wvp.mul(state->getWorldViewMatrix());
   wvp.mul(objectToWorld);
   Point4F o(0.0f, 0.0f, 0.0f, 1.0f);
   wvp.mul(o);
   if (o.w <= 1e-4f)
      return 1.0f;
   const Point2F half(viewport.extent.x * 0.5f, viewport.extent.y * 0.5f);
   F32 sum = 0.0f;
   for (U32 axis = 0; axis < 3; axis++)
   {
      Point4F p(0.0f, 0.0f, 0.0f, 1.0f);
      p[axis] = 0.01f;
      wvp.mul(p);
      if (p.w <= 1e-6f)
         return 1.0f;
      const F32 dx = (p.x / p.w - o.x / o.w) * half.x;
      const F32 dy = (p.y / p.w - o.y / o.w) * half.y;
      sum += dx * dx + dy * dy;
   }
   const F32 perUnit = mSqrt(sum * 0.5f) * 100.0f;
   return mClampF(2.0f * maxRootHalf * perUnit * 1.25f, 0.05f, 1.0f);
}

void HairStrands::_fillLineVerts(GFXVertexHair* v)
{
   // Each point faces out of the strands' middle, for a lit look: a strand
   // has no single side, and the traced views shade it as round.
   const Point3F middle = mObjBox.getCenter();
   const Vector<Point3F>* ribbons = mLineRibbons ? &getRibbonPositions() : NULL;
   const U32 perPoint = mLineRibbons ? 4 : 1;
   const bool colored = mCurves.colors.size() == mCurves.points.size();
   const bool transparent = mCurves.transparency.size() == mCurves.points.size();
   // A point with a segment starting at it goes on to the next.
   static Vector<U8> hasNext;
   hasNext.setSize(mCurves.points.size());
   dMemset(hasNext.address(), 0, hasNext.size());
   for (U32 k = 0; k < mCurves.segments.size(); k++)
      if (mCurves.segments[k] < hasNext.size())
         hasNext[mCurves.segments[k]] = 1;
   U32 strand = 0;
   F32 rootHalfWidth = 0.0f;
   for (U32 i = 0; i < mCurves.points.size(); i++)
   {
      // A point after a tip starts the next strand.
      if (i > 0 && !hasNext[i - 1])
         strand++;
      // Its root's ribbon half width, for the vertex shader's LOD (10 um
      // steps in the number's whole part; 0, lines or LOD off, draws all).
      if ((i == 0 || !hasNext[i - 1]))
         rootHalfWidth = ribbons && mLineLod ? mFloor(((*ribbons)[i * 4] - mCurves.points[i]).len() * 1e5f) : 0.0f;
      // Spread evenly over 0-1 however many strands there are (golden ratio):
      // 10 bits of it at least beside a root up to 16 cm (the LOD's limit).
      const F32 strandRand = mFmod(0.5f + strand * 0.6180339887f, 1.0f) + mClampF(rootHalfWidth, 0.0f, 16383.0f);
      Point3F n = mCurves.points[i] - middle;
      n.normalizeSafe();
      // The material multiplies its colour by the vertices'.
      // Its alpha: the opacity, which the deferred shader dithers by.
      LinearColorF c = colored ? mCurves.colors[i] : LinearColorF::WHITE;
      c.alpha = transparent ? 1.0f - mCurves.transparency[i] : 1.0f;
      const GFXVertexColor color(c);
      // The strand's direction here: toward the next point (the previous
      // one at a tip).
      const bool tip = !hasNext[i];
      Point3F t = tip && i > 0 ? mCurves.points[i] - mCurves.points[i - 1] : mCurves.points[getMin(i + 1, (U32)mCurves.points.size() - 1)] - mCurves.points[i];
      t.normalizeSafe();
      for (U32 k = 0; k < perPoint; k++)
      {
         GFXVertexHair& out = v[i * perPoint + k];
         out.point = ribbons ? (*ribbons)[i * 4 + k] : mCurves.points[i];
         out.normal = n;
         out.color = color;
         out.tangent = t;
         out.offset = out.point - mCurves.points[i];
         out.strandRand = strandRand;
      }
   }
}

void HairStrands::prepRenderImage(SceneRenderState* state)
{
   markSeen();
   if (isMounted() && (!mSkinned || mStrandSkin.empty()))
      _followMount();
   const Curves& curves = getCurves();
   if (curves.segments.empty())
      return;
   if (mMaterial && mMatColored != !curves.colors.empty())
      _updateMaterial();
   if (mLineVerts.isNull() || (curves.pose != 0) != (mLinePose != 0) || mLineRibbons == mRasterLines || mLineLod != mRasterLod ||
       mLineGpu != (mGpuSkin && curves.pose != 0))
      _buildLines();
   else if (mLineGpu)
      mLinePose = curves.pose;
   else if (curves.pose != mLinePose)
   {
      // Skinned: the same lines, moved.
      _fillLineVerts(mLineVerts.lock());
      mLineVerts.unlock();
      mLinePose = curves.pose;
   }
   if (mLineVerts.isNull() || mLineIndices.isNull())
      return;
   // Skinned on the GPU: this pose into the raster's buffer.
   if (mLineGpu && mGpuRasterPose != curves.pose)
      _dispatchSkin();
   BaseMatInstance* matInst = state->getOverrideMaterial(mMatInst ? mMatInst : MATMGR->getWarningMatInstance());
   if (!matInst)
      return;

   RenderPassManager* renderPass = state->getRenderPass();
   MatrixF objectToWorld = getRenderTransform();
   objectToWorld.scale(getScale());
   MatrixF* toWorld = renderPass->allocUniqueXform(objectToWorld);
   const F32 sortDistSq = getRenderWorldBox().getSqDistanceToPoint(state->getCameraPosition());
   for (U32 b = 0; b < mLineBatches.size(); b++)
   {
      const LineBatch& batch = mLineBatches[b];
      // LOD: only the strands the vertex shader keeps (their indices first).
      U32 segmentCount = batch.segmentCount;
      if (mRasterLod && batch.maxRootHalf > 0.0f && batch.strandCount > 0)
      {
         const F32 share = _lineLodShare(state, objectToWorld, batch.maxRootHalf);
         if (share < 1.0f)
         {
            const F32* rand = mLineLodRand.address() + batch.firstStrand;
            const U32 kept = (U32)(std::lower_bound(rand, rand + batch.strandCount, share) - rand);
            segmentCount = kept ? mLineLodSegments[batch.firstStrand + kept - 1] : 0;
         }
      }
      if (!segmentCount)
         continue;
      MeshRenderInst* ri = renderPass->allocInst<MeshRenderInst>();
      ri->type = RenderPassManager::RIT_Mesh;
      ri->sortDistSq = sortDistSq;
      ri->objectToWorld = toWorld;
      ri->worldToCamera = renderPass->allocSharedXform(RenderPassManager::View);
      ri->projection = renderPass->allocSharedXform(RenderPassManager::Projection);
      ri->matInst = matInst;
      ri->vertBuff = &mLineVerts;
      ri->primBuff = &mLineIndices;
      ri->prim = renderPass->allocPrim();
      const U32 perPoint = mLineRibbons ? 4 : 1;
      ri->prim->type = mLineRibbons ? GFXTriangleList : GFXLineList;
      ri->prim->minIndex = 0;
      ri->prim->startIndex = batch.firstIndex;
      ri->prim->numPrimitives = segmentCount * (mLineRibbons ? 4 : 1);
      ri->prim->startVertex = batch.firstPoint * perPoint;
      ri->prim->numVertices = batch.pointCount * perPoint;
      ri->defaultKey = matInst->getStateHint();
      ri->defaultKey2 = (U32)(uintptr_t)ri->vertBuff;
      renderPass->addInst(ri);
   }
}
