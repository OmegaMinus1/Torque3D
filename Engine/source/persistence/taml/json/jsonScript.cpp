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

// JSON for scripts: one JSON object to and from an object's dynamic fields (rapidjson, as TAML's JSON uses).
// Made for line-delimited JSON protocols such as the editor's command port.

#include "platform/platform.h"
#include "console/engineAPI.h"
#include "console/simObject.h"
#include "console/simFieldDictionary.h"
#include "core/strings/stringFunctions.h"

#include "persistence/rapidjson/document.h"
#include "persistence/rapidjson/writer.h"
#include "persistence/rapidjson/stringbuffer.h"

#include <stdlib.h>
#include <string>

namespace
{
   std::string numberText(const rapidjson::Value& v)
   {
      char buf[64];
      if (v.IsInt64())
         dSprintf(buf, sizeof(buf), "%lld", (long long)v.GetInt64());
      else if (v.IsUint64())
         dSprintf(buf, sizeof(buf), "%llu", (unsigned long long)v.GetUint64());
      else
         dSprintf(buf, sizeof(buf), "%.9g", v.GetDouble());
      return buf;
   }

   std::string jsonText(const rapidjson::Value& v)
   {
      rapidjson::StringBuffer sb;
      rapidjson::Writer<rapidjson::StringBuffer> w(sb);
      v.Accept(w);
      return std::string(sb.GetString(), sb.GetSize());
   }

   // a JSON value as a field: text and numbers as they are, true/false as 1/0, null as empty, an array of
   // numbers as Torque's space-separated list, anything else as its JSON text
   std::string fieldText(const rapidjson::Value& v)
   {
      if (v.IsString())
         return std::string(v.GetString(), v.GetStringLength());
      if (v.IsNumber())
         return numberText(v);
      if (v.IsBool())
         return v.GetBool() ? "1" : "0";
      if (v.IsNull())
         return "";
      if (v.IsArray())
      {
         bool numbers = v.Size() > 0;
         for (rapidjson::SizeType i = 0; i < v.Size() && numbers; i++)
            numbers = v[i].IsNumber();
         if (numbers)
         {
            std::string s;
            for (rapidjson::SizeType i = 0; i < v.Size(); i++)
            {
               if (i)
                  s += ' ';
               s += numberText(v[i]);
            }
            return s;
         }
      }
      return jsonText(v);
   }

   bool isNumber(const char* s, const char* end)
   {
      if (s == end)
         return false;
      std::string t(s, end);
      char* stop = NULL;
      strtod(t.c_str(), &stop);
      return stop && *stop == '\0' && t.find_first_of("xXnN") == std::string::npos;   // no hex, inf, nan
   }

   // a field as a JSON value (the reverse of fieldText): a number, a list of 2 to 16 numbers as an array, text
   // that is a JSON object or array as itself, anything else as a string
   void writeField(rapidjson::Writer<rapidjson::StringBuffer>& w, const char* value)
   {
      const char* end = value + dStrlen(value);
      if (!dStrcmp(value, "true") || !dStrcmp(value, "false"))
      {
         w.Bool(value[0] == 't');
         return;
      }
      if (isNumber(value, end))
      {
         w.RawValue(value, end - value, rapidjson::kNumberType);
         return;
      }
      if (value[0] == '{' || value[0] == '[')
      {
         rapidjson::Document d;
         d.Parse(value);
         if (!d.HasParseError())
         {
            w.RawValue(value, end - value, d.IsObject() ? rapidjson::kObjectType : rapidjson::kArrayType);
            return;
         }
      }
      // numbers separated by single spaces
      U32 count = 0;
      bool numbers = true;
      for (const char* p = value; numbers && p < end; )
      {
         const char* q = p;
         while (q < end && *q != ' ')
            q++;
         numbers = isNumber(p, q);
         count++;
         p = q + (q < end ? 1 : 0);
         if (q < end && p == end)
            numbers = false;
      }
      if (numbers && count >= 2 && count <= 16)
      {
         w.StartArray();
         for (const char* p = value; p < end; )
         {
            const char* q = p;
            while (q < end && *q != ' ')
               q++;
            w.RawValue(p, q - p, rapidjson::kNumberType);
            p = q + (q < end ? 1 : 0);
         }
         w.EndArray();
         return;
      }
      w.String(value);
   }
}

DefineEngineFunction(jsonParseFields, bool, (const char* json, SimObject* object, const char* prefix), (""),
   "Read a JSON object into an object's dynamic fields, one field a member. Text and numbers are kept as they "
   "are, true and false become 1 and 0, null becomes empty, an array of numbers becomes a space-separated list "
   "(as Torque writes a position), and anything else (a nested object or array) its JSON text, which this can "
   "read again.\n"
   "@param json one JSON object\n"
   "@param object the object to set the fields on\n"
   "@param prefix put before each member's name, to keep members such as name or class off the object's own "
   "fields (\"j_\" reads {\"name\": 1} into j_name)\n"
   "@return false if the text isn't a JSON object, or there is no object\n\n"
   "@tsexample\n"
   "%req = new ScriptObject();\n"
   "jsonParseFields(\"{\\\"cmd\\\": \\\"move\\\", \\\"position\\\": [1, 2, 3]}\", %req);\n"
   "echo(%req.cmd SPC %req.position);   // move 1 2 3\n"
   "@endtsexample\n")
{
   if (!object)
      return false;
   rapidjson::Document d;
   d.Parse(json);
   if (d.HasParseError() || !d.IsObject())
      return false;
   for (rapidjson::Value::ConstMemberIterator it = d.MemberBegin(); it != d.MemberEnd(); ++it)
   {
      const std::string name(it->name.GetString(), it->name.GetStringLength());
      if (name.empty())
         continue;
      object->setDataField(StringTable->insert((std::string(prefix) + name).c_str()), NULL, fieldText(it->value).c_str());
   }
   return true;
}

DefineEngineFunction(jsonFromFields, String, (SimObject* object, const char* prefix), (""),
   "Write an object's dynamic fields as one JSON object, the reverse of jsonParseFields: a number stays a "
   "number, true and false stay booleans, a list of 2 to 16 numbers becomes an array, text that is a JSON object or array is put in as it is, "
   "and anything else is a string.\n"
   "@param object the object whose dynamic fields to write\n"
   "@param prefix write only the fields whose names start with this, without it (as jsonParseFields reads)\n"
   "@return the JSON text (\"{}\" with no object)\n")
{
   rapidjson::StringBuffer sb;
   rapidjson::Writer<rapidjson::StringBuffer> w(sb);
   w.StartObject();
   if (object && object->getFieldDictionary())
   {
      SimFieldDictionaryIterator itr(object->getFieldDictionary());
      for (SimFieldDictionary::Entry* e = *itr; e; e = ++itr)
      {
         const U32 plen = dStrlen(prefix);
         if (plen && dStrnicmp(e->slotName, prefix, plen) != 0)
            continue;
         w.Key(e->slotName + plen);
         writeField(w, e->value ? e->value : "");
      }
   }
   w.EndObject();
   return String(sb.GetString(), sb.GetSize());
}

DefineEngineFunction(jsonQuote, String, (const char* text), ,
   "Quote text as a JSON string, with its escapes.\n"
   "@return the quoted string\n")
{
   rapidjson::StringBuffer sb;
   rapidjson::Writer<rapidjson::StringBuffer> w(sb);
   w.String(text);
   return String(sb.GetString(), sb.GetSize());
}
