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

#ifndef _HAIRSTRANDS_H_
#define _HAIRSTRANDS_H_

#ifndef _SCENEOBJECT_H_
#include "scene/sceneObject.h"
#endif
#ifndef _GFXVERTEXBUFFER_H_
#include "gfx/gfxVertexBuffer.h"
#endif
#ifndef _GFXPRIMITIVEBUFFER_H_
#include "gfx/gfxPrimitiveBuffer.h"
#endif
#ifndef _ITICKABLE_H_
#include "core/iTickable.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _GFXACCELSTRUCTURE_H_
#include "gfx/gfxAccelStructure.h"
#endif

/// The raster's hair vertices: position, normal (out of the strands'
/// middle), colour, and the strand's direction for the deferred lights'
/// hair shading (Material::mHairShading).
GFXDeclareVertexFormat( GFXVertexHair )
{
   Point3F point;
   Point3F normal;
   GFXVertexColor color;
   Point3F tangent;
   /// From the strand's axis to this ribbon corner (0 on lines): the raster
   /// widens strands narrower than a pixel along it (HairTangentHLSL).
   Point3F offset;
   /// The strand's own number, 0-1: the raster draws the strand where the
   /// share of it it keeps (its opacity, times its coverage) is above it.
   F32 strandRand;   ///< The strand's number (0-1), plus its root's half width in 10 um (whole part; 0 for no LOD).
};

class BaseMatInstance;
class Material;
class TSShapeInstance;

/// Strands of hair: a ball of fur grown from a seed, or strands read from a
/// .hair file (Cem Yuksel's format), for the ray traced views
/// (RTSceneManager traces each strand as round segments: triangle ribbons,
/// or the device's curves). The raster draws the strands as lines through a
/// material of their colour, into the G-buffer like any surface: the path
/// tracer's view goes by the raster's depth. Mounted on a shape, with
/// attachNode naming one of its nodes (a head bone), it follows that node
/// as the shape animates.
class HairStrands : public SceneObject, public virtual ITickable
{
   typedef SceneObject Parent;

public:
   DECLARE_CONOBJECT(HairStrands);
   DECLARE_CATEGORY("Object \t Hair");

   HairStrands();
   virtual ~HairStrands();

   static void initPersistFields();
   bool onAdd() override;
   void onRemove() override;
   void inspectPostApply() override;
   void setTransform(const MatrixF& mat) override;
   void setScale(const VectorF& scale) override;
   U32 packUpdate(NetConnection* conn, U32 mask, BitStream* stream) override;
   void unpackUpdate(NetConnection* conn, BitStream* stream) override;
   void prepRenderImage(SceneRenderState* state) override;

   // ITickable: the client follows its mount every frame.
   void interpolateTick(F32 delta) override {}
   void processTick() override {}
   void advanceTime(F32 timeDelta) override;

   /// Write the strands to a .hair file (Cem Yuksel's format; thickness as
   /// diameters, z up).
   bool writeHairFile(const char* path);

   /// The strands, in object space: points, a radius each, and each
   /// segment's first point (the next point ends it). @a version changes
   /// when they do.
   struct Curves
   {
      Vector<Point3F> points;
      Vector<F32> radii;
      Vector<LinearColorF> colors;   ///< One a point (a .hair file's), or none: hairColor throughout.
      Vector<F32> transparency;      ///< One a point (a .hair file's; 0 opaque, 1 unseen), or none: opaque.
      Vector<U32> segments;
      U32 version = 0;   ///< Changes with the strands themselves (count, segments): a rebuild.
      U32 pose = 0;      ///< Skinned: changes as they move (same strands, new points), 0 for strands that don't.

      /// True when some point lets light through.
      bool isTransparent() const
      {
         if (transparency.size() != points.size())
            return false;
         for (U32 i = 0; i < transparency.size(); i++)
            if (transparency[i] > 0.0f)
               return true;
         return false;
      }
   };
   const Curves& getCurves();

   /// The strands as triangles: each segment two ribbons through its axis,
   /// square to each other, a little wider than the strand (four corners a
   /// point, twelve indices a segment). The ray traced views trace these
   /// where they don't trace curves; the raster draws them too.
   static void buildRibbons(const Curves& curves, Vector<Point3F>& positions, Vector<U32>& indices);
   /// This hair's, as it stands now (built once a pose). Skinned on the
   /// GPU, the positions are the CPU's last (stale): getGpuSkin() has them.
   const Vector<Point3F>& getRibbonPositions();
   const Vector<U32>& getRibbonIndices();

   /// $pref::HairStrands::gpuSkinning: skinned strands move in a compute
   /// shader (hairSkinC.hlsl) where the device reaches buffers by address.
   static bool smGpuSkinning;
   /// $pref::HairStrands::windRate: the wind moves hair this many times a
   /// second at most (each a new pose: a skin, a refit); 0, every frame.
   static F32 smWindRate;
   /// Skinned on the GPU: the device addresses of this pose's ribbon
   /// corners (float3, four a point, as getRibbonIndices() index them) and
   /// points (float4: position, radius), skinned first if they aren't yet.
   /// False where the strands are skinned on the CPU (or not at all): their
   /// curves hold the points then.
   bool getGpuSkin(U64& ribbons, U64& points);

   /// The ray traced views took the hair this frame (the wind keeps moving
   /// hair that some view still shows).
   void markSeen() { mWindSeenMs = Platform::getVirtualMilliseconds(); }

   const LinearColorF& getHairColor() const { return mHairColor; }
   F32 getRoughness() const { return mRoughness; }
   F32 getAzimuthalRoughness() const { return mAzimuthalRoughness; }

protected:
   enum MaskBits
   {
      TransformMask = Parent::NextFreeMask << 0,
      StrandsMask = Parent::NextFreeMask << 1,
      NextFreeMask = Parent::NextFreeMask << 2,
   };

   void _generate();
   bool _loadFile();
   /// Mounted: place the strands on the mount's node as it is posed now.
   void _followMount();
   /// Skinned: each strand takes the bone weights of the skin vertex nearest
   /// its root (up to four), its points held in the shape's space.
   bool _bindSkin(TSShapeInstance* shape);
   /// Skinned: the strands as the shape is posed now, in its space.
   void _skin(TSShapeInstance* shape, SceneObject* mount);
   void _fillLineVerts(GFXVertexHair* v);
   void _updateBox();

   /// Wind: the level's (ParticleEmitter::mWindVelocity), smoothed, bends
   /// the strands toward it, more toward the tips (roots stay), with a
   /// flutter of each strand's own. Each step of it is a new pose.
   void _applyWind(F32 timeDelta);
   /// Each point's share of the wind (its way along its strand, squared,
   /// times the strand's length) and its strand's flutter phase, from the
   /// strands as they stand at rest in @a points.
   void _windWeights(const Vector<Point3F>& points);
   /// Unskinned strands where the GPU skins: bound to one still bone, so
   /// the compute shader moves them in the wind (not the CPU, a frame).
   bool _bindRigid();
   bool mGpuRigid;               ///< The GPU binding is _bindRigid's.
   U32 mRigidVersion;            ///< The strands' version it was tried for.
   /// The strands' points without the wind (the wind moves mCurves.points).
   const Vector<Point3F>& _restingPoints();
   /// A point's move by the wind: @a a toward it, @a b across it.
   static Point3F windOffset(const Point3F& a, const Point3F& b, F32 time, F32 weight, F32 phase)
   {
      const F32 gust = 1.0f + 0.25f * mSin(1.7f * time + phase) + 0.12f * mSin(4.3f * time + 2.7f * phase);
      const F32 flutter = mSin(5.1f * time + 1.3f * phase);
      return (a * gust + b * flutter) * weight;
   }
   void _updateMaterial();
   void _buildLines();

   // Fields.
   S32 mStrandCount;      ///< Strands on the ball.
   S32 mSegments;         ///< Segments per strand.
   F32 mBallRadius;       ///< The ball they grow from (metres).
   F32 mLength;           ///< Each strand's length, before mLengthJitter.
   F32 mLengthJitter;     ///< 0-1: strands this much shorter at most.
   F32 mRootRadius;       ///< Strand radius at the root (metres).
   F32 mTipRadius;        ///< And at the tip.
   F32 mDroop;            ///< How much gravity bends them, per metre of strand.
   F32 mCurl;             ///< Random turn per segment (radians).
   S32 mSeed;
   StringTableEntry mHairFile;   ///< Strands read from this .hair file in place of the ball.
   F32 mFileScale;               ///< Its units to metres.
   bool mFileYUp;                ///< Its y axis up (turned to z up).
   StringTableEntry mAttachNode; ///< Mounted: the mount's node to follow (none: the mount point).
   bool mSkinned;                ///< Mounted: bend with the mount's skin, by its bones' weights.
   bool mRasterLines;            ///< The raster draws one-pixel lines, not the ribbons.
   bool mRasterLod;              ///< Far ribbons: fewer strands, each covering more (in the vertex shader).
   bool mLineLod;                ///< mRasterLod as the vertex buffer was filled.
   F32 mWindScale;               ///< How far the level's wind moves the strands (0: not at all).

   // Wind.
   Vector<F32> mWindWeight;      ///< Each point's share of the wind (0 at roots).
   Vector<F32> mWindPhase;       ///< Each point's strand's flutter phase.
   F32 mWindMaxWeight;
   Vector<Point3F> mWindBase;    ///< The points before the wind: as made, or as last skinned on the CPU.
   U32 mWindVersion;             ///< The strands' version mWindBase/mWindWeight are of (unskinned).
   Box3F mWindBaseBox;           ///< The box before the wind.
   Point3F mWindSmoothed;        ///< The level's wind, eased (world, m/s).
   F32 mWindTime;
   F32 mWindSinceStep;           ///< Seconds since the wind last moved them.
   bool mWindOn;                 ///< The wind moved the points last step.
   U32 mWindSeenMs;              ///< Last drawn or traced (virtual ms).
   Point4F mGpuWindA, mGpuWindB; ///< Skinned on the GPU: the wind's a (and time), b (and 1 when on).

   void _updateRibbons();
   Vector<Point3F> mRibbonPositions;
   Vector<U32> mRibbonIndices;
   U32 mRibbonVersion, mRibbonPose;  ///< Of the strands they were built from.
   bool mLineRibbons;                ///< The raster's buffers hold ribbons (else lines).

   struct SkinBone
   {
      S32 node;
      MatrixF invBind;   ///< Shape space to the bone's, at bind.
   };
   struct StrandSkin
   {
      U32 first, count;  ///< Its points.
      U32 bones;         ///< How many of bone/weight it uses (its root's).
      U16 bone[4];       ///< Into mSkinBones.
      F32 weight[4];
      U32 tipBones;      ///< bendWithSkin: its tip's (0: the root's all along).
      U16 tipBone[4];
      F32 tipWeight[4];
   };
   /// A point's blend of bones (@a mats, one a skin bone): its strand's
   /// root blend, toward its tip's by @a t.
   static void blendStrand(const StrandSkin& st, F32 t, const Vector<MatrixF>& mats, F32 out[16]);
   Vector<F32> mPointT;             ///< Each point's way from its root's blend (0) to its tip's (1).
   bool mBendWithSkin;              ///< Field: tips take the skin's weights nearest them too.
   bool mSkinBend;                  ///< The binding's.
   Vector<SkinBone> mSkinBones;
   Vector<StrandSkin> mStrandSkin;
   Vector<Point3F> mRestPoints;     ///< The strands in their skin's own space, as its bind vertices are.
   const void* mSkinShape;          ///< The TSShape it was bound to.
   U32 mSkinVersion;                ///< And the strands' version.
   U32 mLinePose;                   ///< The pose the raster's lines hold.
   Vector<MatrixF> mLastBones;      ///< The bones it was last skinned by (unchanged: no new pose).
   Point3F mLastScale;

   // Skinning on the GPU.
   bool _gpuSkinUsable() const;
   bool _initGpuSkin(const Vector<Point3F>& corners);
   bool _dispatchSkin();
   bool mGpuSkin;                   ///< This binding skins on the GPU.
   GFXStorageBufferRef mGpuInput;   ///< Rest points, corners, strands (hairSkinC.hlsl's hairInput).
   GFXStorageBufferRef mGpuOutput;  ///< Skinned corners, then points.
   U32 mGpuStrandIndexOffset, mGpuStrandOffset;
   Box3F mGpuRestBox;               ///< The points at rest, in skin space.
   Vector<F32> mGpuBones;           ///< This pose's bone rows, scaled.
   Vector<F32> mGpuBoneShare;       ///< Each bone's share of the strands' weights.
   Point3F mGpuCenter;              ///< The strands' middle as posed, for the raster's normals.
   U32 mGpuPose;                    ///< The pose last skinned on the GPU.
   U32 mGpuRasterPose;              ///< And written into the raster's buffer.
   bool mLineGpu;                   ///< The raster's buffer is one the GPU writes.
   GFXShaderConstBufferRef mGpuConsts;
   GFXShader* mGpuConstsShader;
   LinearColorF mHairColor;
   F32 mRoughness;           ///< Longitudinal roughness (beta_m): how far highlights spread along the strand.
   F32 mAzimuthalRoughness;  ///< Azimuthal roughness (beta_n): how far light spreads around it.

   Curves mCurves;
   bool mDirty;

   /// The raster's lines: the points, then a pair of indices a segment.
   GFXVertexBufferHandle<GFXVertexHair> mLineVerts;
   bool mMatColored;              ///< The material takes the vertices' colours (the strands have their own).
   GFXPrimitiveBufferHandle mLineIndices;
   /// Draws of whole strands, each under 65536 points (16-bit indices,
   /// counted from the batch's first point).
   struct LineBatch
   {
      U32 firstPoint, pointCount, firstIndex, segmentCount;
      /// LOD (ribbons): the batch's strands are drawn in order of their
      /// number, so those the vertex shader keeps are the first ones. Their
      /// numbers, sorted, and the segments up to and including each, from
      /// firstStrand in mLineLodRand and mLineLodSegments; the widest root's
      /// half width (0: no LOD).
      U32 firstStrand, strandCount;
      F32 maxRootHalf;
   };
   Vector<LineBatch> mLineBatches;
   Vector<F32> mLineLodRand;
   Vector<U32> mLineLodSegments;
   /// The share of a batch's strands the vertex shader can keep in this
   /// view (1: all), from the same projection of the hair's middle.
   F32 _lineLodShare(SceneRenderState* state, const MatrixF& objectToWorld, F32 maxRootHalf) const;
   Material* mMaterial;          ///< Made here, of mHairColor and mRoughness.
   BaseMatInstance* mMatInst;
};

#endif // _HAIRSTRANDS_H_
