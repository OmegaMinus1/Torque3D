
//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//
// Arcane-FX - VERTEX SHADER
//
// afxZodiac_Interior_V.glsl
//   This is the vertex shader for rendering zodiacs on interiors.
//   
// Copyright (C) Faust Logic, Inc.
//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//

#include "../../gl/hlslCompat.glsl"

uniform mat4 modelview;

out vec2 texCoord;

in vec4 vPosition;
in vec2 vTexCoord0;

//~~~~~~~~~~~~~~~~~~~~//

void main()
{
   texCoord = vTexCoord0.st;
   gl_Position = modelview * vPosition;
   correctSSP(gl_Position);
}

//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~//~~~~~~~~~~~~~~~~~~~~~//
