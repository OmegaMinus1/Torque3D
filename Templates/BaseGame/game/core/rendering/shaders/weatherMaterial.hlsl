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

// The weather on materials (WeatherState), onto the deferred pass's targets: albedo (gamma, as the material wrote
// it).
//  - seasonTint (MFT_SeasonTint): the season's colours on what is green. season: x spring, y autumn, z winter
//    (each 0 .. 1; summer is none of them), w 1 while a WeatherState drives it.
// p: the world position (m). red: 0 .. 1, how far autumn turns it red in patches
// (leaves; grass only goes gold).

#ifndef _WEATHER_MATERIAL_HLSL_
#define _WEATHER_MATERIAL_HLSL_

// Patches tens of metres across, -1 .. 1
float wxPatches(float2 p)
{
   return sin(p.x * 0.045 + sin(p.y * 0.031) * 2.0) * sin(p.y * 0.052 - p.x * 0.017);
}

float3 seasonTint(float3 c, float4 season, float3 p, float red)
{
   if (season.w <= 0.0)
      return c;
   // How leafy: green standing over red and blue (bark, rock, sand, dry grass and flowers keep theirs)
   const float leafy = smoothstep(0.0, 0.06, c.g - max(c.r, c.b));
   const float lum = dot(c, float3(0.299, 0.587, 0.114));
   const float v = wxPatches(p.xy) * 0.5 + 0.5;
   // Each a hue at the same lightness: fresh yellow green, gold or red, brown or grey
   const float3 spring = lum * float3(0.62, 1.32, 0.38) * 1.1;
   const float3 autumn = lum * lerp(float3(1.44, 0.93, 0.23), float3(2.2, 0.55, 0.2), smoothstep(0.5, 0.8, v) * red);
   const float3 winter = lum * lerp(float3(1.24, 0.95, 0.7), float3(1.0, 1.0, 1.0), v) * 0.8;
   float3 t = c;
   t = lerp(t, spring, season.x * 0.55);
   t = lerp(t, autumn, season.y * 0.85);
   t = lerp(t, winter, season.z * 0.8);
   return lerp(c, saturate(t), leafy);
}

#endif
