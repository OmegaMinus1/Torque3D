//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

#include "core/strings/unicode.h"
#include "math/mMath.h"
#include "windowManager/sdl/sdlWindow.h"
#include "windowManager/sdl/sdlWindowMgr.h"
#include "windowManager/sdl/sdlCursorController.h"
#include "platform/platformBusy.h"
#include "platform/threads/thread.h"
#include "platform/platformInput.h"
#include "console/engineAPI.h"
#include "gfx/bitmap/gBitmap.h"

#include "SDL.h"
#include "SDL_syswm.h"

#if defined(TORQUE_OS_LINUX)
#include <dlfcn.h>
#endif

static struct { U32 id; SDL_SystemCursor resourceID; SDL_Cursor *cursor;} sgCursorShapeMap[]=
{
   { PlatformCursorController::curArrow,       SDL_SYSTEM_CURSOR_ARROW  ,     NULL },
   { PlatformCursorController::curWait,        SDL_SYSTEM_CURSOR_WAIT,        NULL },
   { PlatformCursorController::curPlus,        SDL_SYSTEM_CURSOR_CROSSHAIR,   NULL },
   { PlatformCursorController::curResizeVert,  SDL_SYSTEM_CURSOR_SIZEWE,      NULL },
   { PlatformCursorController::curResizeHorz,  SDL_SYSTEM_CURSOR_SIZENS,      NULL },
   { PlatformCursorController::curResizeAll,   SDL_SYSTEM_CURSOR_SIZEALL,     NULL },
   { PlatformCursorController::curIBeam,       SDL_SYSTEM_CURSOR_IBEAM,       NULL },
   { PlatformCursorController::curResizeNESW,  SDL_SYSTEM_CURSOR_SIZENESW,    NULL },
   { PlatformCursorController::curResizeNWSE,  SDL_SYSTEM_CURSOR_SIZENWSE,    NULL },
   { PlatformCursorController::curHand,        SDL_SYSTEM_CURSOR_HAND,        NULL },
   { PlatformCursorController::curWaitArrow,   SDL_SYSTEM_CURSOR_WAITARROW,   NULL },
   { PlatformCursorController::curNoNo,        SDL_SYSTEM_CURSOR_NO,          NULL },
};

//-----------------------------------------------------------------------------
// The startup cursor: the Torque3D logo, three 3D T's, spinning.
//
// Like an animated cursor in the author's earlier engine, each frame is its own SDL color cursor,
// and the frame shown follows the time since the animation started.
//
// The frames come from the logo the main menu shows ($Core::startupCursorImage,
// by default data/UI/images/Torque_3D_logo.png). That logo is an isometric 3D
// figure whose faces have three shades, one for each way a face can point. The
// figure turns about the line of sight while the light stays put, so every face
// is lit again for its new direction each frame: it reads as a solid object
// turning, not a flat picture. The figure has three-way symmetry, so a third of
// a turn brings back the logo exactly and the animation loops seamlessly.
// Without that image, a flat T logo drawn here is used instead.
//-----------------------------------------------------------------------------

namespace
{
   const S32 kLogoSize     = 64;    // pixels a side; the hot spot is the middle
   const S32 kLogoEdge     = kLogoSize / 32;   // outline width, in pixels
   const S32 kLogoFrames   = 12;    // frames in a third of a turn
   const U32 kLogoFrameMs  = 50;    // 20 frames a second: a full turn in 1.8 s
   const S32 kLogoSamples  = 4;     // 4 x 4 samples a pixel, for smooth edges

   SDL_Cursor* sgLogoFrames[kLogoFrames] = { NULL };
   bool        sgLogoBuilt         = false;
   bool        sgLogoActive        = false;
   bool        sgLogoStartedOnce   = false;

   // Who is waiting on a load. The logo spins while anyone is: startup (until
   // the main menu or a load finishes), and each loading screen while it shows.
   S32         sgLogoHolds         = 0;
   bool        sgLogoStartupHold   = false;
   S32         sgLogoFrame         = -1;
   U32         sgLogoStartMs       = 0;

   // The shape the GUI last asked for, put back when the logo stops.
   SDL_Cursor* sgRequestedCursor   = NULL;

   inline bool inRect( F32 x, F32 y, F32 x0, F32 x1, F32 y0, F32 y1, F32 grow )
   {
      return x >= x0 - grow && x <= x1 + grow && y >= y0 - grow && y <= y1 + grow;
   }

   // Logo space: the centre is 0,0, +y points up, a unit is a pixel. One T points
   // up, its crossbar outermost and its stem running into the hub; the other two
   // are the same T turned 120 and 240 degrees. grow fattens the shape, for the
   // outline.
   bool inLogo( F32 x, F32 y, F32 grow )
   {
      if ( x * x + y * y <= ( 3.25f + grow ) * ( 3.25f + grow ) )
         return true;

      static const F32 c[3] = { 1.0f, -0.5f, -0.5f };
      static const F32 s[3] = { 0.0f,  0.8660254f, -0.8660254f };
      for ( S32 k = 0; k < 3; ++k )
      {
         const F32 u = x * c[k] + y * s[k];
         const F32 v = -x * s[k] + y * c[k];
         if ( inRect( u, v, -6.0f, 6.0f, 8.5f, 12.75f, grow ) ||   // crossbar
              inRect( u, v, -2.0f, 2.0f, 0.0f,  8.5f,  grow ) )    // stem
            return true;
      }
      return false;
   }

   // One frame, ARGB8888 with straight alpha: the logo turned clockwise by
   // 'turn' radians, filled in Torque orange-red lit from above, outlined dark.
   void drawLogoFrame( U32* px, F32 turn )
   {
      const F32 ct = mCos( turn ), st = mSin( turn );
      const F32 outline = 1.5f;
      const F32 half = kLogoSize * 0.5f;
      const F32 step = 1.0f / kLogoSamples;
      const F32 perPixel = 1.0f / ( kLogoSamples * kLogoSamples );

      for ( S32 j = 0; j < kLogoSize; ++j )
      {
         // Light from above: brighter at the top of the cursor, darker below.
         const F32 t = ( j + 0.5f ) / kLogoSize;
         const F32 fillR = 245.0f + ( 176.0f - 245.0f ) * t;
         const F32 fillG =  98.0f + (  32.0f -  98.0f ) * t;
         const F32 fillB =  40.0f + (  22.0f -  40.0f ) * t;
         const F32 edgeR = 24.0f, edgeG = 20.0f, edgeB = 20.0f;

         for ( S32 i = 0; i < kLogoSize; ++i )
         {
            F32 fill = 0.0f, shape = 0.0f;
            for ( S32 sy = 0; sy < kLogoSamples; ++sy )
               for ( S32 sx = 0; sx < kLogoSamples; ++sx )
               {
                  // The flat logo is laid out on a 32 pixel grid: scale to it.
                  const F32 x = ( i + ( sx + 0.5f ) * step - half ) * ( 32.0f / kLogoSize );
                  const F32 y = ( half - ( j + ( sy + 0.5f ) * step ) ) * ( 32.0f / kLogoSize );
                  // Back into logo space: undo the clockwise turn.
                  const F32 lx = x * ct - y * st;
                  const F32 ly = x * st + y * ct;
                  if ( inLogo( lx, ly, outline ) )
                  {
                     shape += perPixel;
                     if ( inLogo( lx, ly, 0.0f ) )
                        fill += perPixel;
                  }
               }

            U32 argb = 0;
            if ( shape > 0.0f )
            {
               const F32 edge = shape - fill;
               const F32 r = ( fillR * fill + edgeR * edge ) / shape;
               const F32 g = ( fillG * fill + edgeG * edge ) / shape;
               const F32 b = ( fillB * fill + edgeB * edge ) / shape;
               const U32 a = (U32)mClampF( shape * 255.0f + 0.5f, 0.0f, 255.0f );
               argb = ( a << 24 ) | ( (U32)mClampF( r + 0.5f, 0.0f, 255.0f ) << 16 ) |
                      ( (U32)mClampF( g + 0.5f, 0.0f, 255.0f ) << 8 ) |
                        (U32)mClampF( b + 0.5f, 0.0f, 255.0f );
            }
            px[ j * kLogoSize + i ] = argb;
         }
      }
   }

   // The menu logo, ready to turn: each pixel's coverage and which of the three
   // face directions it shows, and the lighting that gives those faces their
   // shades.
   struct Logo3D
   {
      Vector<U8> alpha;       // coverage, 0..255
      Vector<U8> face;        // 0..2: which face direction
      S32 w, h;
      F32 cx, cy;             // the centre of the figure's symmetry, in pixels
      F32 scale;              // cursor pixels a logo pixel
      F32 faceAngle[3];       // where each face's normal points on screen, radians
      F32 lightA[3], lightB[3], lightC[3];   // shade(phi) = A + B cos phi + C sin phi, per channel
   };

   inline F32 lum( const U8* p ) { return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; }

   // rgba: straight-alpha RGBA8 rows of 'pitch' bytes. Finds the logo's mark (the
   // first shape from the left, before the lettering), sorts its pixels into
   // three shades, and works out the figure's centre and how its faces map onto
   // each other under a third of a turn. False if it isn't that kind of figure.
   bool prepareLogo3D( const U8* rgba, S32 w, S32 h, S32 pitch, Logo3D& out )
   {
      const U8 kSolid = 64, kClear = 16;
      #define LOGO_PX(x, y) ( rgba + (y) * pitch + (x) * 4 )

      // The columns of the mark: from the first solid column to the first run of
      // three clear columns after it.
      S32 x0 = -1, x1 = w;
      for ( S32 x = 0; x < w; ++x )
      {
         U8 most = 0;
         for ( S32 y = 0; y < h; ++y )
            most = getMax( most, LOGO_PX( x, y )[3] );
         if ( x0 < 0 )
         {
            if ( most >= kSolid ) x0 = x;
         }
         else if ( most < kClear )
         {
            bool gap = true;
            for ( S32 k = x + 1; k < x + 3 && k < w && gap; ++k )
               for ( S32 y = 0; y < h; ++y )
                  if ( LOGO_PX( k, y )[3] >= kClear ) { gap = false; break; }
            if ( gap ) { x1 = x; break; }
         }
      }
      if ( x0 < 0 )
         return false;

      S32 y0 = h, y1 = 0;
      for ( S32 y = 0; y < h; ++y )
         for ( S32 x = x0; x < x1; ++x )
            if ( LOGO_PX( x, y )[3] >= kClear ) { y0 = getMin( y0, y ); y1 = getMax( y1, y + 1 ); }
      if ( y1 - y0 < 8 || x1 - x0 < 8 )
         return false;

      out.w = x1 - x0;
      out.h = y1 - y0;
      const S32 n = out.w * out.h;
      out.alpha.setSize( n );
      out.face.setSize( n );

      // Three shades: k-means on brightness over the solid pixels.
      F32 centre[3] = { 255.0f, 127.0f, 0.0f };
      F32 lo = 255.0f, hi = 0.0f;
      for ( S32 y = y0; y < y1; ++y )
         for ( S32 x = x0; x < x1; ++x )
            if ( LOGO_PX( x, y )[3] >= 200 ) { const F32 l = lum( LOGO_PX( x, y ) ); lo = getMin( lo, l ); hi = getMax( hi, l ); }
      if ( hi - lo < 24.0f )
         return false;
      centre[0] = lo; centre[1] = ( lo + hi ) * 0.5f; centre[2] = hi;

      F32 mean[3][3];
      for ( S32 iter = 0; iter < 16; ++iter )
      {
         F32 sum[3] = { 0, 0, 0 }, rgb[3][3] = { { 0 } }, cnt[3] = { 0, 0, 0 };
         for ( S32 y = y0; y < y1; ++y )
            for ( S32 x = x0; x < x1; ++x )
            {
               const U8* p = LOGO_PX( x, y );
               if ( p[3] < 200 ) continue;
               const F32 l = lum( p );
               S32 best = 0;
               for ( S32 k = 1; k < 3; ++k )
                  if ( mFabs( l - centre[k] ) < mFabs( l - centre[best] ) ) best = k;
               sum[best] += l; cnt[best] += 1.0f;
               for ( S32 c = 0; c < 3; ++c ) rgb[best][c] += p[c];
            }
         for ( S32 k = 0; k < 3; ++k )
         {
            if ( cnt[k] < 1.0f )
               return false;                       // not three shades
            centre[k] = sum[k] / cnt[k];
            for ( S32 c = 0; c < 3; ++c ) mean[k][c] = rgb[k][c] / cnt[k];
         }
      }

      // Every pixel: its coverage and its nearest shade. Centre and size too.
      F32 wsum = 0.0f, wx = 0.0f, wy = 0.0f;
      for ( S32 y = 0; y < out.h; ++y )
         for ( S32 x = 0; x < out.w; ++x )
         {
            const U8* p = LOGO_PX( x0 + x, y0 + y );
            const S32 i = y * out.w + x;
            out.alpha[i] = p[3];
            S32 best = 0;
            F32 bestD = 1e30f;
            for ( S32 k = 0; k < 3; ++k )
            {
               const F32 dr = p[0] - mean[k][0], dg = p[1] - mean[k][1], db = p[2] - mean[k][2];
               const F32 d = dr * dr + dg * dg + db * db;
               if ( d < bestD ) { bestD = d; best = k; }
            }
            out.face[i] = (U8)best;
            const F32 a = p[3] / 255.0f;
            wsum += a; wx += a * ( x + 0.5f ); wy += a * ( y + 0.5f );
         }
      #undef LOGO_PX
      if ( wsum <= 0.0f )
         return false;
      // A figure with three-way symmetry balances on its centre of symmetry.
      out.cx = wx / wsum;
      out.cy = wy / wsum;

      F32 radius = 0.0f;
      for ( S32 y = 0; y < out.h; ++y )
         for ( S32 x = 0; x < out.w; ++x )
            if ( out.alpha[y * out.w + x] >= 32 )
               radius = getMax( radius, mSqrt( mSquared( x + 0.5f - out.cx ) + mSquared( y + 0.5f - out.cy ) ) );
      if ( radius < 4.0f )
         return false;
      out.scale = ( kLogoSize * 0.5f - kLogoEdge ) / radius;   // room for the outline

      // Turn the figure a third of a turn: which shade lands on which?
      S32 votes[3][3] = { { 0 } };
      const F32 c120 = -0.5f, s120 = 0.8660254f;
      for ( S32 y = 0; y < out.h; ++y )
         for ( S32 x = 0; x < out.w; ++x )
         {
            const S32 i = y * out.w + x;
            if ( out.alpha[i] < 200 ) continue;
            const F32 u = x + 0.5f - out.cx, v = out.cy - ( y + 0.5f );         // +v is up
            const F32 ru = u * c120 - v * s120, rv = u * s120 + v * c120;       // anticlockwise
            const S32 tx = (S32)mFloor( out.cx + ru ), ty = (S32)mFloor( out.cy - rv );
            if ( tx < 0 || ty < 0 || tx >= out.w || ty >= out.h ) continue;
            const S32 j = ty * out.w + tx;
            if ( out.alpha[j] >= 200 )
               ++votes[out.face[i]][out.face[j]];
         }
      S32 next[3];
      for ( S32 k = 0; k < 3; ++k )
      {
         next[k] = 0;
         for ( S32 m = 1; m < 3; ++m )
            if ( votes[k][m] > votes[k][next[k]] ) next[k] = m;
      }
      // It must be a three-cycle, or the turn doesn't carry faces onto faces.
      if ( next[0] == 0 || next[next[0]] == 0 || next[next[next[0]]] != 0 )
         return false;

      // A face turned a third of a turn anticlockwise faces where the face it
      // lands on faced: give the faces normals a third of a turn apart that way.
      S32 k = 2;                                   // the brightest shade, lit from above
      for ( S32 m = 0; m < 3; ++m, k = next[k] )
         out.faceAngle[k] = M_HALFPI_F + m * ( M_2PI_F / 3.0f );

      // The light that gives the three faces exactly their shades:
      // shade(phi) = A + B cos phi + C sin phi through the three samples.
      for ( S32 c = 0; c < 3; ++c )
      {
         F32 a = 0.0f, b = 0.0f, d = 0.0f;
         for ( S32 m = 0; m < 3; ++m )
         {
            a += mean[m][c];
            b += mean[m][c] * mCos( out.faceAngle[m] );
            d += mean[m][c] * mSin( out.faceAngle[m] );
         }
         out.lightA[c] = a / 3.0f;
         out.lightB[c] = b * 2.0f / 3.0f;
         out.lightC[c] = d * 2.0f / 3.0f;
      }
      return true;
   }

   // One frame, ARGB8888 with straight alpha: the figure turned 'turn' radians
   // anticlockwise (negative is clockwise), its faces lit for where they now
   // point, with a soft dark outline so it shows on light backgrounds.
   void drawLogo3DFrame( const Logo3D& logo, U32* px, F32 turn )
   {
      const F32 ct = mCos( turn ), st = mSin( turn );
      const F32 half = kLogoSize * 0.5f;
      const F32 step = 1.0f / kLogoSamples;
      const F32 perSample = 1.0f / ( kLogoSamples * kLogoSamples );

      F32 shade[3][3];
      for ( S32 k = 0; k < 3; ++k )
      {
         const F32 phi = logo.faceAngle[k] + turn;
         for ( S32 c = 0; c < 3; ++c )
            shade[k][c] = mClampF( logo.lightA[c] + logo.lightB[c] * mCos( phi ) + logo.lightC[c] * mSin( phi ), 0.0f, 255.0f );
      }

      static F32 cover[kLogoSize * kLogoSize];      // static: 64 KB is a lot of stack
      static F32 rgb[kLogoSize * kLogoSize][3];
      for ( S32 j = 0; j < kLogoSize; ++j )
         for ( S32 i = 0; i < kLogoSize; ++i )
         {
            F32 a = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
            for ( S32 sy = 0; sy < kLogoSamples; ++sy )
               for ( S32 sx = 0; sx < kLogoSamples; ++sx )
               {
                  const F32 u = i + ( sx + 0.5f ) * step - half;
                  const F32 v = half - ( j + ( sy + 0.5f ) * step );
                  // Back into the logo: undo the turn, then the scale.
                  const F32 lu = ( u * ct + v * st ) / logo.scale;
                  const F32 lv = ( -u * st + v * ct ) / logo.scale;
                  const S32 x = (S32)mFloor( logo.cx + lu ), y = (S32)mFloor( logo.cy - lv );
                  if ( x < 0 || y < 0 || x >= logo.w || y >= logo.h ) continue;
                  const S32 idx = y * logo.w + x;
                  const F32 sa = logo.alpha[idx] * ( perSample / 255.0f );
                  if ( sa <= 0.0f ) continue;
                  const F32* sh = shade[logo.face[idx]];
                  a += sa; r += sh[0] * sa; g += sh[1] * sa; b += sh[2] * sa;
               }
            const S32 o = j * kLogoSize + i;
            cover[o] = a;
            rgb[o][0] = r; rgb[o][1] = g; rgb[o][2] = b;   // premultiplied
         }

      // A thin dark outline under the figure, then the figure over it.
      const F32 edgeR = 24.0f, edgeG = 14.0f, edgeB = 20.0f, edgeA = 0.6f;
      for ( S32 j = 0; j < kLogoSize; ++j )
         for ( S32 i = 0; i < kLogoSize; ++i )
         {
            F32 halo = 0.0f;
            for ( S32 dy = -kLogoEdge; dy <= kLogoEdge; ++dy )
               for ( S32 dx = -kLogoEdge; dx <= kLogoEdge; ++dx )
               {
                  const S32 x = i + dx, y = j + dy;
                  if ( x >= 0 && y >= 0 && x < kLogoSize && y < kLogoSize )
                     halo = getMax( halo, cover[y * kLogoSize + x] );
               }
            halo *= edgeA;

            const S32 o = j * kLogoSize + i;
            const F32 fa = mClampF( cover[o], 0.0f, 1.0f );
            const F32 a = fa + halo * ( 1.0f - fa );
            U32 argb = 0;
            if ( a > 0.0f )
            {
               const F32 under = halo * ( 1.0f - fa );
               const F32 r = ( rgb[o][0] + edgeR * under ) / a;
               const F32 g = ( rgb[o][1] + edgeG * under ) / a;
               const F32 b = ( rgb[o][2] + edgeB * under ) / a;
               argb = ( (U32)mClampF( a * 255.0f + 0.5f, 0.0f, 255.0f ) << 24 ) |
                      ( (U32)mClampF( r + 0.5f, 0.0f, 255.0f ) << 16 ) |
                      ( (U32)mClampF( g + 0.5f, 0.0f, 255.0f ) << 8 ) |
                        (U32)mClampF( b + 0.5f, 0.0f, 255.0f );
            }
            px[o] = argb;
         }
   }

   // The menu's logo as a Logo3D, or false to use the flat T's.
   bool loadLogo3D( Logo3D& logo )
   {
      const char* file = Con::getVariable( "$Core::startupCursorImage", "data/UI/images/Torque_3D_logo.png" );
      if ( !file || !file[0] )
         return false;
      Resource<GBitmap> img = GBitmap::load( Torque::Path( file ) );
      if ( img == NULL )
         return false;

      GBitmap* bmp = img;
      GBitmap copy;
      if ( bmp->getFormat() != GFXFormatR8G8B8A8 )
      {
         if ( !bmp->getHasTransparency() )
            return false;                          // the mark is found by its transparency
         copy = *bmp;
         if ( !copy.setFormat( GFXFormatR8G8B8A8 ) )
            return false;
         bmp = &copy;
      }
      if ( !prepareLogo3D( bmp->getAddress( 0, 0 ), bmp->getWidth(), bmp->getHeight(), bmp->getWidth() * 4, logo ) )
      {
         Con::warnf( "PlatformCursorControllerSDL - %s isn't a three-way logo; using the flat startup cursor", file );
         return false;
      }
      return true;
   }

   bool buildLogoFrames()
   {
      if ( sgLogoBuilt )
         return true;

      Logo3D logo;
      const bool solid = loadLogo3D( logo );

      Vector<U32> px;
      px.setSize( kLogoSize * kLogoSize );
      for ( S32 f = 0; f < kLogoFrames; ++f )
      {
         // A third of a turn, clockwise, over the frames.
         const F32 turn = M_2PI_F / 3.0f * f / kLogoFrames;
         if ( solid )
            drawLogo3DFrame( logo, px.address(), -turn );
         else
            drawLogoFrame( px.address(), turn );
         SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom( px.address(), kLogoSize, kLogoSize,
            32, kLogoSize * 4, SDL_PIXELFORMAT_ARGB8888 );
         sgLogoFrames[f] = surf ? SDL_CreateColorCursor( surf, kLogoSize / 2, kLogoSize / 2 ) : NULL;
         if ( surf )
            SDL_FreeSurface( surf );

         if ( !sgLogoFrames[f] )
         {
            Con::warnf( "PlatformCursorControllerSDL - can't make the logo cursor: %s", SDL_GetError() );
            for ( S32 k = 0; k < f; ++k )
            {
               SDL_FreeCursor( sgLogoFrames[k] );
               sgLogoFrames[k] = NULL;
            }
            return false;
         }
      }
      sgLogoBuilt = true;
      return true;
   }

   void freeLogoFrames()
   {
      for ( S32 f = 0; f < kLogoFrames; ++f )
      {
         if ( sgLogoFrames[f] )
            SDL_FreeCursor( sgLogoFrames[f] );
         sgLogoFrames[f] = NULL;
      }
      sgLogoBuilt = false;
   }
}

// Show or stop the spinning logo, as the holds say.
static void applyLogoCursor()
{
   const bool on = sgLogoHolds > 0;
   if ( on == sgLogoActive )
      return;

   if ( on )
   {
      if ( !buildLogoFrames() )
         return;
      sgLogoActive  = true;
      sgLogoFrame   = -1;
      sgLogoStartMs = Platform::getRealMilliseconds();
      // Long loads block the event loop; they call PlatformBusy::tick().
      PlatformBusy::smTick   = &PlatformCursorControllerSDL::tickLogoCursor;
      PlatformBusy::smActive = true;
      PlatformCursorControllerSDL::tickLogoCursor();
   }
   else
   {
      // Back to the normal pointer: the one the GUI last asked for.
      sgLogoActive = false;
      sgLogoFrame  = -1;
      PlatformBusy::smActive = false;
      SDL_SetCursor( sgRequestedCursor ? sgRequestedCursor : SDL_GetDefaultCursor() );
      freeLogoFrames();
   }
}

void PlatformCursorControllerSDL::setLogoCursorAnimating( bool on )
{
   if ( on )
      sgLogoHolds = getMax( sgLogoHolds, 1 );
   else
   {
      sgLogoHolds = 0;
      sgLogoStartupHold = false;
   }
   applyLogoCursor();
}

void PlatformCursorControllerSDL::pushLoadingCursor()
{
   ++sgLogoHolds;
   applyLogoCursor();
}

void PlatformCursorControllerSDL::popLoadingCursor()
{
   if ( sgLogoHolds > 0 )
      --sgLogoHolds;
   // A load that has finished means startup is over too, even if the main
   // menu never came up (a level or an editor straight from the command line).
   if ( sgLogoStartupHold )
   {
      sgLogoStartupHold = false;
      if ( sgLogoHolds > 0 )
         --sgLogoHolds;
   }
   applyLogoCursor();
}

bool PlatformCursorControllerSDL::isLogoCursorAnimating()
{
   return sgLogoActive;
}

void PlatformCursorControllerSDL::startLogoCursorOnce()
{
   if ( sgLogoStartedOnce )
      return;
   sgLogoStartedOnce = true;
   sgLogoStartupHold = true;
   pushLoadingCursor();
}

void PlatformCursorControllerSDL::tickLogoCursor()
{
   // Called from the event loop, every repaint and, through PlatformBusy,
   // from long loads that block both (scripts, levels, resources): so it
   // does nothing until the frame changes, and only on the main thread.
   if ( !sgLogoActive || !ThreadManager::isMainThread() )
      return;

   const U32 elapsed = Platform::getRealMilliseconds() - sgLogoStartMs;
   const S32 frame = (S32)( ( elapsed / kLogoFrameMs ) % kLogoFrames );
   if ( frame == sgLogoFrame )
      return;

   sgLogoFrame = frame;
   SDL_SetCursor( sgLogoFrames[frame] );
   sendPointerChange();
}

// SDL only hands a pointer change to the system the next time the app takes
// its events, and a load keeps the app from taking them.
void PlatformCursorControllerSDL::sendPointerChange()
{
#if defined(TORQUE_OS_LINUX)
   // Wayland: send the requests waiting in the connection, and take no events.
   // Taking them here also accepts a resize from the compositor in the middle
   // of a load (a window opened larger than the desktop leaves room for):
   // SDL then fits the frames, still the old size, into the new window, so
   // the picture shrinks and the loading screen moves up, until the game's
   // loop resizes its frames once the load is over. X11: SDL_SetCursor sends
   // the change itself.
   static S32   sWayland = -1;
   static void* sDisplay = NULL;
   static int (*sFlush)( void* ) = NULL;
   if ( sWayland < 0 )
   {
      // Decided once a window is there to ask.
      PlatformWindowSDL* window = dynamic_cast<PlatformWindowSDL*>( WindowManager->getFirstWindow() );
      if ( !window )
         return;
      sWayland = 0;
      const char* driver = SDL_GetCurrentVideoDriver();
      SDL_SysWMinfo info;
      SDL_VERSION( &info.version );
      if ( driver && !dStrcmp( driver, "wayland" ) &&
           SDL_GetWindowWMInfo( window->getSDLWindow(), &info ) && info.subsystem == SDL_SYSWM_WAYLAND )
      {
         // SDL has libwayland-client loaded already; don't link it ourselves.
         void* lib = dlopen( "libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD );
         sFlush   = lib ? (int (*)( void* ))dlsym( lib, "wl_display_flush" ) : NULL;
         sDisplay = info.info.wl.display;
         sWayland = ( sFlush && sDisplay ) ? 1 : 0;
      }
   }
   if ( sWayland == 1 )
      sFlush( sDisplay );
#else
   // macOS queues the change (and after about two seconds of not taking
   // events shows its spinning wait cursor), so take the events. They only go
   // into SDL's queue; the game handles them as usual, in the event loop.
   SDL_PumpEvents();
#endif
}

DefineEngineFunction( setLogoCursorAnimating, void, ( bool animating ), ,
   "@brief Turn the spinning Torque3D logo mouse pointer on or off outright.\n\n"
   "The engine turns it on when the first window opens; the main menu turns it "
   "off, which puts back the normal system pointer. Off also drops any waits "
   "still held with pushLoadingCursor().\n\n"
   "@param animating true for the spinning logo, false for the normal pointer.\n"
   "@ingroup Platform" )
{
   PlatformCursorControllerSDL::setLogoCursorAnimating( animating );
}

DefineEngineFunction( pushLoadingCursor, void, (), ,
   "@brief Start waiting on a load: the pointer becomes the spinning Torque3D logo.\n\n"
   "Pair each call with popLoadingCursor(). Waits can overlap; the normal pointer "
   "comes back when the last one ends. The loading screens do this in their "
   "onWake and onSleep.\n"
   "@ingroup Platform" )
{
   PlatformCursorControllerSDL::pushLoadingCursor();
}

DefineEngineFunction( popLoadingCursor, void, (), ,
   "@brief Finish waiting on a load started with pushLoadingCursor().\n\n"
   "When no wait is left, the normal pointer comes back. It also ends the "
   "startup wait, in case the main menu never showed.\n"
   "@ingroup Platform" )
{
   PlatformCursorControllerSDL::popLoadingCursor();
}

DefineEngineFunction( isLogoCursorAnimating, bool, (), ,
   "@brief Whether the spinning Torque3D logo mouse pointer is showing.\n"
   "@ingroup Platform" )
{
   return PlatformCursorControllerSDL::isLogoCursorAnimating();
}

U32 PlatformCursorControllerSDL::getDoubleClickTime()
{
   // TODO SDL
   return 500;
}
S32 PlatformCursorControllerSDL::getDoubleClickWidth()
{
   // TODO SDL
   return 32;
}
S32 PlatformCursorControllerSDL::getDoubleClickHeight()
{
   // TODO SDL
   return 32;
}

void PlatformCursorControllerSDL::setCursorPosition( S32 x, S32 y )
{
   SDL_WarpMouseGlobal(x, y);
}

void PlatformCursorControllerSDL::getCursorPosition( Point2I &point )
{
   SDL_GetGlobalMouseState( &point.x, &point.y );
}

void PlatformCursorControllerSDL::setCursorVisible( bool visible )
{
   SDL_ShowCursor( visible );
}

bool PlatformCursorControllerSDL::isCursorVisible()
{
   return SDL_ShowCursor( -1 );;
}

void PlatformCursorControllerSDL::setCursorShape(U32 cursorID)
{
   SDL_Cursor* cursor = NULL;

   for(S32 i = 0; i < numPlatformCursors; ++i)
   {
      if(cursorID == sgCursorShapeMap[i].id)
      {  
         if( !sgCursorShapeMap[i].cursor )
            sgCursorShapeMap[i].cursor = SDL_CreateSystemCursor( sgCursorShapeMap[i].resourceID );

         cursor = sgCursorShapeMap[i].cursor;
         break;
      }
   }

   if( !cursor )
      return;   

   // While the logo spins, remember the shape for when it stops.
   sgRequestedCursor = cursor;
   if( sgLogoActive )
      return;

   SDL_SetCursor(cursor);
}


void PlatformCursorControllerSDL::setCursorShape( const UTF8 *fileName, bool reload )
{
   // TODO SDL
   AssertWarn(0, "PlatformCursorControllerSDL::setCursorShape - Not implemented");
}
