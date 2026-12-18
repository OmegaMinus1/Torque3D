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

// The GL copy of terrain/snowCover.hlsl.

// Snow lying on the terrain (TerrainSnowFeat): over a
// ragged snow line, on ground facing up enough (none on steep rock), white and rougher, the detail bumps under it.

#ifndef _TERRAIN_SNOWCOVER_GLSL_
#define _TERRAIN_SNOWCOVER_GLSL_

// albedo, roughness and n (the view-space normal, the G-buffer's) are changed; geomN is the terrain's own (view
// space, no detail bumps) and up the world's up in view space; p the world position (z only if hasHeight is 1);
// cover: x how much lies (0 .. 1), y the snow line (world z, m)
void terrainSnow( inout float3 albedo, inout float roughness, inout float3 n, float3 geomN, float3 up, float3 p,
                  float hasHeight, float2 cover )
{
   float r = sin( p.x * 0.021 + sin( p.y * 0.013 ) * 2.0 ) * sin( p.y * 0.019 - p.x * 0.007 ) * 6.0
           + sin( p.x * 0.17 + p.y * 0.11 ) * 1.2;                                     // (a ragged line)
   float high = lerp( 1.0, smoothstep( cover.y - 2.0, cover.y + 2.0, p.z + r ), hasHeight );
   float s = cover.x * high * smoothstep( 0.38, 0.68, dot( geomN, up ) );
   albedo = lerp( albedo, float3( 0.86, 0.88, 0.92 ), s );
   roughness = lerp( roughness, 0.55, s );
   n = normalize( lerp( n, geomN, s * 0.8 ) );
}

#endif
