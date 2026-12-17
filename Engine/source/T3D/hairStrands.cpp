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

IMPLEMENT_CO_NETOBJECT_V1(HairStrands);

ConsoleDocClass(HairStrands,
   "@brief A ball of fur: strands grown from a seed.\n\n"
   "On devices that trace curves (Vulkan with linear swept spheres) the ray traced views and the path "
   "tracer see each strand as round segments that taper from root to tip. Raster views draw the strands "
   "as lines.\n\n"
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
   endGroup("Strands");
   addGroup("Look");
   addField("hairColor", TypeColorF, Offset(mHairColor, HairStrands), "Colour of the strands.");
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
      stream->write(mHairColor.red);
      stream->write(mHairColor.green);
      stream->write(mHairColor.blue);
      stream->write(mRoughness);
      stream->write(mAzimuthalRoughness);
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
      stream->read(&mHairColor.red);
      stream->read(&mHairColor.green);
      stream->read(&mHairColor.blue);
      stream->read(&mRoughness);
      stream->read(&mAzimuthalRoughness);
      mDirty = true;
      _updateBox();
      if (isProperlyAdded())
         _updateMaterial();
   }
}

void HairStrands::_updateBox()
{
   const F32 r = getMax(mBallRadius, 0.0f) + getMax(mLength, 0.0f) + getMax(mRootRadius, mTipRadius);
   mObjBox.set(Point3F(-r, -r, -r), Point3F(r, r, r));
   resetWorldBox();
   resetRenderWorldBox();
}

void HairStrands::_generate()
{
   mDirty = false;
   mCurves.points.clear();
   mCurves.radii.clear();
   mCurves.segments.clear();
   mCurves.version++;
   mLineVerts = NULL;
   mLineIndices = NULL;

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

const HairStrands::Curves& HairStrands::getCurves()
{
   if (mDirty)
      _generate();
   return mCurves;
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
   mMaterial->mDiffuse[0] = mHairColor;
   mMaterial->mRoughness[0] = mClampF(mRoughness, 0.0f, 1.0f);
   mMaterial->mMetalness[0] = 0.0f;
   mMaterial->flush();
   mMatInst = mMaterial->createMatInstance();
   mMatInst->init(MATMGR->getDefaultFeatures(), getGFXVertexFormat<GFXVertexPNT>());
   if (!mMatInst->isValid())
      SAFE_DELETE(mMatInst);
}

void HairStrands::_buildLines()
{
   const Curves& curves = getCurves();
   mLineBatches.clear();
   if (curves.segments.empty())
      return;
   // Each point faces out of the ball, for a lit look: a strand has no
   // single side, and the traced views shade it as round.
   mLineVerts.set(GFX, curves.points.size(), GFXBufferTypeStatic);
   GFXVertexPNT* v = mLineVerts.lock();
   for (U32 i = 0; i < curves.points.size(); i++)
   {
      v[i].point = curves.points[i];
      v[i].normal = curves.points[i];
      v[i].normal.normalizeSafe();
      v[i].texCoord.set(0.0f, 0.0f);
   }
   mLineVerts.unlock();

   // Segments run strand by strand: a batch ends before the strand that
   // would take it past 16-bit indices.
   mLineIndices.set(GFX, curves.segments.size() * 2, 0, GFXBufferTypeStatic);
   U16* idx;
   mLineIndices.lock(&idx);
   LineBatch batch = { curves.segments[0], 0, 0, 0 };
   for (U32 i = 0; i < curves.segments.size(); i++)
   {
      const U32 first = curves.segments[i];
      const bool newStrand = i > 0 && first != curves.segments[i - 1] + 1;
      if (newStrand && first + 1 - batch.firstPoint > 0xFFFF)
      {
         batch.pointCount = curves.segments[i - 1] + 2 - batch.firstPoint;
         mLineBatches.push_back(batch);
         batch.firstPoint = first;
         batch.firstIndex = i * 2;
         batch.segmentCount = 0;
      }
      idx[i * 2 + 0] = (U16)(first - batch.firstPoint);
      idx[i * 2 + 1] = (U16)(first + 1 - batch.firstPoint);
      batch.segmentCount++;
   }
   batch.pointCount = curves.segments.last() + 2 - batch.firstPoint;
   mLineBatches.push_back(batch);
   mLineIndices.unlock();
}

void HairStrands::prepRenderImage(SceneRenderState* state)
{
   const Curves& curves = getCurves();
   if (curves.segments.empty())
      return;
   if (mLineVerts.isNull())
      _buildLines();
   if (mLineVerts.isNull() || mLineIndices.isNull())
      return;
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
      ri->prim->type = GFXLineList;
      ri->prim->minIndex = 0;
      ri->prim->startIndex = batch.firstIndex;
      ri->prim->numPrimitives = batch.segmentCount;
      ri->prim->startVertex = batch.firstPoint;
      ri->prim->numVertices = batch.pointCount;
      ri->defaultKey = matInst->getStateHint();
      ri->defaultKey2 = (U32)(uintptr_t)ri->vertBuff;
      renderPass->addInst(ri);
   }
}
