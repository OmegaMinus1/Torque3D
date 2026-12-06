
//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//
// Arcane-FX - VERTEX SHADER
//
// afxZodiac_Polysoup_P.hlsl
//   This is the pixel shader for rendering zodiacs on polysoup models.
//   
// Copyright (C) Faust Logic, Inc.
//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//

#include "../shaderModel.hlsl"
struct VertData
{
   float3 position        : POSITION;
   float4 color           : COLOR0;
   float2 texCoord        : TEXCOORD0;
};

struct ConnectData
{
   float4 hpos         : TORQUE_POSITION;
   float2 texCoord     : TEXCOORD0;
};

//-----------------------------------------------------------------------------
// Main
//-----------------------------------------------------------------------------
uniform float4x4 modelView;

ConnectData main( VertData IN )
{
   ConnectData OUT;

   OUT.hpos = mul(modelView, float4(IN.position,1.0));
   OUT.texCoord = IN.texCoord;
    
   return OUT;
}

//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//
