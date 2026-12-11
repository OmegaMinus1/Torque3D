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
#include "T3D/physics/physicsDestructible.h"

#include "T3D/physics/physicsPlugin.h"
#include "T3D/physics/physicsBody.h"
#include "T3D/physics/physicsCollision.h"
#include "T3D/physics/physicsWorld.h"
#include "T3D/assets/MaterialAsset.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/stream/bitStream.h"
#include "math/mathIO.h"
#include "materials/baseMatInstance.h"
#include "materials/materialDefinition.h"
#include "materials/materialManager.h"
#include "renderInstance/renderPassManager.h"
#include "scene/sceneRenderState.h"
#include "lighting/lightQuery.h"
#include "collision/collision.h"

using namespace DestructibleFracture;

ImplementEnumType( PhysicsDestructibleFracture,
   "How a PhysicsDestructible is cut into pieces: a solid box or a hollow sphere (PhysicsDestructibleData.fracture).\n"
   "@ingroup Physics\n\n" )
   { PhysicsDestructibleData::FractureBox, "Box", "A box (size: half extents) cut into Voronoi cells.\n" },
   { PhysicsDestructibleData::FractureShell, "Shell", "A hollow sphere (outerRadius, innerRadius) cut through its thickness.\n" },
EndImplementEnumType;

IMPLEMENT_CO_DATABLOCK_V1( PhysicsDestructibleData );

ConsoleDocClass( PhysicsDestructibleData,
   "@brief How a PhysicsDestructible is cut into pieces and how it breaks.\n\n"
   "@see PhysicsDestructible\n"
   "@ingroup Physics" );

PhysicsDestructibleData::PhysicsDestructibleData()
   : fracture( FractureBox ),
     size( 1.0f, 1.0f, 1.0f ),
     outerRadius( 1.0f ),
     innerRadius( 0.9f ),
     impactDir( 0.0f, 0.0f, 1.0f ),
     focus( 0.0f ),
     cells( 24 ),
     seed( 1 ),
     density( 500.0f ),
     bondHealth( 100.0f ),
     anchorBottom( false ),
     dynamicWhole( false ),
     impactThreshold( 6.0f ),
     impactDamage( 20.0f ),
     impactRadius( 0.5f ),
     outsideMaterial( StringTable->EmptyString() ),
     crackMaterial( StringTable->EmptyString() ),
     insideMaterial( StringTable->EmptyString() ),
     restitution( 0.1f ),
     staticFriction( 0.6f ),
     dynamicFriction( 0.5f ),
     linearDamping( 0.05f ),
     angularDamping( 0.1f ),
     linearSleepThreshold( 0.8f ),
     angularSleepThreshold( 1.0f )
{
}

void PhysicsDestructibleData::initPersistFields()
{
   docsURL;
   addGroup( "Fracture" );
      addField( "fracture", TYPEID<PhysicsDestructibleFracture>(), Offset( fracture, PhysicsDestructibleData ),
         "The shape that's cut: Box (a solid box of half extents size) or Shell (a hollow sphere between "
         "innerRadius and outerRadius). Box by default." );
      addField( "size", TypePoint3F, Offset( size, PhysicsDestructibleData ),
         "A Box's half extents in metres, x y z: the box is twice this across." );
      addField( "outerRadius", TypeF32, Offset( outerRadius, PhysicsDestructibleData ),
         "A Shell's outer radius in metres; 1 by default, at least 0.01." );
      addField( "innerRadius", TypeF32, Offset( innerRadius, PhysicsDestructibleData ),
         "A Shell's inner radius in metres: 0 makes a solid ball. 0.9 by default; kept below outerRadius." );
      addField( "impactDir", TypePoint3F, Offset( impactDir, PhysicsDestructibleData ),
         "Shell: the direction the pieces crowd toward, with focus." );
      addField( "focus", TypeF32, Offset( focus, PhysicsDestructibleData ),
         "Shell: 0 even pieces, up to 1 small pieces crowded toward impactDir and large ones away." );
      addField( "cells", TypeS32, Offset( cells, PhysicsDestructibleData ),
         "How many pieces it is cut into (1-500 for a box, 2-500 for a shell)." );
      addField( "seed", TypeS32, Offset( seed, PhysicsDestructibleData ),
         "Where the cuts fall: the same seed always cuts the same pieces." );
   endGroup( "Fracture" );

   addGroup( "Breaking" );
      addField( "density", TypeF32, Offset( density, PhysicsDestructibleData ),
         "Kilograms per cubic metre, which with each piece's volume gives its mass. 500 by default." );
      addField( "bondHealth", TypeF32, Offset( bondHealth, PhysicsDestructibleData ),
         "Damage the bond between two pieces takes before it breaks." );
      addField( "anchorBottom", TypeBool, Offset( anchorBottom, PhysicsDestructibleData ),
         "Pieces on the bottom face stay where they are, and hold up whatever is still joined to them." );
      addField( "dynamicWhole", TypeBool, Offset( dynamicWhole, PhysicsDestructibleData ),
         "The intact shape falls and tumbles before it breaks (unless anchored). Only clients move it: the server's "
         "collision stays where it was placed. Off: it stays put until it first breaks." );
      addField( "impactThreshold", TypeF32, Offset( impactThreshold, PhysicsDestructibleData ),
         "A piece whose speed changes by more than this in a tick (m/s; it hit something) takes impact damage. 0 for none." );
      addField( "impactDamage", TypeF32, Offset( impactDamage, PhysicsDestructibleData ),
         "Impact damage per m/s past impactThreshold." );
      addField( "impactRadius", TypeF32, Offset( impactRadius, PhysicsDestructibleData ),
         "How far, in metres from where a piece hit, impact damage reaches the bonds around it. 0.5 by default." );
   endGroup( "Breaking" );

   addGroup( "Rendering" );
      addField( "outsideMaterial", TypeString, Offset( outsideMaterial, PhysicsDestructibleData ),
         "The material outside (a Material's name or a MaterialAsset's id)." );
      addField( "crackMaterial", TypeString, Offset( crackMaterial, PhysicsDestructibleData ),
         "The material of the cut faces; the outside's if none." );
      addField( "insideMaterial", TypeString, Offset( insideMaterial, PhysicsDestructibleData ),
         "A shell's inner face; the outside's if none." );
   endGroup( "Rendering" );

   addGroup( "Physics" );
      addField( "restitution", TypeF32, Offset( restitution, PhysicsDestructibleData ), "Bounciness of the pieces when they hit something: 0 none, 1 full. 0.1 by default." );
      addField( "staticFriction", TypeF32, Offset( staticFriction, PhysicsDestructibleData ),
         "Friction that keeps a resting piece from starting to slide. 0.6 by default." );
      addField( "dynamicFriction", TypeF32, Offset( dynamicFriction, PhysicsDestructibleData ),
         "Friction on a piece that is already sliding. 0.5 by default." );
      addField( "linearDamping", TypeF32, Offset( linearDamping, PhysicsDestructibleData ),
         "How quickly a piece's movement dies away on its own, 0 to 1. 0.05 by default." );
      addField( "angularDamping", TypeF32, Offset( angularDamping, PhysicsDestructibleData ),
         "How quickly a piece's spin dies away on its own, 0 to 1. 0.1 by default." );
      addField( "linearSleepThreshold", TypeF32, Offset( linearSleepThreshold, PhysicsDestructibleData ),
         "A piece moving slower than this (m/s), and spinning slower than angularSleepThreshold, goes to sleep "
         "and stops being simulated until something touches it. 0.8 by default." );
      addField( "angularSleepThreshold", TypeF32, Offset( angularSleepThreshold, PhysicsDestructibleData ),
         "The spin (radians a second) below which a piece may go to sleep; see linearSleepThreshold. 1 by default." );
   endGroup( "Physics" );

   Parent::initPersistFields();
}

bool PhysicsDestructibleData::preload( bool server, String& errorStr )
{
   if ( !Parent::preload( server, errorStr ) )
      return false;
   cells = mClamp( cells, fracture == FractureShell ? 2 : 1, 500 );
   size.setMax( Point3F( 0.01f, 0.01f, 0.01f ) );
   outerRadius = getMax( outerRadius, 0.01f );
   innerRadius = mClampF( innerRadius, 0.0f, outerRadius * 0.999f );
   focus = mClampF( focus, 0.0f, 1.0f );
   density = getMax( density, 0.001f );
   return true;
}

void PhysicsDestructibleData::packData( BitStream* stream )
{
   Parent::packData( stream );
   stream->writeInt( fracture, 2 );
   mathWrite( *stream, size );
   stream->write( outerRadius );
   stream->write( innerRadius );
   mathWrite( *stream, impactDir );
   stream->write( focus );
   stream->write( cells );
   stream->write( seed );
   stream->write( density );
   stream->write( bondHealth );
   stream->writeFlag( anchorBottom );
   stream->writeFlag( dynamicWhole );
   stream->write( impactThreshold );
   stream->write( impactDamage );
   stream->write( impactRadius );
   stream->writeString( outsideMaterial );
   stream->writeString( crackMaterial );
   stream->writeString( insideMaterial );
   stream->write( restitution );
   stream->write( staticFriction );
   stream->write( dynamicFriction );
   stream->write( linearDamping );
   stream->write( angularDamping );
   stream->write( linearSleepThreshold );
   stream->write( angularSleepThreshold );
}

void PhysicsDestructibleData::unpackData( BitStream* stream )
{
   Parent::unpackData( stream );
   fracture = (FractureKind)stream->readInt( 2 );
   mathRead( *stream, &size );
   stream->read( &outerRadius );
   stream->read( &innerRadius );
   mathRead( *stream, &impactDir );
   stream->read( &focus );
   stream->read( &cells );
   stream->read( &seed );
   stream->read( &density );
   stream->read( &bondHealth );
   anchorBottom = stream->readFlag();
   dynamicWhole = stream->readFlag();
   stream->read( &impactThreshold );
   stream->read( &impactDamage );
   stream->read( &impactRadius );
   outsideMaterial = stream->readSTString();
   crackMaterial = stream->readSTString();
   insideMaterial = stream->readSTString();
   stream->read( &restitution );
   stream->read( &staticFriction );
   stream->read( &dynamicFriction );
   stream->read( &linearDamping );
   stream->read( &angularDamping );
   stream->read( &linearSleepThreshold );
   stream->read( &angularSleepThreshold );
}

bool PhysicsDestructibleData::buildFracture( Result& out ) const
{
   if ( fracture == FractureShell )
      return voronoiShell( outerRadius, innerRadius, cells, (U32)seed, impactDir, focus, out );
   return voronoiBox( size, cells, (U32)seed, out );
}

//-----------------------------------------------------------------------------

IMPLEMENT_CO_NETOBJECT_V1( PhysicsDestructible );

ConsoleDocClass( PhysicsDestructible,
   "@brief A box or shell that breaks into pieces where it is damaged.\n\n"
   "It is cut once (PhysicsDestructibleData) into convex pieces joined by bonds. damage() takes health "
   "off the bonds near a point; where they break, each group of pieces still joined becomes its own rigid "
   "body. Pieces that hit things hard break further.\n\n"
   "The pieces are simulated on each client (as PhysicsDebris is); the server keeps the intact shape's "
   "collision until the first break, and the damage, which it sends to clients. Needs a physics plugin.\n\n"
   "@ingroup Physics" );

PhysicsDestructible::PhysicsDestructible()
   : mDataBlock( NULL ),
     mBroken( false ),
     mDamageApplied( 0 ),
     mServerBody( NULL ),
     mWorld( NULL )
{
   mNetFlags.set( Ghostable | ScopeAlways );
   mTypeMask |= StaticShapeObjectType;
   for ( U32 i = 0; i < SurfaceCount; i++ )
      mMaterials[i] = NULL;
}

PhysicsDestructible::~PhysicsDestructible()
{
   _clear();
}

bool PhysicsDestructible::onAdd()
{
   if ( !Parent::onAdd() || !mDataBlock )
      return false;
   mWorld = PHYSICSMGR ? PHYSICSMGR->getWorld( isServerObject() ? "server" : "client" ) : NULL;
   if ( !mWorld && isServerObject() )
      Con::warnf( "PhysicsDestructible - no physics plugin: it can't break" );
   _rebuild();
   addToScene();
   return true;
}

void PhysicsDestructible::onRemove()
{
   _clear();
   removeFromScene();
   Parent::onRemove();
}

bool PhysicsDestructible::onNewDataBlock( GameBaseData* dptr, bool reload )
{
   mDataBlock = dynamic_cast<PhysicsDestructibleData*>( dptr );
   if ( !mDataBlock || !Parent::onNewDataBlock( dptr, reload ) )
      return false;
   if ( isProperlyAdded() )
      _rebuild();
   scriptOnNewDataBlock( reload );
   return true;
}

void PhysicsDestructible::inspectPostApply()
{
   Parent::inspectPostApply();
   setMaskBits( TransformMask );
}

void PhysicsDestructible::_clear()
{
   for ( Actor& a : mActors )
      SAFE_DELETE( a.body );
   mActors.clear();
   mRenderXfms.clear();
   SAFE_DELETE( mServerBody );
   for ( U32 i = 0; i < SurfaceCount; i++ )
      SAFE_DELETE( mMaterials[i] );
   mVB = NULL;
   mPB = NULL;
   mRanges.clear();
}

void PhysicsDestructible::_rebuild()
{
   _clear();
   mBroken = false;
   mDamageApplied = 0;
   mPushes.clear();
   if ( !mDataBlock->buildFracture( mFracture ) )
   {
      Con::errorf( "PhysicsDestructible - couldn't cut %s's shape", mDataBlock->getName() );
      mFracture = Result();
   }

   Box3F bounds( Point3F( F32_MAX, F32_MAX, F32_MAX ), Point3F( -F32_MAX, -F32_MAX, -F32_MAX ), true );
   for ( const Chunk& c : mFracture.chunks )
   {
      bounds.minExtents.setMin( c.boundsMin );
      bounds.maxExtents.setMax( c.boundsMax );
   }
   if ( !bounds.isValidBox() )
      bounds.set( Point3F( -0.5f, -0.5f, -0.5f ), Point3F( 0.5f, 0.5f, 0.5f ) );
   const F32 bottom = bounds.minExtents.z;

   mChunks.assign( mFracture.chunks.size(), ChunkState() );
   for ( size_t i = 0; i < mChunks.size(); i++ )
   {
      const Chunk& c = mFracture.chunks[i];
      mChunks[i].mass = mDataBlock->density * c.volume;
      mChunks[i].anchored = mDataBlock->anchorBottom && c.boundsMin.z <= bottom + 0.01f;
   }
   mBondHealth.assign( mFracture.bonds.size(), mDataBlock->bondHealth );

   mObjBox = bounds;
   resetWorldBox();
   if ( isProperlyAdded() )
      Parent::setTransform( getTransform() );

   if ( isServerObject() )
   {
      // The damage so far, again.
      bool broke = false;
      for ( const Damage& d : mDamage )
         broke |= _applyDamage( d );
      mDamageApplied = mDamage.size();
      mBroken = broke;
      if ( !mBroken )
         _createServerBody();
   }
   else
      _createActors();
}

void PhysicsDestructible::_createServerBody()
{
   if ( !mWorld || mFracture.chunks.empty() )
      return;
   PhysicsCollision* col = PHYSICSMGR->createCollision();
   const MatrixF identity( true );
   for ( const Chunk& c : mFracture.chunks )
      col->addConvex( c.hull.data(), U32( c.hull.size() ), identity );
   mServerBody = PHYSICSMGR->createBody();
   mServerBody->init( col, 0.0f, 0, this, mWorld );
   mServerBody->setTransform( getTransform() );
}

void PhysicsDestructible::_createActors()
{
   if ( !mWorld || mChunks.empty() )
      return;
   std::vector<S32> all;
   for ( S32 i = 0; i < S32( mChunks.size() ); i++ )
      all.push_back( i );
   for ( const std::vector<S32>& island : _islands( all ) )
      _makeActor( island, getTransform(), Point3F::Zero, Point3F::Zero, getPosition(), mDataBlock->dynamicWhole );
}

void PhysicsDestructible::_makeActor( const std::vector<S32>& island, const MatrixF& frame, const Point3F& linVel,
                                      const Point3F& angVel, const Point3F& parentCom, bool canMove )
{
   Actor a;
   a.chunks = island;
   F32 mass = 0.0f;
   Point3F com( 0, 0, 0 );
   for ( S32 c : island )
   {
      mass += mChunks[c].mass;
      com += mFracture.chunks[c].centre * mChunks[c].mass;
      a.anchored |= mChunks[c].anchored;
   }
   com /= getMax( mass, 0.0001f );

   // The chunks about the group's centre, placed there: the body's own frame
   // is the destructible's, carried along.
   PhysicsCollision* col = PHYSICSMGR->createCollision();
   MatrixF at( true );
   at.setPosition( com );
   std::vector<Point3F> pts;
   for ( S32 c : island )
   {
      const Chunk& chunk = mFracture.chunks[c];
      pts.resize( chunk.hull.size() );
      for ( size_t k = 0; k < pts.size(); k++ )
         pts[k] = chunk.hull[k] - com;
      col->addConvex( pts.data(), U32( pts.size() ), at );
   }
   a.body = PHYSICSMGR->createBody();
   a.body->init( col, a.anchored || !canMove ? 0.0f : mass, 0, this, mWorld );
   a.body->setTransform( frame );
   if ( a.body->isDynamic() )
   {
      a.body->setMaterial( mDataBlock->restitution, mDataBlock->dynamicFriction, mDataBlock->staticFriction );
      a.body->setDamping( mDataBlock->linearDamping, mDataBlock->angularDamping );
      a.body->setSleepThreshold( mDataBlock->linearSleepThreshold, mDataBlock->angularSleepThreshold );
      const Point3F v = linVel + mCross( angVel, a.body->getCMassPosition() - parentCom );
      a.body->setLinVelocity( v );
      a.body->setAngVelocity( angVel );
      a.lastVel = v;
   }
   a.pos = a.lastPos = frame.getPosition();
   a.rot = a.lastRot = QuatF( frame );
   const S32 index = S32( mActors.size() );
   for ( S32 c : island )
      mChunks[c].actor = index;
   mActors.push_back( a );
   mRenderXfms.push_back( frame );
}

std::vector<std::vector<S32>> PhysicsDestructible::_islands( const std::vector<S32>& chunks ) const
{
   std::vector<S32> mark( mChunks.size(), -1 );
   for ( S32 c : chunks )
      mark[c] = 0;
   std::vector<std::vector<S32>> adj( mChunks.size() );
   for ( size_t i = 0; i < mFracture.bonds.size(); i++ )
   {
      const Bond& b = mFracture.bonds[i];
      if ( mBondHealth[i] > 0.0f && mark[b.a] >= 0 && mark[b.b] >= 0 )
      {
         adj[b.a].push_back( b.b );
         adj[b.b].push_back( b.a );
      }
   }
   std::vector<std::vector<S32>> out;
   for ( S32 c : chunks )
   {
      if ( mark[c] != 0 )
         continue;
      std::vector<S32> island, todo( 1, c );
      mark[c] = 1;
      while ( !todo.empty() )
      {
         const S32 x = todo.back();
         todo.pop_back();
         island.push_back( x );
         for ( S32 y : adj[x] )
            if ( mark[y] == 0 )
            {
               mark[y] = 1;
               todo.push_back( y );
            }
      }
      out.push_back( island );
   }
   return out;
}

MatrixF PhysicsDestructible::_actorFrame( S32 actor ) const
{
   if ( actor < 0 || actor >= S32( mActors.size() ) || !mActors[actor].body )
      return getTransform();
   MatrixF m;
   mActors[actor].body->getTransform( &m );
   return m;
}

static F32 falloff( F32 dist, F32 minR, F32 maxR )
{
   if ( dist > maxR )
      return 0.0f;
   if ( dist <= minR )
      return 1.0f;
   return 1.0f - ( dist - minR ) / getMax( maxR - minR, 1e-6f );
}

bool PhysicsDestructible::_applyDamage( const Damage& d )
{
   bool broke = false;
   for ( size_t i = 0; i < mFracture.bonds.size(); i++ )
   {
      if ( mBondHealth[i] <= 0.0f )
         continue;
      const Bond& b = mFracture.bonds[i];
      Point3F world = b.centroid;
      _actorFrame( mChunks[b.a].actor ).mulP( world );
      mBondHealth[i] -= d.amount * falloff( ( world - d.center ).len(), d.minRadius, d.maxRadius );
      broke |= mBondHealth[i] <= 0.0f;
   }
   return broke;
}

void PhysicsDestructible::_split()
{
   bool made = false;
   const size_t count = mActors.size();
   for ( size_t ai = 0; ai < count; ai++ )
   {
      if ( mActors[ai].chunks.size() < 2 || !mActors[ai].body )
         continue;
      const std::vector<std::vector<S32>> islands = _islands( mActors[ai].chunks );
      if ( islands.size() < 2 )
         continue;
      PhysicsBody* old = mActors[ai].body;
      const MatrixF frame = _actorFrame( S32( ai ) );
      const bool dynamic = old->isDynamic();
      const Point3F v = dynamic ? old->getLinVelocity() : Point3F::Zero;
      const Point3F w = dynamic ? old->getAngVelocity() : Point3F::Zero;
      const Point3F com = old->getCMassPosition();
      mActors[ai].chunks.clear();
      mActors[ai].body = NULL;
      for ( const std::vector<S32>& island : islands )
         _makeActor( island, frame, v, w, com, true );
      delete old;
      made = true;
   }
   if ( !made )
      return;

   // Drop the emptied groups, renumbering the chunks'.
   std::vector<Actor> keep;
   std::vector<MatrixF> keepXfms;
   for ( size_t ai = 0; ai < mActors.size(); ai++ )
   {
      if ( mActors[ai].chunks.empty() )
         continue;
      for ( S32 c : mActors[ai].chunks )
         mChunks[c].actor = S32( keep.size() );
      keep.push_back( mActors[ai] );
      keepXfms.push_back( mRenderXfms[ai] );
   }
   mActors.swap( keep );
   mRenderXfms.swap( keepXfms );
   mBroken = true;
}

void PhysicsDestructible::_push( const Damage& d )
{
   if ( d.speed <= 0.0f )
      return;
   for ( Actor& a : mActors )
   {
      if ( !a.body || !a.body->isDynamic() )
         continue;
      const Point3F com = a.body->getCMassPosition();
      const F32 f = falloff( ( com - d.center ).len(), d.minRadius, d.maxRadius );
      if ( f <= 0.0f )
         continue;
      Point3F dir = com - d.center;
      if ( dir.lenSquared() > 1e-8f )
         dir.normalize();
      else
         dir.set( 0, 0, 1 );
      a.body->setSleeping( false );
      a.body->applyImpulse( com, dir * ( d.speed * f * a.body->getMass() ) );
   }
}

void PhysicsDestructible::damage( const Point3F& center, F32 minRadius, F32 maxRadius, F32 amount, F32 speed )
{
   if ( !isServerObject() )
   {
      Con::warnf( "PhysicsDestructible::damage - damage the server's object; clients follow it" );
      return;
   }
   if ( mDamage.size() >= 1023 )
   {
      Con::warnf( "PhysicsDestructible::damage - %s has had all the damage it keeps (1023)", getIdString() );
      return;
   }
   Damage d;
   d.center = center;
   d.minRadius = getMax( minRadius, 0.0f );
   d.maxRadius = getMax( maxRadius, d.minRadius );
   d.amount = amount;
   d.speed = getMax( speed, 0.0f );
   mDamage.push_back( d );
   mDamageApplied = mDamage.size();
   setMaskBits( DamageMask );
   if ( !mBroken && _applyDamage( d ) )
   {
      mBroken = true;
      SAFE_DELETE( mServerBody );
   }
}

S32 PhysicsDestructible::getBondCount() const
{
   S32 n = 0;
   for ( F32 h : mBondHealth )
      n += h > 0.0f ? 1 : 0;
   return n;
}

String PhysicsDestructible::getPieceInfo( S32 i ) const
{
   if ( i < 0 || i >= S32( mActors.size() ) || !mActors[i].body )
      return String();
   PhysicsBody* b = mActors[i].body;
   const Point3F com = b->getCMassPosition();
   const Point3F v = b->isDynamic() ? b->getLinVelocity() : Point3F::Zero;
   return String::ToString( "%g %g %g\t%g %g %g\t%g\t%d\t%d", com.x, com.y, com.z, v.x, v.y, v.z, b->getMass(),
                            S32( mActors[i].chunks.size() ), S32( b->isDynamic() ) );
}

void PhysicsDestructible::setTransform( const MatrixF& mat )
{
   Parent::setTransform( mat );
   if ( isServerObject() )
   {
      setMaskBits( TransformMask );
      if ( mServerBody )
         mServerBody->setTransform( mat );
      return;
   }
   if ( mBroken )
      return;
   for ( size_t i = 0; i < mActors.size(); i++ )
   {
      Actor& a = mActors[i];
      if ( a.body )
         a.body->setTransform( mat );
      a.pos = a.lastPos = mat.getPosition();
      a.rot = a.lastRot = QuatF( mat );
      mRenderXfms[i] = mat;
   }
}

U32 PhysicsDestructible::packUpdate( NetConnection* conn, U32 mask, BitStream* stream )
{
   U32 retMask = Parent::packUpdate( conn, mask, stream );
   if ( stream->writeFlag( mask & ( TransformMask | InitialUpdateMask ) ) )
      mathWrite( *stream, getTransform() );
   if ( stream->writeFlag( mask & ( DamageMask | InitialUpdateMask ) ) )
   {
      stream->writeRangedU32( mDamage.size(), 0, 1023 );
      for ( const Damage& d : mDamage )
      {
         mathWrite( *stream, d.center );
         stream->write( d.minRadius );
         stream->write( d.maxRadius );
         stream->write( d.amount );
         stream->write( d.speed );
      }
   }
   return retMask;
}

void PhysicsDestructible::unpackUpdate( NetConnection* conn, BitStream* stream )
{
   Parent::unpackUpdate( conn, stream );
   if ( stream->readFlag() )
   {
      MatrixF mat;
      mathRead( *stream, &mat );
      setTransform( mat );
   }
   if ( stream->readFlag() )
   {
      const U32 count = stream->readRangedU32( 0, 1023 );
      mDamage.setSize( count );
      for ( U32 i = 0; i < count; i++ )
      {
         Damage& d = mDamage[i];
         mathRead( *stream, &d.center );
         stream->read( &d.minRadius );
         stream->read( &d.maxRadius );
         stream->read( &d.amount );
         stream->read( &d.speed );
      }
      if ( mDamageApplied > count )
         mDamageApplied = 0;
   }
}

void PhysicsDestructible::processTick( const Move* move )
{
   Parent::processTick( move );
   if ( isServerObject() || !mWorld || mActors.empty() )
      return;

   // The server's damage not yet applied here.
   bool broke = false;
   while ( mDamageApplied < (U32)mDamage.size() )
   {
      const Damage& d = mDamage[mDamageApplied++];
      broke |= _applyDamage( d );
      if ( d.speed > 0.0f )
         mPushes.push_back( d );
   }

   // Pieces whose speed changed sharply hit something.
   if ( mDataBlock->impactThreshold > 0.0f && mDataBlock->impactDamage > 0.0f )
   {
      Vector<Damage> hits;
      for ( Actor& a : mActors )
      {
         if ( !a.body || !a.body->isDynamic() )
            continue;
         const Point3F v = a.body->getLinVelocity();
         Point3F dv = v - a.lastVel;
         a.lastVel = v;
         const F32 change = dv.len();
         if ( change <= mDataBlock->impactThreshold )
            continue;
         // The contact is on the side the change pushed away from.
         dv /= change;
         Damage d;
         d.center = a.body->getCMassPosition() - dv * ( mDataBlock->impactRadius * 0.5f );
         d.minRadius = 0.0f;
         d.maxRadius = mDataBlock->impactRadius;
         d.amount = ( change - mDataBlock->impactThreshold ) * mDataBlock->impactDamage;
         d.speed = 0.0f;
         hits.push_back( d );
      }
      for ( const Damage& d : hits )
         broke |= _applyDamage( d );
   }

   if ( broke )
      _split();
   if ( !mPushes.empty() )
   {
      for ( const Damage& d : mPushes )
         _push( d );
      mPushes.clear();
   }

   for ( size_t i = 0; i < mActors.size(); i++ )
   {
      Actor& a = mActors[i];
      a.lastPos = a.pos;
      a.lastRot = a.rot;
      const MatrixF frame = _actorFrame( S32( i ) );
      a.pos = frame.getPosition();
      a.rot.set( frame );
   }
   for ( const Actor& a : mActors )
      if ( a.body && a.body->isDynamic() )
      {
         _updateBounds();
         break;
      }
}

void PhysicsDestructible::interpolateTick( F32 delta )
{
   Parent::interpolateTick( delta );
   if ( isServerObject() )
      return;
   for ( size_t i = 0; i < mActors.size(); i++ )
   {
      const Actor& a = mActors[i];
      QuatF rot;
      rot.interpolate( a.rot, a.lastRot, delta );
      Point3F pos;
      pos.interpolate( a.pos, a.lastPos, delta );
      rot.setMatrix( &mRenderXfms[i] );
      mRenderXfms[i].setPosition( pos );
   }
}

void PhysicsDestructible::_updateBounds()
{
   Box3F world( Point3F( F32_MAX, F32_MAX, F32_MAX ), Point3F( -F32_MAX, -F32_MAX, -F32_MAX ), true );
   for ( size_t i = 0; i < mActors.size(); i++ )
   {
      const MatrixF frame = _actorFrame( S32( i ) );
      for ( S32 c : mActors[i].chunks )
      {
         Box3F b( mFracture.chunks[c].boundsMin, mFracture.chunks[c].boundsMax );
         frame.mul( b );
         world.intersect( b );
      }
   }
   if ( !world.isValidBox() )
      return;
   MatrixF toObject = getTransform();
   toObject.inverse();
   toObject.mul( world );
   mObjBox = world;
   Parent::setTransform( getTransform() );
}

bool PhysicsDestructible::castRay( const Point3F& start, const Point3F& end, RayInfo* info )
{
   if ( mBroken )
      return false;
   F32 t;
   Point3F n;
   if ( !mObjBox.collideLine( start, end, &t, &n ) )
      return false;
   info->t = t;
   info->normal = n;
   info->point.interpolate( start, end, t );
   info->object = this;
   info->material = NULL;
   return true;
}

void PhysicsDestructible::_initMaterials()
{
   StringTableEntry names[SurfaceCount] = { mDataBlock->outsideMaterial, mDataBlock->crackMaterial,
                                            mDataBlock->insideMaterial };
   for ( U32 s = 0; s < SurfaceCount; s++ )
   {
      SAFE_DELETE( mMaterials[s] );
      StringTableEntry name = names[s];
      if ( !name || !name[0] )
         continue;
      Material* mat = NULL;
      if ( !Sim::findObject( name, mat ) )
         mat = MaterialAsset::findMaterialDefinitionByAssetId( name );
      if ( !mat )
      {
         Con::warnf( "PhysicsDestructible - no material '%s'", name );
         continue;
      }
      mMaterials[s] = mat->createMatInstance();
      mMaterials[s]->init( MATMGR->getDefaultFeatures(), getGFXVertexFormat<VertexType>() );
      if ( !mMaterials[s]->isValid() )
         SAFE_DELETE( mMaterials[s] );
   }
}

void PhysicsDestructible::_initBuffers()
{
   mRanges.assign( mFracture.chunks.size() * SurfaceCount, Range() );
   U32 verts = 0, indices = 0;
   for ( const Chunk& c : mFracture.chunks )
      for ( U32 s = 0; s < SurfaceCount; s++ )
      {
         verts += U32( c.surfaces[s].verts.size() );
         indices += U32( c.surfaces[s].indices.size() );
      }
   if ( !verts || !indices )
      return;

   // Each chunk's indices count from its own first vertex (16 bits a chunk).
   mVB.set( GFX, verts, GFXBufferTypeStatic );
   mPB.set( GFX, indices, indices / 3, GFXBufferTypeStatic );
   VertexType* v = mVB.lock();
   U16* idx = NULL;
   mPB.lock( &idx );
   U32 vBase = 0, iBase = 0;
   for ( size_t ci = 0; ci < mFracture.chunks.size(); ci++ )
   {
      const Chunk& c = mFracture.chunks[ci];
      U32 chunkVerts = 0;
      for ( U32 s = 0; s < SurfaceCount; s++ )
      {
         const Mesh& m = c.surfaces[s];
         Range& r = mRanges[ci * SurfaceCount + s];
         r.startIndex = iBase;
         r.numPrims = U32( m.indices.size() / 3 );
         r.minVertex = vBase;
         for ( const Vertex& src : m.verts )
         {
            v->point = src.pos;
            v->normal = src.normal;
            v->T = src.tangent;
            v->B = mCross( src.normal, src.tangent );
            v->texCoord = src.uv;
            v->texCoord2 = src.uv;
            v++;
         }
         // Torque draws clockwise faces; the fracture's are anticlockwise.
         for ( size_t k = 0; k + 2 < m.indices.size(); k += 3 )
         {
            *idx++ = U16( m.indices[k] + chunkVerts );
            *idx++ = U16( m.indices[k + 2] + chunkVerts );
            *idx++ = U16( m.indices[k + 1] + chunkVerts );
         }
         iBase += U32( m.indices.size() );
         chunkVerts += U32( m.verts.size() );
      }
      for ( U32 s = 0; s < SurfaceCount; s++ )
      {
         mRanges[ci * SurfaceCount + s].minVertex = vBase;
         mRanges[ci * SurfaceCount + s].numVerts = chunkVerts;
      }
      vBase += chunkVerts;
   }
   mVB.unlock();
   mPB.unlock();
}

void PhysicsDestructible::prepRenderImage( SceneRenderState* state )
{
   if ( mFracture.chunks.empty() )
      return;
   if ( mVB.isNull() )
   {
      _initMaterials();
      _initBuffers();
      if ( mVB.isNull() )
         return;
   }

   RenderPassManager* pass = state->getRenderPass();
   BaseMatInstance* fallback[SurfaceCount] = {
      mMaterials[Outside],
      mMaterials[Crack] ? mMaterials[Crack] : mMaterials[Outside],
      mMaterials[Inside] ? mMaterials[Inside] : mMaterials[Outside] };

   // Before the pieces have bodies (no physics), the intact shape where it stands.
   const bool whole = mActors.empty();
   const S32 groups = whole ? 1 : S32( mActors.size() );
   for ( S32 g = 0; g < groups; g++ )
   {
      const MatrixF& xfm = whole ? getRenderTransform() : mRenderXfms[g];
      MatrixF* objectToWorld = pass->allocUniqueXform( xfm );
      Box3F box;
      const Point3F camera = state->getCameraPosition();
      const S32 chunkCount = whole ? S32( mFracture.chunks.size() ) : S32( mActors[g].chunks.size() );
      for ( S32 k = 0; k < chunkCount; k++ )
      {
         const S32 c = whole ? k : mActors[g].chunks[k];
         for ( U32 s = 0; s < SurfaceCount; s++ )
         {
            const Range& r = mRanges[c * SurfaceCount + s];
            if ( !r.numPrims )
               continue;
            BaseMatInstance* matInst = state->getOverrideMaterial(
               fallback[s] ? fallback[s] : MATMGR->getWarningMatInstance() );
            if ( !matInst )
               continue;
            MeshRenderInst* ri = pass->allocInst<MeshRenderInst>();
            ri->type = RenderPassManager::RIT_Mesh;
            Point3F centre = mFracture.chunks[c].centre;
            xfm.mulP( centre );
            ri->sortDistSq = ( centre - camera ).lenSquared();
            ri->objectToWorld = objectToWorld;
            ri->worldToCamera = pass->allocSharedXform( RenderPassManager::View );
            ri->projection = pass->allocSharedXform( RenderPassManager::Projection );
            if ( matInst->isForwardLit() )
            {
               LightQuery query;
               query.init( getWorldSphere() );
               query.getLights( ri->lights, 8 );
            }
            ri->matInst = matInst;
            ri->vertBuff = &mVB;
            ri->primBuff = &mPB;
            ri->prim = pass->allocPrim();
            ri->prim->type = GFXTriangleList;
            ri->prim->minIndex = 0;
            ri->prim->startIndex = r.startIndex;
            ri->prim->numPrimitives = r.numPrims;
            ri->prim->startVertex = r.minVertex;
            ri->prim->numVertices = r.numVerts;
            ri->defaultKey = matInst->getStateHint();
            ri->defaultKey2 = (U32)(uintptr_t)ri->vertBuff;
            pass->addInst( ri );
         }
      }
   }
}

//-----------------------------------------------------------------------------

DefineEngineMethod( PhysicsDestructible, damage, void,
   ( Point3F center, F32 minRadius, F32 maxRadius, F32 amount, F32 speed ), ( 0.0f ),
   "Damage it round a point (server object): full inside minRadius, falling to none at maxRadius. Bonds whose "
   "health runs out break, and the pieces round the point fly out from it at up to speed.\n"
   "@param center The point, in the world.\n"
   "@param minRadius Full damage within this, metres.\n"
   "@param maxRadius None beyond this, metres.\n"
   "@param amount Damage (bonds have the datablock's bondHealth).\n"
   "@param speed How fast the pieces round the point fly out from it, m/s at the centre (any mass)." )
{
   object->damage( center, minRadius, maxRadius, amount, speed );
}

DefineEngineMethod( PhysicsDestructible, isBroken, bool, (), ,
   "True once any bond between its pieces has broken; until then it is one whole object." )
{
   return object->isBroken();
}

DefineEngineMethod( PhysicsDestructible, getPieceCount, S32, (), ,
   "Separate pieces (rigid bodies) on this side: on a client, how many there are; on the server, none "
   "(clients simulate the pieces; use getClientObject in a single player game)." )
{
   return object->getPieceCount();
}

DefineEngineMethod( PhysicsDestructible, getChunkCount, S32, (), ,
   "How many pieces it was cut into: the smallest pieces it can break into (PhysicsDestructibleData.cells, "
   "less any the cut left empty)." )
{
   return object->getChunkCount();
}

DefineEngineMethod( PhysicsDestructible, getBondCount, S32, (), ,
   "How many bonds between touching pieces still hold. It falls as damage breaks them; 0 means every piece "
   "is loose." )
{
   return object->getBondCount();
}

DefineEngineMethod( PhysicsDestructible, getPieceInfo, String, ( S32 index ), ,
   "Piece @a index on this side (a client's object): its centre of mass, velocity, mass, chunk count and whether "
   "it moves, tab separated." )
{
   return object->getPieceInfo( index );
}
