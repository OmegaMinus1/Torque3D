//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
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

// Local tone mapping, second pass: fills the bilateral grid. Each texel is
// one brightness bin of one cell; it looks at 16 x 16 pixels spread over
// its cell and keeps those whose brightness falls in its bin.
// Out: R the sum of (log2 luminance - LT_LO) / 256, G the count / 256.

#include "core/rendering/shaders/torque.hlsl"
#include "core/rendering/shaders/postFX/postFx.hlsl"
#include "./HDR_localTone.hlsl"

// The scene is sampled at plain 0 .. 1 coordinates: a pass binds its
// textures before its target, so the $backBuffer's rtParams0 comes from the
// viewport an earlier pass left set (the 1 x 1 adapted luminance's), not
// the scene's.
TORQUE_UNIFORM_SAMPLER2D(inputTex, 0);

uniform float4 rtParams0;

float4 main( PFXVertToPix IN ) : TORQUE_TARGET0
{
   // IN.uv0 runs over the scene's viewport; back to 0 .. 1 over the grid.
   float2 g = ( IN.uv0 - rtParams0.xy ) / rtParams0.zw;
   float gx = floor( g.x * LT_GW * LT_GD );
   float gy = floor( g.y * LT_GH );
   float z = floor( gx / LT_GW );
   float cx = gx - z * LT_GW;

   float sum = 0.0;
   float n = 0.0;
   [loop] for ( int j = 0; j < 16; j++ )
   {
      [loop] for ( int i = 0; i < 16; i++ )
      {
         float2 v = ( float2( cx, gy ) + ( float2( i, j ) + 0.5 ) / 16.0 ) / float2( LT_GW, LT_GH );
         float l = ltLogLum( hdrDecode( TORQUE_TEX2DLOD( inputTex, float4( v, 0.0, 0.0 ) ).rgb ) );
         if ( min( floor( ltBin( l ) ), LT_GD - 1.0 ) == z )
         {
            sum += l - LT_LO;
            n += 1.0;
         }
      }
   }
   return float4( sum / 256.0, n / 256.0, 0.0, 1.0 );
}
