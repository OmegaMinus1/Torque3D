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

// Local tone mapping, third pass: each grid texel becomes the mean of its
// 3 x 3 x 3 neighbourhood (weighted 2 - |d| on each axis, by pixel count),
// stored as how far the image's mean is above it in log2 units: the
// exposure the final pass gives pixels there. Empty neighbourhoods: 0.

#include "core/rendering/shaders/gl/torque.glsl"
#include "core/rendering/shaders/gl/hlslCompat.glsl"
#include "core/rendering/shaders/postFX/gl/postFx.glsl"
#include "./HDR_localTone.glsl"

uniform sampler2D accTex;
uniform sampler2D meanTex;

uniform float4 rtParams0;

out vec4 OUT_col;

void main()
{
   float2 g = ( IN_uv0 - rtParams0.xy ) / rtParams0.zw;
   float gx = floor( g.x * LT_GW * LT_GD );
   float gy = floor( g.y * LT_GH );
   float z = floor( gx / LT_GW );
   float cx = gx - z * LT_GW;

   float s = 0.0;
   float n = 0.0;
   for ( int dz = -1; dz <= 1; dz++ )
   {
      for ( int dy = -1; dy <= 1; dy++ )
      {
         for ( int dx = -1; dx <= 1; dx++ )
         {
            float x = cx + float( dx );
            float y = gy + float( dy );
            float zz = z + float( dz );
            if ( x >= 0.0 && x < LT_GW && y >= 0.0 && y < LT_GH && zz >= 0.0 && zz < LT_GD )
            {
               float2 t = ( float2( zz * LT_GW + x, y ) + 0.5 ) / float2( LT_GW * LT_GD, LT_GH );
               float2 a = textureLod( accTex, t * rtParams0.zw + rtParams0.xy, 0.0 ).rg;
               float w = ( 2.0 - abs( float( dx ) ) ) * ( 2.0 - abs( float( dy ) ) ) * ( 2.0 - abs( float( dz ) ) );
               s += w * a.r;
               n += w * a.g;
            }
         }
      }
   }

   float mean = textureLod( meanTex, vec2( 0.5, 0.5 ), 0.0 ).r;
   float offset = n > 0.0 ? mean - ( s / n + LT_LO ) : 0.0;
   OUT_col = float4( offset, 0.0, 0.0, 1.0 );
}
