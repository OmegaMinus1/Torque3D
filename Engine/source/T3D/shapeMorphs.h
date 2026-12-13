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

#ifndef _SHAPEMORPHS_H_
#define _SHAPEMORPHS_H_

#include "ts/tsShapeInstance.h"
#include "core/stream/bitStream.h"
#include "core/strings/stringFunctions.h"

/// The morph target weights set on a shape object (TSStatic, ShapeBase): kept on the object so they outlive its
/// shape instance, sent to its ghosts, and put on each new instance.
struct ShapeMorphs
{
   Vector<F32> weights;   ///< one a morph, empty until one is set

   /// a morph by its name, or by its number
   static S32 resolve(const TSShapeInstance* si, const char* nameOrIndex)
   {
      if (!si || !nameOrIndex || !nameOrIndex[0])
         return -1;
      S32 i = si->findMorph(nameOrIndex);
      if (i < 0 && dIsdigit(nameOrIndex[0]))
      {
         i = dAtoi(nameOrIndex);
         if (i >= si->getMorphCount())
            i = -1;
      }
      return i;
   }

   /// a morph control by its name, or by its number
   static S32 resolveControl(const TSShapeInstance* si, const char* nameOrIndex)
   {
      if (!si || !nameOrIndex || !nameOrIndex[0])
         return -1;
      S32 i = si->findMorphControl(nameOrIndex);
      if (i < 0 && dIsdigit(nameOrIndex[0]))
      {
         i = dAtoi(nameOrIndex);
         if (i >= si->getMorphControlCount())
            i = -1;
      }
      return i;
   }

   bool set(TSShapeInstance* si, S32 morph, F32 weight)
   {
      if (!si || morph < 0 || morph >= si->getMorphCount())
         return false;
      if (weights.size() != si->getMorphCount())
      {
         weights.setSize(si->getMorphCount());
         for (S32 i = 0; i < weights.size(); i++)
            weights[i] = si->getMorphWeight(i);
      }
      weights[morph] = weight;
      si->setMorphWeight(morph, weight);
      return true;
   }

   void apply(TSShapeInstance* si) const
   {
      if (!si)
         return;
      for (S32 i = 0; i < weights.size() && i < si->getMorphCount(); i++)
         si->setMorphWeight(i, weights[i]);
   }

   void pack(BitStream* stream) const
   {
      stream->writeInt(getMin(weights.size(), 1023), 10);
      for (S32 i = 0; i < weights.size() && i < 1023; i++)
         stream->write(weights[i]);
   }

   void unpack(BitStream* stream)
   {
      weights.setSize(stream->readInt(10));
      for (S32 i = 0; i < weights.size(); i++)
         stream->read(&weights[i]);
   }
};

/// The script methods, for a class with getShapeInstance(), a ShapeMorphs mMorphs and setMorph(index, weight)
#define DEFINE_SHAPE_MORPH_METHODS(ClassName) \
   DefineEngineMethod(ClassName, setMorphWeight, bool, (const char* morph, F32 weight), , \
      "@brief Set a morph target's (blend shape's) weight: 0 is the base shape, 1 the whole target; others are allowed. " \
      "Set on the server, it reaches every client; a playing sequence that keys the morph is drawn over it.\n" \
      "@param morph its name, or its number\n@param weight the weight\n@return false if there's no such morph\n") \
   { \
      return object->setMorph(ShapeMorphs::resolve(object->getShapeInstance(), morph), weight); \
   } \
   DefineEngineMethod(ClassName, getMorphWeight, F32, (const char* morph), , \
      "@brief A morph target's weight as set (0 for no such morph).\n@param morph its name, or its number\n") \
   { \
      TSShapeInstance* si = object->getShapeInstance(); \
      return si ? si->getMorphWeight(ShapeMorphs::resolve(si, morph)) : 0.0f; \
   } \
   DefineEngineMethod(ClassName, getMorphCount, S32, (), , "@brief How many morph targets (blend shapes) the shape has; 0 if none or no shape is loaded. They are numbered from 0, for getMorphName and setMorphWeight.\n") \
   { \
      return object->getShapeInstance() ? object->getShapeInstance()->getMorphCount() : 0; \
   } \
   DefineEngineMethod(ClassName, getMorphName, const char*, (S32 index), , \
      "@brief A morph target's name by its number (\"\" past the last).\n") \
   { \
      TSShapeInstance* si = object->getShapeInstance(); \
      if (!si || index < 0 || index >= si->getMorphCount()) \
         return ""; \
      return si->getShape()->getName(si->getShape()->morphNames[index]).c_str(); \
   } \
   DefineEngineMethod(ClassName, setMorphControl, bool, (const char* control, F32 value), , \
      "@brief Set a morph control (a face rig's slider, read from the shape's set driven keys): the weights of the " \
      "morphs it drives follow, as setMorphWeight sets them.\n" \
      "@param control its name (node.attribute), or its number\n@param value the value\n" \
      "@return false if there's no such control\n") \
   { \
      TSShapeInstance* si = object->getShapeInstance(); \
      const S32 c = ShapeMorphs::resolveControl(si, control); \
      if (c < 0) \
         return false; \
      for (S32 m : si->setMorphControl(c, value)) \
         object->setMorph(m, si->getMorphWeight(m)); \
      return true; \
   } \
   DefineEngineMethod(ClassName, getMorphControl, F32, (const char* control), , \
      "@brief A morph control's value as set (0 for no such control).\n@param control its name, or its number\n") \
   { \
      TSShapeInstance* si = object->getShapeInstance(); \
      return si ? si->getMorphControl(ShapeMorphs::resolveControl(si, control)) : 0.0f; \
   } \
   DefineEngineMethod(ClassName, getMorphControlCount, S32, (), , "@brief How many morph controls the shape has.\n") \
   { \
      return object->getShapeInstance() ? object->getShapeInstance()->getMorphControlCount() : 0; \
   } \
   DefineEngineMethod(ClassName, getMorphControlName, const char*, (S32 index), , \
      "@brief A morph control's name by its number (\"\" past the last).\n") \
   { \
      TSShapeInstance* si = object->getShapeInstance(); \
      if (!si || index < 0 || index >= si->getMorphControlCount()) \
         return ""; \
      return si->getShape()->morphControls[index].name.c_str(); \
   }

#endif // _SHAPEMORPHS_H_
