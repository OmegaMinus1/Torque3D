//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

#include "core/rendering/shaders/gl/torque.glsl"
#include "core/rendering/shaders/gl/hlslCompat.glsl"
#include "core/rendering/shaders/postFX/gl/postFx.glsl"
#include "shadergen:/autogenConditioners.h"
#include "HDR_toneMap.glsl"   
#include "HDR_colorUtils.glsl"
#include "HDR_localTone.glsl"
#line 29
uniform sampler2D sceneTex;
uniform sampler2D luminanceTex;
uniform sampler2D bloomTex;
uniform sampler2D localGridTex;

uniform vec4 rtParams0;

// Local tone mapping (0 off .. 1 every neighbourhood brought to the mean).
uniform float localToneAmount;

uniform vec2 texSize0;
uniform vec2 texSize2;

uniform float g_fEnableToneMapping;
uniform float g_fMiddleGray;
uniform float g_fWhiteCutoff;

uniform float g_fEnableAutoExposure;
uniform float g_fTonemapMode;

//uniform float g_fBloomScale;

uniform float g_fOneOverGamma;
uniform float Brightness;
uniform float Contrast;

//Explicit HDR Params
uniform float exposureValue;
uniform float whitePoint;
uniform float logContrast;
uniform float brightnessValue;
uniform float saturationValue;
uniform vec3 colorFilter;

out vec4 OUT_col;


vec3 Tonemap(vec3 x)
{     
    //ACES      
    if(g_fTonemapMode == 1.0)    
   {
	  x = ACESFitted(x, whitePoint);  //ACES is crushing our blacks, need to pre-expose!    	  
   }             
   //Filmic Helji	       
   if(g_fTonemapMode == 2.0) 
   {             
      x = TO_Hejl(x, whitePoint);
   }   
   //Hable Uncharted 2          
   if (g_fTonemapMode == 3.0)      
   {                                              
      x = TO_HableU2(x, whitePoint);         
   }      
                           
   //Reinhard       
   if (g_fTonemapMode == 4.0)
   {   
	  float L = hdrLuminance(x);   
      vec3 nL = TO_Reinhard(vec3(L), whitePoint);
      x *= (nL / L);                  	    	                           
   }  
        
   //AgX
   else if (g_fTonemapMode == 6.0)
   {
      x = TO_AgX(x);
   }

   //Khronos PBR Neutral
   else if (g_fTonemapMode == 7.0)
   {
      x = TO_PBRNeutral(x);
   }

   //Linear Tonemap  
   else if (g_fTonemapMode == 5.0)
   {  
      x = toLinear(x);    	   
   }
        
   return x;
}  

// The local exposure, in log2 units, for a pixel at v (0 .. 1 over the
// view) with log2 luminance l: the bilateral grid sliced there, bilinear
// across cells and linear between the two nearest brightness bins.
float localToneOffset( vec2 v, float l )
{
   float fx = clamp( v.x * LT_GW - 0.5, 0.0, LT_GW - 1.0 );
   float fz = clamp( ltBin( l ) - 0.5, 0.0, LT_GD - 1.0 );
   float z0 = floor( fz );
   float z1 = min( z0 + 1.0, LT_GD - 1.0 );
   float vy = clamp( v.y, 0.5 / LT_GH, 1.0 - 0.5 / LT_GH );
   float a = textureLod( localGridTex, vec2( ( z0 * LT_GW + fx + 0.5 ) / ( LT_GW * LT_GD ), vy ), 0.0 ).r;
   float b = textureLod( localGridTex, vec2( ( z1 * LT_GW + fx + 0.5 ) / ( LT_GW * LT_GD ), vy ), 0.0 ).r;
   return mix( a, b, fz - z0 );
}

void main()
{
   vec4 _sample = hdrDecode( texture( sceneTex, IN_uv0 ) );
   float adaptedLum = texture( luminanceTex, vec2( 0.5, 0.5 ) ).r;
   vec4 bloom = texture( bloomTex, IN_uv2 );

   // Local tone mapping: each pixel moved toward the image's mean by how far
   // its neighbourhood (same place, similar brightness) is from it.
   if ( localToneAmount > 0.0 )
   {
      vec2 v = ( IN_uv0 - rtParams0.xy ) / rtParams0.zw;
      _sample.rgb *= exp2( localToneOffset( v, ltLogLum( _sample.rgb ) ) * localToneAmount );
   }

   // Add the bloom effect.     
   _sample.rgb +=bloom.rgb;  
           
   //Apply Exposure     
   _sample.rgb *= TO_Exposure(_sample.rgb, exposureValue, colorFilter);
   
   	//Apply Saturation
   _sample.rgb = TO_Saturation(_sample.rgb, saturationValue);

   // Apply contrast
   _sample.rgb = ((_sample.rgb - 0.5) * Contrast) + 0.5;

   // Apply brightness
   //_sample.rgb += Brightness;
   
    //Apply Color Contrast   
   _sample.r = TO_LogContrast(_sample.r, logContrast);
   _sample.g = TO_LogContrast(_sample.g, logContrast);  
   _sample.b = TO_LogContrast(_sample.b, logContrast);

   //tonemapping - TODO fix up eye adaptation
   if ( g_fEnableToneMapping > 0.0 )  
   {    
      float adapation = 1.0;  
	   
      if( g_fEnableAutoExposure > 0.0 )  
	   {  	     		 
         adaptedLum = saturate(adaptedLum); 
         float linearExposure = (g_fMiddleGray / adaptedLum);
         adapation = log2(max(linearExposure, 0.0001));     
		          
         _sample.rgb = Tonemap(exposureValue * _sample.rgb *exp2(adapation)); 
	   }   
         
        else {
		
		  _sample.rgb = Tonemap(_sample.rgb);
	    }		
      	           
   }      

   OUT_col = _sample;
}
