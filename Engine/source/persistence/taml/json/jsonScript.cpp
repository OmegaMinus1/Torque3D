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
#include "console/simSet.h"
#include "console/consoleTypes.h"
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

//-----------------------------------------------------------------------------
// Arrays, objects as JSON, and swapping an object's content: for the command port, without script.

namespace
{
   bool parseArray(const char* json, rapidjson::Document& d)
   {
      d.Parse(json);
      return !d.HasParseError() && d.IsArray();
   }

   // fields whose text is run as script though they aren't command fields (a spawn sphere's spawnProperties
   // and spawnIf are put into an evaluated line), found by name: anything that sounds like script
   bool soundsLikeScript(const char* name)
   {
      std::string n(name);
      for (size_t i = 0; i < n.size(); i++)
         n[i] = dTolower(n[i]);
      static const char* words[] = { "command", "script", "callback", "eval", "properties", "spawnif", "loadif" };
      for (U32 i = 0; i < sizeof(words) / sizeof(words[0]); i++)
         if (n.find(words[i]) != std::string::npos)
            return true;
      return false;
   }

   // classes that run files or script of their own when made or changed (a prefab execs its file; a subscene
   // evaluates its level): never made or changed from JSON
   bool runsScript(const AbstractClassRep* rep)
   {
      return rep && (rep->isSubclassOf("Prefab") || rep->isSubclassOf("SubScene"));
   }

   // the static fields JSON passes: not the inspector's own kinds, not those kept out of files, not script
   // (command fields, or text that is run as script), and not those the object's place or identity hang on
   bool passesField(const AbstractClassRep::Field* f)
   {
      if (f->type >= AbstractClassRep::ARCFirstCustomField || f->type == TypeCommand ||
          f->flag.test(AbstractClassRep::FieldFlags::FIELD_ComponentInspectors) ||
          f->flag.test(AbstractClassRep::FieldFlags::FIELD_DontWriteToFile) || soundsLikeScript(f->pFieldname))
         return false;
      static StringTableEntry sName = StringTable->insert("name");
      static StringTableEntry sParent = StringTable->insert("parentGroup");
      static StringTableEntry sPid = StringTable->insert("persistentId");
      return f->pFieldname != sName && f->pFieldname != sParent && f->pFieldname != sPid;
   }

   // "field" or "field[3]": the field, and its index (NULL for none)
   const AbstractClassRep::Field* fieldByKey(SimObject* object, const std::string& key, std::string& index)
   {
      std::string name = key;
      index.clear();
      const size_t open = key.find('[');
      if (open != std::string::npos && key.back() == ']')
      {
         name = key.substr(0, open);
         index = key.substr(open + 1, key.size() - open - 2);
      }
      const AbstractClassRep::Field* f = object->getClassRep()->findField(StringTable->insert(name.c_str()));
      if (!f)
         return NULL;
      if (f->elementCount > 1 && index.empty())
         index = "0";
      if (!index.empty() && (dAtoi(index.c_str()) < 0 || dAtoi(index.c_str()) >= f->elementCount))
         return NULL;
      return f;
   }

   // a content field: one naming the shape, material, image, sound, cubemap or animation an object shows or
   // plays, by asset (not script, level, GUI or other assets, and not a file path)
   bool isContent(const AbstractClassRep::Field* f)
   {
      ConsoleBaseType* type = ConsoleBaseType::getType(f->type);
      if (!type)
         return false;
      const char* name = type->getTypeName();
      static const char* kinds[] = { "TypeShapeAsset", "TypeShapeAnimationAsset", "TypeMaterialAsset",
                                     "TypeImageAsset", "TypeSoundAsset", "TypeCubemapAsset" };
      for (U32 i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
         if (dStrncmp(name, kinds[i], dStrlen(kinds[i])) == 0)
            return true;
      return false;
   }

   void writeObject(rapidjson::Writer<rapidjson::StringBuffer>& w, SimObject* object, bool deep)
   {
      w.StartObject();
      w.Key("id");
      w.Int((int)object->getId());
      w.Key("class");
      w.String(object->getClassName());
      if (object->getName() && object->getName()[0])
      {
         w.Key("name");
         w.String(object->getName());
      }
      w.Key("fields");
      w.StartObject();
      // as SimObject::writeFields does: the fields that aren't at a new object's value
      ConsoleObject* defaultCon = ConsoleObject::create(object->getClassName());
      SimObject* defaults = dynamic_cast<SimObject*>(defaultCon);
      const AbstractClassRep::FieldList& list = object->getFieldList();
      for (U32 i = 0; i < list.size(); i++)
      {
         const AbstractClassRep::Field* f = &list[i];
         if (!passesField(f))
            continue;
         for (S32 j = 0; j < f->elementCount; j++)
         {
            char index[8];
            dSprintf(index, sizeof(index), "%d", j);
            const char* v = object->getDataField(f->pFieldname, index);
            if (!v)
               continue;
            const std::string value(v);
            if (!object->writeField(f->pFieldname, value.c_str()))
               continue;
            const char* d = defaults ? defaults->getDataField(f->pFieldname, index) : NULL;
            if (d && d[0] && dStricmp(d, value.c_str()) == 0)
               continue;
            if (f->elementCount == 1)
               w.Key(f->pFieldname);
            else
               w.Key((std::string(f->pFieldname) + "[" + index + "]").c_str());
            w.String(value.c_str());
         }
      }
      delete defaultCon;
      w.EndObject();
      SimSet* set = deep ? dynamic_cast<SimSet*>(object) : NULL;
      if (set)
      {
         w.Key("objects");
         w.StartArray();
         for (SimSet::iterator it = set->begin(); it != set->end(); ++it)
            writeObject(w, *it, true);
         w.EndArray();
      }
      w.EndObject();
   }
}

DefineEngineFunction(jsonArrayCount, S32, (const char* json), ,
   "How many items a JSON array has.\n"
   "@return the count, or -1 if the text isn't a JSON array\n")
{
   rapidjson::Document d;
   return parseArray(json, d) ? (S32)d.Size() : -1;
}

DefineEngineFunction(jsonArrayItem, String, (const char* json, S32 index), ,
   "One item of a JSON array, as jsonParseFields reads a member: text and numbers as they are, true and false as "
   "1 and 0, an array of numbers as a space-separated list, an object or other array as its JSON text.\n"
   "@return the item, or \"\" if there's no such item\n")
{
   rapidjson::Document d;
   if (!parseArray(json, d) || index < 0 || index >= (S32)d.Size())
      return String();
   return String(fieldText(d[(rapidjson::SizeType)index]).c_str());
}

DefineEngineFunction(jsonFromObject, String, (SimObject* object, bool deep), (false),
   "An object as JSON: {\"class\", \"name\", \"fields\": {...}}, its static fields that aren't at a new object's "
   "value as text (as a level file keeps them; an array field's elements as \"field[i]\"), and with deep, "
   "\"objects\": the same for each object in a set or group. Script (command fields, and fields run as script "
   "such as a spawn sphere's spawnProperties) and dynamic fields are left out, and so are name (given apart), "
   "parentGroup and persistentId.\n"
   "@return the JSON text (\"{}\" with no object)\n")
{
   if (!object)
      return String("{}");
   rapidjson::StringBuffer sb;
   rapidjson::Writer<rapidjson::StringBuffer> w(sb);
   writeObject(w, object, deep);
   return String(sb.GetString(), sb.GetSize());
}

namespace
{
   // the asset kind a content field of an object takes (TypeShapeAssetId gives ShapeAsset), or "" for none
   std::string contentKind(SimObject* object, const char* field, const AbstractClassRep::Field** found, std::string& index)
   {
      if (!object || runsScript(object->getClassRep()))
         return std::string();
      const AbstractClassRep::Field* f = fieldByKey(object, field, index);
      if (!f || !passesField(f) || !isContent(f))
         return std::string();
      if (found)
         *found = f;
      std::string kind(ConsoleBaseType::getType(f->type)->getTypeName() + 4);
      return kind.substr(0, kind.find("Asset") + 5);
   }
}

DefineEngineFunction(isContentField, String, (SimObject* object, const char* field), ,
   "Whether a field of an object names its content by asset (a shape, animation, material, image, sound or cubemap "
   "asset): \"field\" or \"field[i]\".\n"
   "@return the asset kind the field takes (such as ShapeAsset), or \"\" if it isn't a content field\n")
{
   std::string index;
   return String(contentKind(object, field, NULL, index).c_str());
}

DefineEngineFunction(setContentField, bool, (SimObject* object, const char* field, const char* value), ,
   "Swap an object's content: set a content field (see isContentField) as the inspector does, so the change "
   "reaches the object's ghosts. Any other field is refused.\n"
   "@return false if the object has no such content field\n")
{
   std::string index;
   const AbstractClassRep::Field* f = NULL;
   if (contentKind(object, field, &f, index).empty())
      return false;
   object->inspectPreApply();
   object->setDataField(f->pFieldname, index.empty() ? NULL : index.c_str(), value);
   object->inspectPostApply();
   return true;
}
