//-----------------------------------------------------------------------------
// Going into the water and coming out (WaterEntryPostFX.tscript).
//-----------------------------------------------------------------------------

#include "core/rendering/shaders/postFX/postFx.hlsl"

uniform float  under;      // 0-1, eased: how far under water the view has gone
uniform float  splash;     // 1 going in, to 0
uniform float  wet;        // 1 coming out, to 0 as the lens dries
uniform float  waterTime;  // seconds
uniform float  dropTime;   // seconds since coming out
uniform float2 oneOverTargetSize;
uniform float4 targetViewport;
TORQUE_UNIFORM_SAMPLER2D(inputTex, 0);

float hash1(float2 p)
{
   return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float4 sampleView(float2 uv)
{
   uv.x = clamp(uv.x, targetViewport.x, targetViewport.z);
   uv.y = clamp(uv.y, targetViewport.y, targetViewport.w);
   return TORQUE_TEX2D(inputTex, uv);
}

// A drop on the lens at uv: how far it bends what is behind it, and how
// much of it is drop (0 none). Each cell of a grid may hold one, which
// runs down at its own speed; fewer hold one as the lens dries.
float3 lensDrop(float2 uv, float aspect)
{
   const float2 cells = float2(14.0 * aspect, 14.0);
   float2 g = uv * cells;
   const float2 id = floor(g);
   const float h = hash1(id);
   if (h > wet * 0.9)
      return 0;
   // Runs down from where it was when the eye came out.
   const float fall = dropTime * (0.03 + 0.25 * hash1(id + 7.0) * hash1(id + 3.0));
   g.y -= fall * cells.y;
   const float2 cell = floor(g);
   if (any(cell != id) && hash1(cell) > wet * 0.9)
      return 0;
   const float2 f = frac(g) - float2(0.3 + 0.4 * hash1(cell + 1.0), 0.3 + 0.4 * hash1(cell + 2.0));
   const float r = 0.12 + 0.18 * hash1(cell + 5.0);
   const float d = length(f * float2(1.0, 0.8));
   if (d >= r)
      return 0;
   // A little lens: it shows what is behind it flipped and shrunk.
   const float edge = saturate((r - d) / (r * 0.25));
   const float2 bend = -f / cells * 2.2;
   return float3(bend, edge);
}

float4 main( PFXVertToPix IN ) : TORQUE_TARGET0
{
   float2 uv = IN.uv0;
   if (under <= 0.0 && splash <= 0.0 && wet <= 0.0)
      return sampleView(uv);

   const float aspect = oneOverTargetSize.y / max(oneOverTargetSize.x, 1e-6);

   // Under water: a slow sway, gentler than the old turbulence.
   const float2 sway = float2(sin(uv.y * 7.0 + waterTime * 1.7), cos(uv.x * 6.0 + waterTime * 1.3)) * (0.0035 * under);
   uv += sway;

   // On the lens coming out.
   float dropShare = 0.0;
   if (wet > 0.0)
   {
      const float3 drop = lensDrop(uv, aspect);
      uv += drop.xy * drop.z;
      dropShare = drop.z;
   }

   float4 c = sampleView(uv);

   // Soft under water, more in the splash, a touch in the drops.
   const float soft = saturate(under * 0.55 + splash + dropShare * 0.35);
   if (soft > 0.0)
   {
      const float2 px = oneOverTargetSize * (1.5 + 4.0 * splash);
      float4 b = 0;
      b += sampleView(uv + px * float2( 1.0,  0.0));
      b += sampleView(uv + px * float2(-1.0,  0.0));
      b += sampleView(uv + px * float2( 0.0,  1.0));
      b += sampleView(uv + px * float2( 0.0, -1.0));
      b += sampleView(uv + px * float2( 2.0,  2.0));
      b += sampleView(uv + px * float2(-2.0,  2.0));
      b += sampleView(uv + px * float2( 2.0, -2.0));
      b += sampleView(uv + px * float2(-2.0, -2.0));
      c = lerp(c, b * 0.125, soft);
   }

   // Darker toward the edges under water.
   const float2 e = IN.uv0 - 0.5;
   c.rgb *= 1.0 - under * 0.35 * saturate(dot(e, e) * 2.2);
   // The splash: the light of the churned water, brighter, clearing.
   c.rgb = lerp(c.rgb, c.rgb * 1.25 + 0.04, splash * 0.6);
   return c;
}
