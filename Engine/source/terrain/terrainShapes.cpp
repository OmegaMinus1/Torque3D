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

// Terrain shapes: hills, plateaus, roads, rivers and lakes laid over a
// TerrainBlock's heightmap, each a few numbers with Wyvill's falloff, after
// Genevaux et al. 2015 ("Terrain Modeling from Feature Primitives"). Each
// call reshapes the ground once (Torque keeps a heightmap, not the shapes)
// and is one step in the editors' undo manager.

#include "platform/platform.h"
#include "terrain/terrData.h"
#include "terrain/terrFile.h"
#include "environment/waterBlock.h"
#include "T3D/objectTypes.h"
#include "scene/sceneContainer.h"
#include "util/undo.h"
#include "console/engineAPI.h"
#include "console/simSet.h"
#include "core/strings/stringUnit.h"
#include "math/mMathFn.h"
#ifdef TORQUE_TOOLS
#include "gui/worldEditor/undoActions.h"
#endif

namespace
{
   /// 1 at 0, 0 from 1 on, smooth at both ends (steepest, 1.72, at 0.447).
   F32 wyvill( F32 u )
   {
      if ( u >= 1.0f )
         return 0.0f;
      const F32 a = 1.0f - u * u;
      return a * a * a;
   }

   /// How far a road's shoulders or a river's banks reach past its half width.
   F32 shoulder( F32 halfWidth )
   {
      return getMax( 4.0f, 2.0f * halfWidth );
   }

   const F32 kMaxHeight = 2047.0f;

   /// A grid rectangle's heights as they were, swapped back by undo and redo.
   class TerrainShapeUndo : public UndoAction
   {
      typedef UndoAction Parent;
   public:
      SimObjectPtr<TerrainBlock> mTerrain;
      Point2I mMin, mMax;
      Vector<U16> mHeights;

      TerrainShapeUndo( const UTF8* name ) : Parent( name ), mMin( 0, 0 ), mMax( 0, 0 ) {}

      void undo() override
      {
         TerrainBlock* t = mTerrain;
         if ( !t )
            return;
         Resource<TerrainFile> file = t->getFile();
         U32 i = 0;
         for ( S32 y = mMin.y; y <= mMax.y; y++ )
            for ( S32 x = mMin.x; x <= mMax.x; x++, i++ )
            {
               const U16 now = file->getHeight( x, y );
               file->setHeight( x, y, mHeights[i] );
               mHeights[i] = now;
            }
         t->updateGrid( mMin, mMax, true );
      }
      void redo() override { undo(); }
   };

   /// The terrain's frame: its world position, square size and grid size.
   struct Frame
   {
      Point3F origin;
      F32 square;
      S32 size;
   };

   Frame frameOf( TerrainBlock* t )
   {
      Frame f;
      f.origin = t->getPosition();
      f.square = t->getSquareSize();
      f.size = t->getBlockSize();
      return f;
   }

   /// The ground's world height at world (x, y), false off the terrain.
   bool groundAt( TerrainBlock* t, F32 x, F32 y, F32* z )
   {
      const Point3F o = t->getPosition();
      F32 h;
      if ( !t->getHeight( Point2F( x - o.x, y - o.y ), &h ) )
         return false;
      *z = o.z + h;
      return true;
   }

   /// Adds @a undo to the editors' undo manager (deleted if there's none)
   /// and marks the terrain for saving with the level.
   void submit( UndoAction* undo )
   {
      UndoManager* undoMan = NULL;
      if ( Sim::findObject( "EUndoManager", undoMan ) )
         undo->addToManager( undoMan );
      else
         delete undo;

      SimObject* editor = Sim::findObject( "ETerrainEditor" );
      if ( editor )
         editor->setDataField( StringTable->insert( "isDirty" ), NULL, "1" );
   }

   /// Reshapes the grid points within world rect [lo, hi]: shape(x, y, z)
   /// gives each its new world height from its current one. Returns the
   /// undo step (NULL if it's off the terrain), submitted unless told not.
   template<class Shape>
   UndoAction* reshape( TerrainBlock* t, const Point2F& lo, const Point2F& hi, const char* name, Shape shape,
                        bool submitIt = true )
   {
      const Frame f = frameOf( t );
      Point2I gmin( (S32)mFloor( ( lo.x - f.origin.x ) / f.square ), (S32)mFloor( ( lo.y - f.origin.y ) / f.square ) );
      Point2I gmax( (S32)mCeil( ( hi.x - f.origin.x ) / f.square ), (S32)mCeil( ( hi.y - f.origin.y ) / f.square ) );
      gmin.setMax( Point2I( 0, 0 ) );
      gmax.setMin( Point2I( f.size - 1, f.size - 1 ) );
      if ( gmin.x > gmax.x || gmin.y > gmax.y )
      {
         Con::warnf( "TerrainBlock::%s - it's off the terrain", name );
         return NULL;
      }

      Resource<TerrainFile> file = t->getFile();
      TerrainShapeUndo* undo = new TerrainShapeUndo( name );
      undo->mTerrain = t;
      undo->mMin = gmin;
      undo->mMax = gmax;
      undo->mHeights.reserve( ( gmax.x - gmin.x + 1 ) * ( gmax.y - gmin.y + 1 ) );
      for ( S32 y = gmin.y; y <= gmax.y; y++ )
         for ( S32 x = gmin.x; x <= gmax.x; x++ )
         {
            const U16 old = file->getHeight( x, y );
            undo->mHeights.push_back( old );
            const F32 z = f.origin.z + fixedToFloat( old );
            const F32 nz = shape( f.origin.x + x * f.square, f.origin.y + y * f.square, z );
            file->setHeight( x, y, floatToFixed( mClampF( nz - f.origin.z, 0.0f, kMaxHeight ) ) );
         }
      t->updateGrid( gmin, gmax, true );
      if ( submitIt )
         submit( undo );
      return undo;
   }

   /// A line's points from "x y x y ...", each with the ground's height
   /// under it (a river's never climbing from one point to the next).
   bool parseLine( TerrainBlock* t, const char* text, bool downhill, Vector<Point3F>& out )
   {
      const U32 n = StringUnit::getUnitCount( text, " \t\n" ) / 2;
      for ( U32 i = 0; i < n; i++ )
      {
         Point3F p( dAtof( StringUnit::getUnit( text, i * 2, " \t\n" ) ),
                    dAtof( StringUnit::getUnit( text, i * 2 + 1, " \t\n" ) ), 0.0f );
         if ( !groundAt( t, p.x, p.y, &p.z ) )
            p.z = out.empty() ? t->getPosition().z : out.last().z;
         if ( downhill && !out.empty() )
            p.z = getMin( p.z, out.last().z );
         out.push_back( p );
      }
      return out.size() >= 2;
   }

   /// The distance from (x, y) to the line and the line's height there.
   F32 nearestOnLine( const Vector<Point3F>& line, F32 x, F32 y, F32* height )
   {
      F32 best = F32_MAX;
      for ( U32 k = 0; k + 1 < line.size(); k++ )
      {
         const Point2F a( line[k].x, line[k].y ), b( line[k + 1].x, line[k + 1].y );
         const Point2F ab = b - a, ap = Point2F( x, y ) - a;
         const F32 u = mClampF( mDot( ap, ab ) / getMax( mDot( ab, ab ), 0.0001f ), 0.0f, 1.0f );
         const F32 d = ( ap - ab * u ).len();
         if ( d < best )
         {
            best = d;
            *height = line[k].z + ( line[k + 1].z - line[k].z ) * u;
         }
      }
      return best;
   }

   /// Copies @a from's water look (ripples, foam, colours, reflection; the
   /// WaterObject fields, not where it is) onto @a to, any water class.
   void copyWaterLook( WaterObject* from, WaterObject* to )
   {
      AbstractClassRep* scene = SceneObject::getStaticClassRep();
      const AbstractClassRep::FieldList& fields = WaterObject::getStaticClassRep()->mFieldList;
      for ( const AbstractClassRep::Field& f : fields )
      {
         if ( f.type >= AbstractClassRep::ARCFirstCustomField || scene->findField( f.pFieldname ) )
            continue;
         for ( U32 i = 0; i < f.elementCount; i++ )
         {
            char index[8];
            dSprintf( index, sizeof( index ), "%u", i );
            const char* array = f.elementCount > 1 ? index : NULL;
            const char* value = from->getDataField( f.pFieldname, array );
            if ( value )
               to->setDataField( f.pFieldname, array, value );
         }
      }
   }

   void lineBounds( const Vector<Point3F>& line, F32 reach, Point2F* lo, Point2F* hi )
   {
      lo->set( F32_MAX, F32_MAX );
      hi->set( -F32_MAX, -F32_MAX );
      for ( const Point3F& p : line )
      {
         lo->setMin( Point2F( p.x - reach, p.y - reach ) );
         hi->setMax( Point2F( p.x + reach, p.y + reach ) );
      }
   }
}

DefineEngineMethod( TerrainBlock, shapeHill, bool, ( Point2F center, F32 radius, F32 height ), ,
   "Raises the ground by height at center, fading to nothing at radius (a hollow if height is below 0); "
   "one undo step. Server object, world metres.\n"
   "@return false if it's off the terrain." )
{
   if ( radius <= 0.0f )
      return false;
   return NULL != reshape( object, center - Point2F( radius, radius ), center + Point2F( radius, radius ), "shapeHill",
      [&]( F32 x, F32 y, F32 z ) { return z + height * wyvill( ( Point2F( x, y ) - center ).len() / radius ); } );
}

DefineEngineMethod( TerrainBlock, shapePlateau, bool, ( Point2F center, F32 radius, F32 rise ), ,
   "Levels the ground to rise over its height at center, flat out to half the radius and fading back to the "
   "ground by radius; one undo step. Server object, world metres.\n"
   "@return false if it's off the terrain." )
{
   F32 level;
   if ( radius <= 0.0f || !groundAt( object, center.x, center.y, &level ) )
      return false;
   level += rise;
   const F32 half = radius * 0.5f;
   return NULL != reshape( object, center - Point2F( radius, radius ), center + Point2F( radius, radius ), "shapePlateau",
      [&]( F32 x, F32 y, F32 z ) {
         const F32 a = wyvill( getMax( 0.0f, ( Point2F( x, y ) - center ).len() - half ) / half );
         return z + a * ( level - z );
      } );
}

DefineEngineMethod( TerrainBlock, shapeRoad, bool, ( const char* points, F32 halfWidth ), ,
   "Levels a road along a line of points (\"x y x y ...\", the ground's heights under them): flat across "
   "halfWidth each side, easing back to the ground over shoulders as wide again (at least 4 m); one undo step. "
   "Server object, world metres.\n"
   "@return false if it's off the terrain or has fewer than two points." )
{
   Vector<Point3F> line;
   if ( halfWidth <= 0.0f || !parseLine( object, points, false, line ) )
      return false;
   const F32 sh = shoulder( halfWidth );
   Point2F lo, hi;
   lineBounds( line, halfWidth + sh, &lo, &hi );
   return NULL != reshape( object, lo, hi, "shapeRoad",
      [&]( F32 x, F32 y, F32 z ) {
         F32 yc;
         const F32 d = nearestOnLine( line, x, y, &yc );
         return z + wyvill( getMax( 0.0f, d - halfWidth ) / sh ) * ( yc - z );
      } );
}

DefineEngineMethod( TerrainBlock, shapeRiver, bool, ( const char* points, F32 halfWidth, F32 depth ), ,
   "Cuts a river bed depth deep along a line of points (\"x y x y ...\", source first: it never climbs "
   "downstream), halfWidth each side, with banks as wide again; one undo step. Server object, world metres.\n"
   "@return false if it's off the terrain or has fewer than two points." )
{
   Vector<Point3F> line;
   if ( halfWidth <= 0.0f || !parseLine( object, points, true, line ) )
      return false;
   const F32 sh = shoulder( halfWidth );
   Point2F lo, hi;
   lineBounds( line, halfWidth + sh, &lo, &hi );
   return NULL != reshape( object, lo, hi, "shapeRiver",
      [&]( F32 x, F32 y, F32 z ) {
         F32 yc;
         const F32 d = nearestOnLine( line, x, y, &yc );
         const F32 a = wyvill( getMax( 0.0f, d - halfWidth ) / sh );
         return z + a * ( yc - depth * wyvill( d / halfWidth ) - z );
      } );
}

DefineEngineMethod( TerrainBlock, shapeLake, F32,
   ( Point2F center, F32 radius, F32 depth, bool addWater, WaterObject* lookLike ), ( true, nullAsType<WaterObject*>() ),
   "Digs a lake: its water at the lowest of the ground round it (its rim, and the corners of its water's "
   "square) less 30 cm, so it never spills; a flat floor depth under the water out to half the radius, "
   "rising to the ground by radius. With addWater, a WaterBlock (named Lake...) fills it, added to the "
   "MissionGroup, looking like lookLike or else the level's first water (its ripples, colours and its "
   "foam, which shows along the shore where the water is shallow). One undo step for the ground. Server object, world metres.\n"
   "@return the water's height, or 0 if it's off the terrain." )
{
   if ( radius <= 0.0f || depth <= 0.0f )
      return 0.0f;
   // The rim and the square's edge: wherever the water's square shows
   // beyond the bowl, the ground there is above it.
   F32 lowest = F32_MAX;
   for ( S32 k = 0; k < 48; k++ )
   {
      const F32 a = k * M_2PI_F / 48.0f;
      F32 z;
      if ( groundAt( object, center.x + mCos( a ) * radius, center.y + mSin( a ) * radius, &z ) )
         lowest = getMin( lowest, z );
      const F32 s = -1.0f + 2.0f * ( k % 12 ) / 12.0f;
      const Point2F edge[4] = { Point2F( s, -1 ), Point2F( 1, s ), Point2F( -s, 1 ), Point2F( -1, -s ) };
      const Point2F e = center + edge[k / 12] * radius;
      if ( groundAt( object, e.x, e.y, &z ) )
         lowest = getMin( lowest, z );
   }
   if ( lowest == F32_MAX )
   {
      Con::warnf( "TerrainBlock::shapeLake - it's off the terrain" );
      return 0.0f;
   }
   const F32 level = lowest - 0.3f;
   const F32 floor = level - depth;
   const F32 half = radius * 0.5f;
   UndoAction* dig = reshape( object, center - Point2F( radius, radius ), center + Point2F( radius, radius ),
      "shapeLake",
      [&]( F32 x, F32 y, F32 z ) {
         const F32 a = wyvill( getMax( 0.0f, ( Point2F( x, y ) - center ).len() - half ) / half );
         return z + a * ( floor - z );
      }, false );
   if ( !dig )
      return 0.0f;

   // One undo step for the ground and its water.
   CompoundUndoAction* undo = new CompoundUndoAction( "shapeLake" );
   undo->addAction( dig );

   if ( addWater )
   {
      WaterBlock* water = new WaterBlock;
      if ( !lookLike )
      {
         Vector<SceneObject*> waters;
         if ( object->getContainer() )
            object->getContainer()->findObjectList( WaterObjectType, &waters );
         for ( SceneObject* w : waters )
            if ( !lookLike && w->isServerObject() )
               lookLike = dynamic_cast<WaterObject*>( w );
      }
      if ( lookLike )
         copyWaterLook( lookLike, water );
      MatrixF xfm( true );
      xfm.setPosition( Point3F( center.x, center.y, level ) );
      water->setTransform( xfm );
      water->setScale( Point3F( radius * 2.0f, radius * 2.0f, ( depth + 1.0f ) * 2.0f ) );
      if ( !water->registerObject( Sim::getUniqueName( "Lake" ).c_str() ) )
         delete water;
      else
      {
         SimSet* group = NULL;
         if ( Sim::findObject( "MissionGroup", group ) )
            group->addObject( water );
#ifdef TORQUE_TOOLS
         MECreateUndoAction* made = new MECreateUndoAction( "shapeLake water" );
         made->addObject( water );
         undo->addAction( made );
#endif
      }
   }
   submit( undo );
   return level;
}
