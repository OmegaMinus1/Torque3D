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

// Local tone mapping, first pass: the image's mean log2 luminance from
// 48 x 27 samples, into a 1 x 1 target. Unlike the adapted luminance it
// has no minimum and no lag, so the grid's cells are measured against the
// same frame they come from.

#include "core/rendering/shaders/gl/torque.glsl"
#include "core/rendering/shaders/gl/hlslCompat.glsl"
#include "core/rendering/shaders/postFX/gl/postFx.glsl"
#include "./HDR_localTone.glsl"

// The scene is sampled at plain 0 .. 1 coordinates: a pass binds its
// textures before its target, so the $backBuffer's rtParams0 comes from the
// viewport an earlier pass left set (the 1 x 1 adapted luminance's), not
// the scene's.
uniform sampler2D inputTex;

out vec4 OUT_col;

void main()
{
   float sum = 0.0;
   for ( int y = 0; y < 27; y++ )
   {
      for ( int x = 0; x < 48; x++ )
      {
         float2 v = ( float2( x, y ) + 0.5 ) / float2( 48.0, 27.0 );
         sum += ltLogLum( hdrDecode( textureLod( inputTex, v, 0.0 ).rgb ) );
      }
   }
   OUT_col = float4( sum / 1296.0, 0.0, 0.0, 1.0 );
}
