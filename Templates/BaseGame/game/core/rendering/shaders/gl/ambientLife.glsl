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

// AmbientLife's shared bits (the GL copy of ambientLife.hlsl)

// LifeHash: a number 0 .. 1 from a thing's number and a salt (one per thing it picks)
float lifeHash( float k, float salt )
{
   vec3 p = fract( float3( k * 0.1031 + salt * 0.71, k * 0.1030 + salt, k * 0.0973 + salt * 0.37 ) );
   p += dot( p, p.yzx + 33.33 );
   return frac( ( p.x + p.y ) * p.z );
}

// The scene's fog over a colour (fogData: density, density offset, height falloff), as ShaderGen's
float3 lifeFog( float3 c, float3 eye, float3 world, float3 fogData, float3 fogColor )
{
   float f = length( world - eye ) - fogData.y;
   float k = saturate( exp( -fogData.x * f * ( 1.0 - world.z * fogData.z ) ) );
   return lerp( fogColor, c, k );
}
