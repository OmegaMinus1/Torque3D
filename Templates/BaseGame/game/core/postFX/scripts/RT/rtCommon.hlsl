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

// Shared by the ray traced lighting and reflection passes.

#ifndef _RTCOMMON_HLSL_
#define _RTCOMMON_HLSL_

uniform float2 targetSize;      // the textures
uniform float4 viewport;        // the view within them: x, y, width, height in texels
uniform float3 eyePosWorld;
uniform float4x4 cameraToWorld;
uniform float4x4 screenToCamera;
uniform float2 nearFar;
uniform float3 camForward;

// The G-buffer's linear depth, in far-plane units.
// Within this of the eye (metres), a camera ray's first hit counts as the
// first person weapon and arms (or a wall at arm's length): the path
// tracer's reprojection keeps such hits out of history it carries onto
// farther surfaces while the view model moves.
#define PT_VIEW_REACH 2.0

float gbufferDepth(float4 gbuffer)
{
   return dot(gbuffer.zw, float2(1.0, 1.0 / 65535.0));
}

bool isSky(float depth)
{
   return depth >= 0.9999;
}

/// The G-buffer's metalness (material info a), or 0 on hair, which keeps
/// its strands' direction there (material info flag 2), and on skin, which
/// keeps its scattering amount there (flag 4).
float gbufferMetalness(float4 matInfo)
{
   return (uint(round(matInfo.r * 255.0)) & 6u) != 0 ? 0.0 : matInfo.a;
}

/// How near the eye a ray must start to be from the first person weapon and arms (m): rays from farther off see
/// the player's body in their place (rtReflectTraceC traceClosest, rtPathTraceC traceClosest).
#define RT_VIEW_NEAR 1.2

/// Whether the G-buffer's surface takes RT reflections: a metal, or a shape's wet weather coat (material info
/// flag 16 with its wetness in bits 5-7, weatherCoat.hlsl), whose water film the probe pass reflects.
bool gbufferReflects(float4 matInfo)
{
   const uint f = uint(round(matInfo.r * 255.0));
   return gbufferMetalness(matInfo) >= 0.01 || ((f & 16u) != 0u && (f >> 5) != 0u);
}

// The G-buffer's normal, in world space.
float3 gbufferNormal(float4 gbuffer)
{
   const float2 xy = gbuffer.xy;
   const float q = dot(xy, xy);
   const float a = sqrt(max(1.0 - q * 0.25, 0.0));
   const float3 viewNormal = float3(a * xy.x, -1.0 + q * 0.5, a * xy.y);
   return normalize(mul(cameraToWorld, float4(viewNormal, 0.0)).xyz);
}

// Threads run over the viewport; texel() is where a thread's pixel is in
// the textures.
bool inViewport(uint2 pixel)
{
   return pixel.x < (uint)viewport.z && pixel.y < (uint)viewport.w;
}

int2 texel(int2 pixel)
{
   return pixel + int2(viewport.xy);
}

// The world-space ray from the eye through a pixel centre (viewport
// relative); along is how far it goes along the camera's forward axis per
// unit length.
float3 pixelRay(uint2 pixel, out float along)
{
   const float2 uv = (float2(pixel) + 0.5) / viewport.zw;
   const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
   float4 viewPos = mul(screenToCamera, float4(ndc, 0.5, 1.0));
   viewPos.xyz /= viewPos.w;
   const float3 dir = normalize(mul(cameraToWorld, float4(viewPos.xyz, 0.0)).xyz);
   along = max(dot(dir, camForward), 1e-4);
   return dir;
}

// The world position of a pixel at a linear depth.
float3 pixelPosition(uint2 pixel, float depth, out float distance)
{
   float along;
   const float3 dir = pixelRay(pixel, along);
   distance = depth * nearFar.y / along;
   return eyePosWorld + dir * distance;
}

// A hash for random numbers per pixel, frame and ray.
// At quarter rate, the pixel of each 2x2 block traced in frame @a frame:
// diagonal opposites in turn, so two frames cover the block's span.
// Rotating pixels (RTPathTrace): one pixel of each scale x scale block a
// frame, in Bayer order so each frame's are spread evenly. A pixel's turn
// in its block, and the offset whose turn is k.
uint rotatePhase(uint2 offset, uint scale)
{
   static const uint bayer2[4] = { 0, 2, 3, 1 };
   static const uint bayer4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
   return scale == 2 ? bayer2[offset.y * 2 + offset.x] : bayer4[offset.y * 4 + offset.x];
}

uint2 rotateOffset(uint k, uint scale)
{
   for (uint i = 0; i < scale * scale; i++)
      if (rotatePhase(uint2(i % scale, i / scale), scale) == k)
         return uint2(i % scale, i / scale);
   return 0;
}

uint2 quarterRateOffset(uint frame)
{
   const uint k = frame & 3u;
   return uint2(k == 1u || k == 2u ? 1u : 0u, k & 1u);
}

uint pcgHash(uint v)
{
   uint state = v * 747796405u + 2891336453u;
   uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
   return (word >> 22u) ^ word;
}

void basis(float3 n, out float3 t, out float3 b)
{
   // Duff et al., "Building an Orthonormal Basis, Revisited".
   const float s = n.z >= 0.0 ? 1.0 : -1.0;
   const float a = -1.0 / (s + n.z);
   const float c = n.x * n.y * a;
   t = float3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
   b = float3(c, s + n.y * n.y * a, -n.y);
}

// Instance mask for a ray in direction @a dir. Heightfield cells carry one
// slope class bit each (GFXAccelInstance::MaskTerrainSlope*, same limits). A
// ray from above can only cross a triangle steeper than it climbs, and one
// from below meets back faces; so for rays that cull back faces (shadow and
// AO) every class the ray outclimbs is left out, and traversal never visits
// those cells. The result is the same as tracing them.
#ifndef RT_TERRAIN_MASK
#define RT_TERRAIN_MASK
uint rtTerrainMask(float3 dir)
{
   const float climb = dir.z / max(length(dir.xy), 1.0e-6);
   // Opaque, alpha tested and shadow casting: not instances seen in
   // reflections only (MaskReflection alone; the first person weapon).
   uint mask = 0x07 | 0x80;
   if (climb < 0.25) mask |= 0x10;
   if (climb < 0.5) mask |= 0x20;
   if (climb < 1.0) mask |= 0x40;
   return mask;
}
/// For point and spot lights' shadow rays: rtTerrainMask's terrain, and only
/// instances that cast them (MaskShadow; ground cover doesn't).
uint rtLocalShadowMask(float3 dir)
{
   return (rtTerrainMask(dir) & 0xF0) | 0x04;
}
#endif

#endif
