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


// The bloom with the lens starburst added (the named texture
// "lensStarburst", made by LensStarburstPostEffect): the grid's image part,
// stretched over the bloom's target.

#include "core/rendering/shaders/postFX/postFx.hlsl"
#include "core/rendering/shaders/torque.hlsl"

TORQUE_UNIFORM_SAMPLER2D(bloomTex, 0);
TORQUE_UNIFORM_SAMPLER2D(starburstTex, 1);
uniform float4 imageRect;       // the image's part of the grid, 0 .. 1: x, y, width, height

float4 main(PFXVertToPix IN) : TORQUE_TARGET0
{
   const float4 bloom = TORQUE_TEX2D(bloomTex, IN.uv0);
   const float2 uv = imageRect.xy + IN.uv0 * imageRect.zw;
   return float4(bloom.rgb + max(TORQUE_TEX2D(starburstTex, uv).rgb, 0.0), bloom.a);
}
