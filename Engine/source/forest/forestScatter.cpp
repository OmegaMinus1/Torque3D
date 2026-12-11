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

// Forest::scatter: a rule strewing one ForestItemData over an area of the
// ground, cell by cell: so many a hectare, each copy turned and sized at
// random between two sizes, only where the ground is no steeper than a slope,
// between two heights and (if asked) out of water. Each 16 m cell's copies
// come from the seed and the cell's place, so the same rule over the same
// area makes the same copies. One undo step in the editors' undo manager.

#include "platform/platform.h"
#include "forest/forest.h"
#include "forest/forestDataFile.h"
#include "forest/forestItem.h"
#include "environment/waterObject.h"
#include "scene/sceneContainer.h"
#include "collision/collision.h"
#include "T3D/objectTypes.h"
#include "util/undo.h"
#include "console/engineAPI.h"
#include "math/mMathFn.h"

namespace
{
   /// The items one scatter added, taken out by undo and put back by redo.
   class ForestScatterUndo : public UndoAction
   {
      typedef UndoAction Parent;
   public:
      SimObjectPtr<Forest> mForest;
      Vector<ForestItem> mItems;          ///< Their data held as datablock ids.

      ForestScatterUndo() : Parent( "Forest scatter" ) {}

      static void refresh( Forest* forest )
      {
         forest->updateCollision();
         if ( forest->getClientObject() )
            ( (Forest*)forest->getClientObject() )->updateCollision();
      }

      void undo() override
      {
         Forest* forest = mForest;
         if ( !forest )
            return;
         for ( S32 i = mItems.size() - 1; i >= 0; i-- )
            forest->getData()->removeItem( mItems[i].getKey(), mItems[i].getPosition() );
         refresh( forest );
      }

      void redo() override
      {
         Forest* forest = mForest;
         if ( !forest )
            return;
         for ( const ForestItem& item : mItems )
         {
            ForestItemData* data;
            if ( Sim::findObject( (SimObjectId)(uintptr_t)item.getData(), data ) )
               forest->getData()->addItem( item.getKey(), data, item.getTransform(), item.getScale() );
         }
         refresh( forest );
      }
   };

   /// The scatter's own random sequence: the same seed, the same numbers.
   struct Lcg
   {
      U32 s;
      Lcg( S32 cx, S32 cy, S32 seed )
      {
         s = ( U32( cx ) * 73856093u ) ^ ( U32( cy ) * 19349663u ) ^ ( U32( seed ) * 83492791u );
         for ( S32 k = 0; k < 4; k++ )
            next();
      }
      F32 next()
      {
         s = s * 1103515245u + 12345u;
         return F32( ( s >> 8 ) & 0xffffff ) / 16777216.0f;
      }
   };

   /// True if a WaterObject covers @a p.
   bool inWater( SceneContainer* container, const Point3F& p )
   {
      Vector<SceneObject*> found;
      const Box3F box( p - Point3F( 0.1f, 0.1f, 0.1f ), p + Point3F( 0.1f, 0.1f, 0.1f ) );
      container->findObjectList( box, WaterObjectType, &found );
      for ( SceneObject* obj : found )
      {
         WaterObject* water = dynamic_cast<WaterObject*>( obj );
         if ( water && water->isUnderwater( p ) )
            return true;
      }
      return false;
   }
}

DefineEngineMethod( Forest, scatter, S32,
   ( ForestItemData* data, Point2F areaMin, Point2F areaMax, F32 perHectare, F32 sizeMin, F32 sizeMax,
     F32 slopeMax, F32 heightMin, F32 heightMax, bool outOfWater, S32 seed ),
   ( 1.0f, 1.0f, 30.0f, -100000.0f, 100000.0f, true, 1 ),
   "Strews a ForestItemData over the ground in the world rectangle areaMin - areaMax by rule: perHectare copies "
   "(10,000 square metres), each turned at random and sized between sizeMin and sizeMax, only where the ground "
   "(terrain) is no steeper than slopeMax degrees, between heightMin and heightMax, and out of water if "
   "outOfWater. The copies come from seed and their 16 m cell, so a rule makes the same copies each time. One "
   "undo step. Server object.\n"
   "@return how many it placed." )
{
   if ( !data || !object->getData() || perHectare <= 0.0f )
      return 0;
   SceneContainer* container = object->getContainer();
   if ( !container )
      return 0;

   const F32 cell = 16.0f;
   const F32 perCell = perHectare * cell * cell / 10000.0f;
   const F32 cosMax = mCos( mDegToRad( mClampF( slopeMax, 0.0f, 90.0f ) ) );
   const Point2F lo( getMin( areaMin.x, areaMax.x ), getMin( areaMin.y, areaMax.y ) );
   const Point2F hi( getMax( areaMin.x, areaMax.x ), getMax( areaMin.y, areaMax.y ) );
   const S32 cx0 = (S32)mFloor( lo.x / cell ), cx1 = (S32)mFloor( hi.x / cell );
   const S32 cy0 = (S32)mFloor( lo.y / cell ), cy1 = (S32)mFloor( hi.y / cell );

   ForestScatterUndo* undo = new ForestScatterUndo;
   undo->mForest = object;
   for ( S32 cy = cy0; cy <= cy1; cy++ )
      for ( S32 cx = cx0; cx <= cx1; cx++ )
      {
         Lcg rng( cx, cy, seed );
         S32 tries = (S32)perCell;
         if ( rng.next() < perCell - tries )
            tries++;
         for ( S32 k = 0; k < tries; k++ )
         {
            const Point2F p( ( cx + rng.next() ) * cell, ( cy + rng.next() ) * cell );
            const F32 rot = rng.next() * M_2PI_F;
            const F32 size = sizeMin + ( sizeMax - sizeMin ) * rng.next();
            if ( p.x < lo.x || p.x > hi.x || p.y < lo.y || p.y > hi.y )
               continue;
            RayInfo ri;
            if ( !container->castRay( Point3F( p.x, p.y, 10000.0f ), Point3F( p.x, p.y, -10000.0f ),
                                      TerrainObjectType, &ri ) )
               continue;
            if ( ri.normal.z < cosMax || ri.point.z < heightMin || ri.point.z > heightMax )
               continue;
            if ( outOfWater && inWater( container, ri.point + Point3F( 0, 0, 0.05f ) ) )
               continue;
            ForestItem item = object->getData()->addItem( data, ri.point, rot, size );
            item.setData( (ForestItemData*)(uintptr_t)data->getId() );
            undo->mItems.push_back( item );
         }
      }

   const S32 placed = undo->mItems.size();
   ForestScatterUndo::refresh( object );
   UndoManager* undoMan = NULL;
   if ( placed > 0 && Sim::findObject( "EUndoManager", undoMan ) )
      undo->addToManager( undoMan );
   else
      delete undo;
   return placed;
}
