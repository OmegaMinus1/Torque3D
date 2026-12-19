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

// GLSL twin of weatherMaterial.hlsl (keep the two the same).
// The weather on materials (WeatherState), onto the deferred pass's targets: albedo (gamma, as the material wrote
// it) and the material info (r flags, g ao, b roughness, a metalness). RT/rtScene.hlsl rtWeatherSurface traces the
// same, with the same numbers.
//  - seasonTint (MFT_SeasonTint): the season's colours on what is green. season: x spring, y autumn, z winter
//    (each 0 .. 1; summer is none of them), w 1 while a WeatherState drives it.
//  - materialSnow and applyMaterialSnow (MFT_SnowCover): snow lying on what faces up, over the terrain's snow line
//    (terrain/snowCover.hlsl), with a ragged edge. cover: x how much lies (0 .. 1), y the snow line (world z, m).
// p: the world position (m), w the vertex normal's world z. red: 0 .. 1, how far autumn turns it red in patches
// (leaves; grass only goes gold).

#ifndef _WEATHER_MATERIAL_GLSL_
#define _WEATHER_MATERIAL_GLSL_

// Patches tens of metres across, -1 .. 1
float wxPatches(vec2 p)
{
   return sin(p.x * 0.045 + sin(p.y * 0.031) * 2.0) * sin(p.y * 0.052 - p.x * 0.017);
}

vec3 seasonTint(vec3 c, vec4 season, vec3 p, float red)
{
   if (season.w <= 0.0)
      return c;
   // How leafy: green standing over red and blue (bark, rock, sand, dry grass and flowers keep theirs)
   float leafy = smoothstep(0.0, 0.06, c.g - max(c.r, c.b));
   float lum = dot(c, vec3(0.299, 0.587, 0.114));
   float v = wxPatches(p.xy) * 0.5 + 0.5;
   // Each a hue at the same lightness: fresh yellow green, gold or red, brown or grey
   vec3 spring = lum * vec3(0.62, 1.32, 0.38) * 1.1;
   vec3 autumn = lum * mix(vec3(1.44, 0.93, 0.23), vec3(2.2, 0.55, 0.2), smoothstep(0.5, 0.8, v) * red);
   vec3 winter = lum * mix(vec3(1.24, 0.95, 0.7), vec3(1.0, 1.0, 1.0), v) * 0.8;
   vec3 t = c;
   t = mix(t, spring, season.x * 0.55);
   t = mix(t, autumn, season.y * 0.85);
   t = mix(t, winter, season.z * 0.8);
   return mix(c, clamp(t, 0.0, 1.0), leafy);
}

float materialSnow(vec4 p, vec4 cover)
{
   if (cover.x <= 0.0)
      return 0.0;
   // The terrain's ragged snow line, and a ragged edge a few tens of cm across on the slopes
   float r = sin(p.x * 0.021 + sin(p.y * 0.013) * 2.0) * sin(p.y * 0.019 - p.x * 0.007) * 6.0
           + sin(p.x * 0.17 + p.y * 0.11) * 1.2;
   float high = smoothstep(cover.y - 2.0, cover.y + 2.0, p.z + r);
   float edge = (sin(p.x * 2.3 + sin(p.y * 1.7) * 1.5) * sin(p.y * 2.1 - p.z * 1.3)
              + sin(p.x * 7.1 + p.y * 5.3 + p.z * 3.7) * 0.35) * 0.09;
   return cover.x * high * smoothstep(0.42, 0.72, p.w + edge);
}

void applyMaterialSnow(inout vec4 albedo, inout vec4 matInfo, float s)
{
   albedo.rgb = mix(albedo.rgb, vec3(0.86, 0.88, 0.92), s);
   matInfo.b = mix(matInfo.b, 0.55, s);
   matInfo.a = mix(matInfo.a, 0.0, s);
}

#endif
