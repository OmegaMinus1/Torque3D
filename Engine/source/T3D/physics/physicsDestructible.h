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

#ifndef _T3D_PHYSICS_PHYSICSDESTRUCTIBLE_H_
#define _T3D_PHYSICS_PHYSICSDESTRUCTIBLE_H_

#ifndef _GAMEBASE_H_
#include "T3D/gameBase/gameBase.h"
#endif
#ifndef _GFXVERTEXBUFFER_H_
#include "gfx/gfxVertexBuffer.h"
#endif
#ifndef _GFXPRIMITIVEBUFFER_H_
#include "gfx/gfxPrimitiveBuffer.h"
#endif
#ifndef _T3D_PHYSICS_DESTRUCTIBLEFRACTURE_H_
#include "T3D/physics/destructibleFracture.h"
#endif

class PhysicsBody;
class PhysicsWorld;
class BaseMatInstance;

/// How a PhysicsDestructible is cut and how it breaks.
class PhysicsDestructibleData : public GameBaseData
{
   typedef GameBaseData Parent;

public:
   enum FractureKind
   {
      FractureBox = 0,
      FractureShell
   };

   FractureKind fracture;
   Point3F size;              ///< Box: half extents, metres.
   F32 outerRadius;           ///< Shell.
   F32 innerRadius;           ///< Shell: 0 for solid.
   Point3F impactDir;         ///< Shell: where pieces crowd, with focus.
   F32 focus;                 ///< Shell: 0 even .. 1 crowded toward impactDir.
   S32 cells;
   S32 seed;
   F32 density;               ///< kg per cubic metre.
   F32 bondHealth;            ///< Damage a bond takes before it breaks.
   bool anchorBottom;         ///< Chunks on the bottom face stay put.
   bool dynamicWhole;         ///< The intact shape falls and tumbles (on clients only) before it breaks.
   F32 impactThreshold;       ///< Speed change, m/s in a tick, that damages a piece.
   F32 impactDamage;          ///< Damage per m/s past the threshold.
   F32 impactRadius;          ///< Metres round the contact.

   StringTableEntry outsideMaterial;
   StringTableEntry crackMaterial;
   StringTableEntry insideMaterial;

   F32 restitution;
   F32 staticFriction;
   F32 dynamicFriction;
   F32 linearDamping;
   F32 angularDamping;
   F32 linearSleepThreshold;
   F32 angularSleepThreshold;

   PhysicsDestructibleData();

   DECLARE_CONOBJECT(PhysicsDestructibleData);
   static void initPersistFields();
   bool preload(bool server, String& errorStr) override;
   void packData(BitStream* stream) override;
   void unpackData(BitStream* stream) override;

   /// The fracture these settings make (deterministic: the server and every
   /// client cut the same pieces).
   bool buildFracture(DestructibleFracture::Result& out) const;
};

typedef PhysicsDestructibleData::FractureKind PhysicsDestructibleFracture;
DefineEnumType(PhysicsDestructibleFracture);

/// A box or shell that breaks into pieces where it is damaged.
///
/// The shape is cut once into convex chunks (Voronoi cells) joined by bonds
/// on the faces they share, after NVIDIA Blast's model (reimplemented, no
/// Blast code). damage() takes health off the bonds near a point (full
/// inside minRadius, nothing past maxRadius); once bonds break, each group of
/// chunks still joined becomes its own rigid body, moving as the piece it
/// came from was. Pieces that hit things hard enough take impact damage and
/// break further. With anchorBottom, chunks on the bottom face hold their
/// group in place. The intact shape stays where it was placed until it first
/// breaks (as the server's collision does), unless dynamicWhole.
///
/// Works through any physics plugin (PHYSICSMGR): each piece is a compound
/// of convex hulls. The server keeps the intact shape's collision and the
/// list of damage; each client replays the damage and simulates the pieces
/// itself, so pieces are client-side, like PhysicsDebris's: the server drops
/// its collision at the first break. The object's scale is not used; the
/// datablock gives the size.
class PhysicsDestructible : public GameBase
{
   typedef GameBase Parent;

public:
   PhysicsDestructible();
   ~PhysicsDestructible();

   DECLARE_CONOBJECT(PhysicsDestructible);
   DECLARE_CATEGORY("Object \t Destructable");

   bool onAdd() override;
   void onRemove() override;
   bool onNewDataBlock(GameBaseData* dptr, bool reload) override;
   void inspectPostApply() override;
   void setTransform(const MatrixF& mat) override;
   U32 packUpdate(NetConnection* conn, U32 mask, BitStream* stream) override;
   void unpackUpdate(NetConnection* conn, BitStream* stream) override;
   void processTick(const Move* move) override;
   void interpolateTick(F32 delta) override;
   void prepRenderImage(SceneRenderState* state) override;
   bool castRay(const Point3F& start, const Point3F& end, RayInfo* info) override;

   /// Damage round @a center: full inside @a minRadius, falling to nothing
   /// at @a maxRadius; the pieces round it are pushed out from it at up to
   /// @a speed (m/s at the centre, falling off the same way), whatever
   /// their mass.
   void damage(const Point3F& center, F32 minRadius, F32 maxRadius, F32 amount, F32 speed);

   bool isBroken() const { return mBroken; }
   S32 getPieceCount() const { return S32(mActors.size()); }
   S32 getChunkCount() const { return S32(mChunks.size()); }
   S32 getBondCount() const;

   /// Piece @a i on this side: its centre of mass, velocity, mass, chunks, whether it moves.
   String getPieceInfo(S32 i) const;

protected:
   enum MaskBits
   {
      TransformMask = Parent::NextFreeMask << 0,
      DamageMask = Parent::NextFreeMask << 1,
      NextFreeMask = Parent::NextFreeMask << 2
   };

   struct Damage
   {
      Point3F center;
      F32 minRadius, maxRadius, amount, speed;
   };

   struct ChunkState
   {
      S32 actor = -1;
      bool anchored = false;
      F32 mass = 0.0f;
   };

   /// A group of chunks still joined: one rigid body.
   struct Actor
   {
      PhysicsBody* body = NULL;
      std::vector<S32> chunks;
      bool anchored = false;
      Point3F lastVel = Point3F::Zero;
      // The frame as this piece carries it, now and a tick ago.
      Point3F pos = Point3F::Zero, lastPos = Point3F::Zero;
      QuatF rot = QuatF::Identity, lastRot = QuatF::Identity;
   };

   PhysicsDestructibleData* mDataBlock;
   DestructibleFracture::Result mFracture;
   std::vector<ChunkState> mChunks;
   std::vector<F32> mBondHealth;
   std::vector<Actor> mActors;
   std::vector<MatrixF> mRenderXfms;     ///< Per actor.
   bool mBroken;

   Vector<Damage> mDamage;               ///< Every damage so far (the server's log).
   U32 mDamageApplied;                   ///< Of mDamage, how many this side has applied.
   Vector<Damage> mPushes;               ///< Damage that pushes the pieces round it.
   PhysicsBody* mServerBody;             ///< The intact shape's collision, server only.
   PhysicsWorld* mWorld;

   // Drawing: every chunk's surfaces in one buffer.
   typedef GFXVertexPNTTB VertexType;
   GFXVertexBufferHandle<VertexType> mVB;
   GFXPrimitiveBufferHandle mPB;
   struct Range { U32 startIndex, numPrims, minVertex, numVerts; };
   std::vector<Range> mRanges;           ///< Chunk * SurfaceCount + surface.
   BaseMatInstance* mMaterials[DestructibleFracture::SurfaceCount];

   void _rebuild();
   void _clear();
   void _createActors();
   void _createServerBody();
   void _makeActor(const std::vector<S32>& island, const MatrixF& frame, const Point3F& linVel,
                   const Point3F& angVel, const Point3F& parentCom, bool canMove);
   std::vector<std::vector<S32>> _islands(const std::vector<S32>& chunks) const;
   bool _applyDamage(const Damage& d);
   void _split();
   void _push(const Damage& d);
   MatrixF _actorFrame(S32 actor) const;
   void _updateBounds();
   void _initBuffers();
   void _initMaterials();
};

#endif // _T3D_PHYSICS_PHYSICSDESTRUCTIBLE_H_
