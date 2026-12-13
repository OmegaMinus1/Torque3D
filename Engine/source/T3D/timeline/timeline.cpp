//-----------------------------------------------------------------------------
// Timelines. See DESIGN.md next to this file.
//-----------------------------------------------------------------------------

#include "platform/platform.h"
#include "T3D/timeline/timeline.h"

#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "console/simPersistID.h"
#include "core/util/uuid.h"
#include "core/strings/stringFunctions.h"
#include "math/mQuat.h"
#include "math/mAngAxis.h"
#include "math/mMathFn.h"
#include "scene/sceneObject.h"
#include "T3D/lightBase.h"
#include "T3D/camera.h"
#include "T3D/gameBase/gameConnection.h"
#include "T3D/gameBase/processList.h"
#include "T3D/trigger.h"
#include "T3D/tsStatic.h"
#include "T3D/Scene.h"
#include "scene/simPath.h"
#include "ts/tsShapeInstance.h"
#include "collision/collision.h"
#include "console/consoleInternal.h"
#include "console/module.h"

namespace
{
   /// Whether an object is of a class or one derived from it, by name.
   inline bool isOfClass(SimObject* object, const char* className)
   {
      AbstractClassRep* rep = AbstractClassRep::findClassRep(className);
      return object && rep && object->getClassRep()->isClass(rep);
   }
}

IMPLEMENT_CONOBJECT(TimelineTrack);
IMPLEMENT_CONOBJECT(Timeline);

ConsoleDocClass(TimelineTrack,
   "@brief One track of a Timeline: a target and its keys or clips.\n\n"
   "Keys are the fields key[0], key[1] ...: \"time value... [ease]\". Clips are clip[0], clip[1] ...: "
   "\"time length what [arguments]\". Times are in milliseconds.\n\n"
   "@ingroup Timeline\n");

ConsoleDocClass(Timeline,
   "@brief A named sequence of tracks with its own clock, saved in the level.\n\n"
   "Its children are TimelineTracks. It runs on the server, one step every 32 ms tick.\n\n"
   "@ingroup Timeline\n");

IMPLEMENT_CALLBACK(Timeline, onStart, void, (), (),
   "Called when the timeline starts playing from a stop.\n");
IMPLEMENT_CALLBACK(Timeline, onEnd, void, (), (),
   "Called when the timeline reaches its end (or its start, playing backwards) and stops.\n");
IMPLEMENT_CALLBACK(Timeline, onLoop, void, (S32 loops), (loops),
   "Called each time the timeline loops.\n@param loops How many times it has looped.\n");
IMPLEMENT_CALLBACK(Timeline, onEvent, void, (const char* name, TimelineTrack* track), (name, track),
   "Called when an \"event\" clip is reached.\n@param name The clip's name.\n@param track Its track.\n");

namespace
{
   const S32 MaxKeys = 4096;

   // Split on spaces and tabs.
   void splitWords(const char* text, Vector<String>& out)
   {
      out.clear();
      const char* p = text;
      while (p && *p)
      {
         while (*p == ' ' || *p == '\t')
            p++;
         if (!*p)
            break;
         const char* start = p;
         while (*p && *p != ' ' && *p != '\t')
            p++;
         out.push_back(String(start, p - start));
      }
   }

   bool isNumber(const String& word)
   {
      if (word.isEmpty())
         return false;
      char* end = NULL;
      strtod(word.c_str(), &end);
      return end && *end == 0;
   }

   // Field names that sound like script, as the command port refuses them.
   bool soundsLikeScript(const char* name)
   {
      static const char* words[] = { "command", "script", "callback", "eval", "properties", "spawnif", "loadif", "tripif" };
      String lower = String::ToLower(name);
      for (U32 i = 0; i < sizeof(words) / sizeof(words[0]); i++)
         if (lower.find(words[i]) != String::NPos)
            return true;
      return false;
   }

   // Field types a Field track may key: plain numbers, colours and points.
   bool isPlainType(S32 type)
   {
      ConsoleBaseType* base = ConsoleBaseType::getType(type);
      if (!base)
         return false;
      static const char* names[] = { "TypeF32", "TypeS32", "TypeS8", "TypeRangedF32", "TypeRangedS32", "TypeF64",
                                     "TypeColorF", "TypeColorI", "TypeLinearColorF", "TypePoint2F", "TypePoint2I",
                                     "TypePoint3F", "TypePoint4F", "TypeBool" };
      const char* typeName = base->getTypeName();
      for (U32 i = 0; i < sizeof(names) / sizeof(names[0]); i++)
         if (dStricmp(typeName, names[i]) == 0)
            return true;
      return false;
   }

   S32 keyIndex(const char* slotName, const char* prefix)
   {
      const U32 len = dStrlen(prefix);
      if (dStrnicmp(slotName, prefix, len) != 0)
         return -1;
      const char* digits = slotName + len;
      if (!*digits)
         return -1;
      for (const char* d = digits; *d; d++)
         if (*d < '0' || *d > '9')
            return -1;
      return dAtoi(digits);
   }

   F32 catmullRom(F32 p0, F32 p1, F32 p2, F32 p3, F32 t)
   {
      const F32 t2 = t * t, t3 = t2 * t;
      return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                     (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
   }

   // Every runner, playing or not, in one list.
   Vector<TimelineRunner*> sRunners;
   U32 sNextRunner = 1;
   S32 sBusy = 0;
   S32 sEnded = 0;    ///< runners marked done and not yet deleted

   /// Held while runners run: ended runners are deleted only when the
   /// outermost call returns, so none goes while a call is inside it.
   struct Busy
   {
      Busy() { sBusy++; }
      ~Busy()
      {
         if (--sBusy == 0 && sEnded > 0)
            TimelineRunner::sweep();
      }
   };

   String timelineName(Timeline* timeline)
   {
      if (!timeline)
         return String("(gone)");
      return timeline->getName() ? String(timeline->getName()) : String(timeline->getIdString());
   }

   /// A sub clip's arguments: "<timeline> [inline|alongside] [loops=N] [map=From:To,...]".
   /// plays is N, or -1 when not given.
   void parseSub(const String& args, String& name, bool& inl, S32& plays, String& map, const char* warnFor)
   {
      Vector<String> words;
      splitWords(args.c_str(), words);
      name = words.empty() ? String() : words[0];
      inl = true;
      plays = -1;
      map = String();
      for (S32 i = 1; i < words.size(); i++)
      {
         const String& w = words[i];
         if (dStricmp(w, "inline") == 0)
            inl = true;
         else if (dStricmp(w, "alongside") == 0)
            inl = false;
         else if (dStrnicmp(w, "loops=", 6) == 0)
            plays = getMax(0, dAtoi(w.c_str() + 6));
         else if (dStrnicmp(w, "map=", 4) == 0)
            map = w.substr(4);
         else if (warnFor)
            Con::warnf("%s: a sub clip doesn't know \"%s\"", warnFor, w.c_str());
      }
   }

   /// How many times a sub clip plays its child: its loops=, else the
   /// child's own loop fields. 0 is for ever.
   S32 subPlays(S32 plays, Timeline* child)
   {
      if (plays >= 0)
         return plays;
      const char* loop = child->getDataField(StringTable->insert("loop"), NULL);
      if (!dAtob(loop))
         return 1;
      const S32 count = dAtoi(child->getDataField(StringTable->insert("loopCount"), NULL));
      return count < 0 ? 0 : count + 1;
   }

   /// A script function of the named object's own namespace (as level and
   /// core scripts define them: function TimelineScript::ready(...)), not an
   /// engine method it inherits, such as delete or schedule.
   bool isScriptMethod(SimObject* object, const String& name)
   {
      if (!object || !object->getNamespace() || name.isEmpty())
         return false;
      Namespace::Entry* entry = object->getNamespace()->lookup(StringTable->insert(name.c_str()));
      return entry && entry->mModule && entry->mType == Namespace::Entry::ConsoleFunctionType && entry->mNamespace &&
             entry->mNamespace->mName && object->getName() && dStricmp(entry->mNamespace->mName, object->getName()) == 0;
   }

   bool isIdentifier(const String& name)
   {
      if (name.isEmpty())
         return false;
      for (U32 i = 0; i < name.length(); i++)
      {
         const char c = name[i];
         const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (i > 0 && c >= '0' && c <= '9');
         if (!ok)
            return false;
      }
      return true;
   }
}

//-----------------------------------------------------------------------------
// TimelineTrack
//-----------------------------------------------------------------------------

TimelineTrack::TimelineTrack()
   : mKind(StringTable->insert("Object")),
     mField(StringTable->EmptyString()),
     mMute(false),
     mCurve(false),
     mKindId(KindObject),
     mDirty(true),
     mFieldChecked(false),
     mFieldAllowed(false)
{
}

void TimelineTrack::initPersistFields()
{
   docsURL;
   addField("kind", TypeCaseString, Offset(mKind, TimelineTrack),
      "What the track drives: Object, Light, Field, Events, Camera, Sub (clips that start other timelines), "
      "Wait (clips that hold the timeline until something is true), Animation (clips that play sequences), Path "
      "(clips that walk an object along a Path), Scene (time of day, fog, wind and sky keys) or Script (clips that "
      "call the level script's functions).");
   addField("target", TypeRealString, Offset(mTarget, TimelineTrack),
      "The object it drives: its persistent id, or its name. A Camera track without one drives a camera the "
      "timeline makes while its cutscene runs.");
   addField("field", TypeCaseString, Offset(mField, TimelineTrack),
      "For a Field track, the field it keys: a plain number, colour or point field.");
   addField("label", TypeRealString, Offset(mLabel, TimelineTrack), "A name to show for the track.");
   addField("mute", TypeBool, Offset(mMute, TimelineTrack), "A muted track does nothing.");
   addField("curve", TypeBool, Offset(mCurve, TimelineTrack),
      "Positions follow a curve through the keys instead of straight lines between them.");
   Parent::initPersistFields();
}

bool TimelineTrack::onAdd()
{
   if (!Parent::onAdd())
      return false;
   mDirty = true;
   return true;
}

void TimelineTrack::onDynamicModified(const char* slotName, const char* newValue)
{
   Parent::onDynamicModified(slotName, newValue);
   mDirty = true;
}

TimelineTrack::Kind TimelineTrack::getKind()
{
   if (dStricmp(mKind, "Object") == 0) return KindObject;
   if (dStricmp(mKind, "Light") == 0) return KindLight;
   if (dStricmp(mKind, "Field") == 0) return KindField;
   if (dStricmp(mKind, "Events") == 0) return KindEvents;
   if (dStricmp(mKind, "Camera") == 0) return KindCamera;
   if (dStricmp(mKind, "Sub") == 0) return KindSub;
   if (dStricmp(mKind, "Wait") == 0) return KindWait;
   if (dStricmp(mKind, "Animation") == 0) return KindAnimation;
   if (dStricmp(mKind, "Path") == 0) return KindPath;
   if (dStricmp(mKind, "Scene") == 0) return KindScene;
   if (dStricmp(mKind, "Script") == 0) return KindScript;
   return KindUnknown;
}

TimelineTrack::Ease TimelineTrack::easeFromName(const char* name, bool* known)
{
   if (known)
      *known = true;
   if (dStricmp(name, "smooth") == 0) return EaseSmooth;
   if (dStricmp(name, "linear") == 0) return EaseLinear;
   if (dStricmp(name, "step") == 0) return EaseStep;
   if (known)
      *known = false;
   return EaseSmooth;
}

F32 TimelineTrack::ease(Ease e, F32 t)
{
   t = mClampF(t, 0.0f, 1.0f);
   switch (e)
   {
      case EaseLinear: return t;
      case EaseStep: return t >= 1.0f ? 1.0f : 0.0f;
      default: return t * t * (3.0f - 2.0f * t);
   }
}

void TimelineTrack::parse()
{
   mDirty = false;
   mKindId = getKind();
   mKeys.clear();
   mClips.clear();
   mFieldChecked = false;

   // Keys and clips are dynamic fields key<n> and clip<n>; gather them in
   // order of their number, then sort by time.
   SimFieldDictionary* fields = getFieldDictionary();
   if (!fields)
      return;

   Vector<String> words;
   for (SimFieldDictionaryIterator it(fields); *it; ++it)
   {
      SimFieldDictionary::Entry* entry = *it;
      if (!entry->value || !*entry->value)
         continue;

      if (keyIndex(entry->slotName, "key") >= 0 && mKeys.size() < MaxKeys)
      {
         splitWords(entry->value, words);
         if (words.size() < 2 || !isNumber(words[0]))
         {
            Con::warnf("%s: %s = \"%s\" is not \"time value... [ease]\"", getIdString(), entry->slotName, entry->value);
            continue;
         }
         Key key;
         key.time = dAtoi(words[0]);
         key.ease = EaseSmooth;
         key.mask = 0;
         if (mKindId == KindScene)
            key.value.setSize(SceneCount);
         for (S32 i = 1; i < words.size(); i++)
         {
            const S32 eq = mKindId == KindScene ? words[i].find('=') : -1;
            if (eq > 0)
            {
               // A Scene key's named values: time=0.5 fog=0.02 fogColor=0.6,0.6,0.7 wind=2 sky=30 sun=1.
               const String name = words[i].substr(0, eq);
               const String value = words[i].substr(eq + 1);
               if (dStricmp(name, "fogColor") == 0)
               {
                  String rgb = value;
                  rgb.replace(',', ' ');
                  Vector<String> parts;
                  splitWords(rgb.c_str(), parts);
                  for (S32 c = 0; c < 3 && c < parts.size(); c++)
                  {
                     key.value[SceneFogR + c] = dAtof(parts[c]);
                     key.mask |= 1 << (SceneFogR + c);
                  }
                  continue;
               }
               static const char* names[] = { "time", "fog", NULL, NULL, NULL, "wind", "sky", "sun" };
               bool known = false;
               for (S32 c = 0; c < SceneCount && !known; c++)
                  if (names[c] && dStricmp(name, names[c]) == 0 && isNumber(value))
                  {
                     key.value[c] = dAtof(value);
                     key.mask |= 1 << c;
                     known = true;
                  }
               if (!known)
                  Con::warnf("%s: %s: a Scene key takes time=, fog=, fogColor=r,g,b, wind=, sky= and sun=, not \"%s\"",
                             getIdString(), entry->slotName, words[i].c_str());
               continue;
            }
            if (isNumber(words[i]) && mKindId != KindScene)
               key.value.push_back(dAtof(words[i]));
            else
            {
               bool known;
               key.ease = easeFromName(words[i], &known);
               if (!known)
                  Con::warnf("%s: %s has an unknown ease \"%s\"", getIdString(), entry->slotName, words[i].c_str());
            }
         }
         mKeys.push_back(key);
      }
      else if (keyIndex(entry->slotName, "clip") >= 0 && mClips.size() < MaxKeys)
      {
         splitWords(entry->value, words);
         if (words.size() < 3 || !isNumber(words[0]) || !isNumber(words[1]))
         {
            Con::warnf("%s: %s = \"%s\" is not \"time length what [arguments]\"", getIdString(), entry->slotName, entry->value);
            continue;
         }
         Clip clip;
         clip.time = dAtoi(words[0]);
         clip.length = getMax(0, dAtoi(words[1]));
         clip.what = words[2];
         bool alongside = false;
         for (S32 i = 3; i < words.size(); i++)
         {
            if (i > 3)
               clip.args += " ";
            clip.args += words[i];
            if (i > 3 && dStricmp(words[i], "alongside") == 0)
               alongside = true;
         }
         // Where the timeline may hold: an inline sub clip, or a wait.
         clip.hold = (mKindId == KindSub && dStricmp(clip.what, "sub") == 0 && !alongside) ||
                     (mKindId == KindWait && dStricmp(clip.what, "wait") == 0);
         mClips.push_back(clip);
      }
   }

   // Stable insertion sorts: few keys, and equal times keep their order.
   for (S32 i = 1; i < mKeys.size(); i++)
      for (S32 j = i; j > 0 && mKeys[j - 1].time > mKeys[j].time; j--)
      {
         Key k = mKeys[j - 1]; mKeys[j - 1] = mKeys[j]; mKeys[j] = k;
      }
   for (S32 i = 1; i < mClips.size(); i++)
      for (S32 j = i; j > 0 && mClips[j - 1].time > mClips[j].time; j--)
      {
         Clip c = mClips[j - 1]; mClips[j - 1] = mClips[j]; mClips[j] = c;
      }
}

S32 TimelineTrack::getEnd()
{
   if (mDirty)
      parse();
   S32 end = 0;
   for (S32 i = 0; i < mKeys.size(); i++)
      end = getMax(end, mKeys[i].time);
   // A sub or wait clip takes no time of its own: the timeline holds there,
   // or goes on.
   const bool instant = mKindId == KindSub || mKindId == KindWait;
   const bool measured = mKindId == KindAnimation || mKindId == KindPath;
   for (S32 i = 0; i < mClips.size(); i++)
      end = getMax(end, mClips[i].time + (instant ? 0 : measured ? clipLength(mClips[i]) : mClips[i].length));
   return end;
}

SimObject* TimelineTrack::findTarget(const String& name)
{
   if (name.isEmpty())
      return NULL;

   // A persistent id, as the level file writes it, with or without braces.
   String id = name;
   if (id.length() == 38 && id[0] == '{' && id[37] == '}')
      id = id.substr(1, 36);
   if (id.length() == 36)
   {
      Torque::UUID uuid;
      if (uuid.fromString(id.c_str()))
      {
         SimPersistID* pid = SimPersistID::find(uuid);
         return pid ? pid->getObject() : NULL;
      }
   }
   return Sim::findObject(name.c_str());
}

SimObject* TimelineTrack::getTarget()
{
   if (mTargetObject.isNull() || mTargetResolved != mTarget)
   {
      mTargetObject = findTarget(mTarget);
      mTargetResolved = mTarget;
      mFieldChecked = false;
   }
   return mTargetObject;
}

void TimelineTrack::evaluate(S32 time, Vector<F32>& out) const
{
   out.clear();
   if (mKeys.empty())
      return;

   // Before the first key or after the last, hold.
   if (time <= mKeys.first().time)
   {
      out = mKeys.first().value;
      return;
   }
   if (time >= mKeys.last().time)
   {
      out = mKeys.last().value;
      return;
   }

   S32 i = 0;
   while (i + 1 < mKeys.size() && mKeys[i + 1].time <= time)
      i++;
   const Key& a = mKeys[i];
   const Key& b = mKeys[i + 1];
   const S32 span = b.time - a.time;
   const F32 t = ease(a.ease, span > 0 ? F32(time - a.time) / F32(span) : 1.0f);

   const S32 count = getMin(a.value.size(), b.value.size());
   out.setSize(count);
   for (S32 c = 0; c < count; c++)
      out[c] = a.value[c] + (b.value[c] - a.value[c]) * t;
   // Values only one of the keys has are held from the earlier key.
   for (S32 c = count; c < a.value.size(); c++)
      out.push_back(a.value[c]);

   if ((mKindId == KindObject || mKindId == KindCamera) && count >= 7)
   {
      // The position along a curve through the keys, if asked for.
      if (mCurve)
      {
         const Key& k0 = mKeys[getMax(i - 1, 0)];
         const Key& k3 = mKeys[getMin(i + 2, mKeys.size() - 1)];
         if (k0.value.size() >= 3 && k3.value.size() >= 3)
            for (S32 c = 0; c < 3; c++)
               out[c] = catmullRom(k0.value[c], a.value[c], b.value[c], k3.value[c], t);
      }

      // The rotation the shortest way round.
      QuatF qa(AngAxisF(Point3F(a.value[3], a.value[4], a.value[5]), a.value[6]));
      QuatF qb(AngAxisF(Point3F(b.value[3], b.value[4], b.value[5]), b.value[6]));
      QuatF q;
      q.interpolate(qa, qb, t);
      AngAxisF aa(q);
      out[3] = aa.axis.x; out[4] = aa.axis.y; out[5] = aa.axis.z; out[6] = aa.angle;
   }
}

bool TimelineTrack::fieldAllowed(SimObject* target)
{
   if (mFieldChecked)
      return mFieldAllowed;
   mFieldChecked = true;
   mFieldAllowed = false;

   if (!mField || !*mField || soundsLikeScript(mField))
   {
      Con::warnf("%s: a Field track can't key \"%s\"", getIdString(), mField ? mField : "");
      return false;
   }
   const AbstractClassRep::Field* f = target->getClassRep()->findField(mField);
   if (!f || !isPlainType(f->type))
   {
      Con::warnf("%s: %s has no number, colour or point field \"%s\"", getIdString(), target->getClassName(), mField);
      return false;
   }
   mFieldAllowed = true;
   return true;
}

void TimelineTrack::applyObject(SimObject* target, const Vector<F32>& v)
{
   SceneObject* object = dynamic_cast<SceneObject*>(target);
   if (!object || v.size() < 3)
      return;

   MatrixF mat = object->getTransform();
   if (v.size() >= 7)
   {
      AngAxisF aa(Point3F(v[3], v[4], v[5]), v[6]);
      aa.setMatrix(&mat);
   }
   mat.setPosition(Point3F(v[0], v[1], v[2]));
   object->setTransform(mat);
   if (v.size() >= 10)
      object->setScale(Point3F(v[7], v[8], v[9]));
}

void TimelineTrack::applyLight(SimObject* target, const Vector<F32>& v)
{
   LightBase* light = dynamic_cast<LightBase*>(target);
   if (!light || v.empty())
      return;

   light->setDataField(StringTable->insert("brightness"), NULL, String::ToString("%g", v[0]));
   if (v.size() >= 4)
      light->setDataField(StringTable->insert("color"), NULL, String::ToString("%g %g %g 1", v[1], v[2], v[3]));
   if (v.size() >= 5)
   {
      // A point light's radius, a spot light's range.
      StringTableEntry range = light->getClassRep()->findField(StringTable->insert("radius")) ?
         StringTable->insert("radius") : StringTable->insert("range");
      light->setDataField(range, NULL, String::ToString("%g", v[4]));
   }
   light->inspectPostApply();
}

void TimelineTrack::applyField(SimObject* target, const Vector<F32>& v)
{
   if (v.empty() || !fieldAllowed(target))
      return;
   String text;
   for (S32 i = 0; i < v.size(); i++)
      text += String::ToString(i ? " %g" : "%g", v[i]);
   target->setDataField(mField, NULL, text);
   target->inspectPostApply();
}

void TimelineTrack::applyCamera(SimObject* target, const Vector<F32>& v)
{
   applyObject(target, v);
   ShapeBase* shape = dynamic_cast<ShapeBase*>(target);
   if (shape && v.size() >= 8)
      shape->setCameraFov(v[7]);
}

void TimelineTrack::valueAt(S32 time, Vector<F32>& out)
{
   if (mDirty)
      parse();
   if (mKindId == KindScene)
   {
      // A Scene track's values by name order: time fog fogR fogG fogB wind sky sun.
      F32 v[SceneCount];
      U32 mask;
      evaluateScene(time, v, mask);
      out.clear();
      for (S32 c = 0; c < SceneCount; c++)
         out.push_back((mask & (1 << c)) ? v[c] : 0.0f);
      return;
   }
   evaluate(time, out);
}

//-----------------------------------------------------------------------------
// Animation, Path and Scene tracks
//-----------------------------------------------------------------------------

bool TimelineTrack::smPreview = false;

namespace
{
   Vector<String> sWarned;

   /// Warn about something once a run, keyed by what it is about.
   void warnOnce(const String& key, const String& text)
   {
      for (S32 i = 0; i < sWarned.size(); i++)
         if (sWarned[i].equal(key, String::NoCase))
            return;
      if (sWarned.size() < 1024)
         sWarned.push_back(key);
      Con::warnf("%s", text.c_str());
   }

   /// "name=value" words of clip arguments.
   bool argValue(const String& word, const char* name, String& out)
   {
      const U32 len = dStrlen(name);
      if (word.length() <= len || dStrnicmp(word.c_str(), name, len) != 0 || word[len] != '=')
         return false;
      out = word.substr(len + 1);
      return true;
   }

   struct AnimArgs
   {
      String seq;
      F32 speed;
      F32 blend;
      bool loop;
      S32 slot;
   };

   /// "play <sequence> [speed=1] [blend=0.25] [loop] [slot=0]"
   void parseAnim(const String& args, AnimArgs& a)
   {
      Vector<String> words;
      splitWords(args.c_str(), words);
      a.seq = words.empty() ? String() : words[0];
      a.speed = 1.0f;
      a.blend = 0.25f;
      a.loop = false;
      a.slot = 0;
      String v;
      for (S32 i = 1; i < words.size(); i++)
      {
         if (argValue(words[i], "speed", v)) a.speed = dAtof(v);
         else if (argValue(words[i], "blend", v)) a.blend = getMax(0.0f, (F32)dAtof(v));
         else if (argValue(words[i], "slot", v)) a.slot = mClamp(dAtoi(v), 0, (S32)ShapeBase::MaxScriptThreads - 1);
         else if (dStricmp(words[i], "loop") == 0) a.loop = true;
      }
      if (mFabs(a.speed) < 0.001f)
         a.speed = 0.001f;
   }

   struct PathArgs
   {
      String path;
      F32 speed;          ///< m/s, or <0 for the markers' msToNext
      String walk;
      F32 groundSpeed;    ///< metres one walk cycle covers, or <0 for the shape's ground transform
      String run;
      F32 runAbove;
      F32 runGroundSpeed;
      F32 turn;           ///< degrees a second, 0 for no limit
      F32 blend;
      S32 slot;
      bool ground, fromHere, bank, upright;
   };

   /// "path <Path> [speed=m/s] [seq=walk] [groundSpeed=m] [run=run runAbove=m/s
   ///  runGroundSpeed=m] [ground] [fromHere] [turn=deg/s] [bank] [upright] [blend=s] [slot=0]"
   void parsePath(const String& args, PathArgs& a)
   {
      Vector<String> words;
      splitWords(args.c_str(), words);
      a.path = words.empty() ? String() : words[0];
      a.speed = -1.0f;
      a.walk = "walk";
      a.groundSpeed = -1.0f;
      a.run = String();
      a.runAbove = -1.0f;
      a.runGroundSpeed = -1.0f;
      a.turn = 180.0f;
      a.blend = 0.25f;
      a.slot = 0;
      a.ground = a.fromHere = a.bank = a.upright = false;
      String v;
      for (S32 i = 1; i < words.size(); i++)
      {
         const String& w = words[i];
         if (argValue(w, "speed", v)) a.speed = getMax(0.01f, (F32)dAtof(v));
         else if (argValue(w, "seq", v)) a.walk = v;
         else if (argValue(w, "groundSpeed", v)) a.groundSpeed = dAtof(v);
         else if (argValue(w, "run", v)) a.run = v;
         else if (argValue(w, "runAbove", v)) a.runAbove = dAtof(v);
         else if (argValue(w, "runGroundSpeed", v)) a.runGroundSpeed = dAtof(v);
         else if (argValue(w, "turn", v)) a.turn = getMax(0.0f, (F32)dAtof(v));
         else if (argValue(w, "blend", v)) a.blend = getMax(0.0f, (F32)dAtof(v));
         else if (argValue(w, "slot", v)) a.slot = mClamp(dAtoi(v), 0, (S32)ShapeBase::MaxScriptThreads - 1);
         else if (dStricmp(w, "ground") == 0) a.ground = true;
         else if (dStricmp(w, "fromHere") == 0) a.fromHere = true;
         else if (dStricmp(w, "bank") == 0) a.bank = true;
         else if (dStricmp(w, "upright") == 0) a.upright = true;
      }
   }

   // Shapes: a ShapeBase's script threads, or a TSStatic's ambient thread.

   const TSShape* animShape(SimObject* object)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         return sb->getShape();
      if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
         return ts->getShapeInstance() ? ts->getShapeInstance()->getShape() : NULL;
      return NULL;
   }

   struct SeqInfo
   {
      S32 index;
      F32 duration;        ///< seconds
      F32 cycleDistance;   ///< metres the ground transform covers in one cycle, 0 if none
      bool cyclic;
   };

   bool seqInfo(const TSShape* shape, const String& name, SeqInfo& out)
   {
      out.index = shape && name.isNotEmpty() ? shape->findSequence(name) : -1;
      if (out.index < 0)
         return false;
      const TSShape::Sequence& seq = shape->sequences[out.index];
      out.duration = getMax(seq.duration, 0.001f);
      out.cyclic = seq.isCyclic();
      out.cycleDistance = 0.0f;
      if (seq.numGroundFrames > 0)
      {
         const Point3F& g = shape->groundTranslations[seq.firstGroundFrame + seq.numGroundFrames - 1];
         out.cycleDistance = Point2F(g.x, g.y).len();
      }
      return true;
   }

   S32 animSeq(SimObject* object, S32 slot)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         return sb->getThreadSequence(slot);
      if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
      {
         const char* name = ts->getSequenceName();
         return *name && ts->getShapeInstance() ? ts->getShapeInstance()->getShape()->findSequence(name) : -1;
      }
      return -1;
   }

   F32 animPos(SimObject* object, S32 slot)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         return sb->getThreadPos(slot);
      if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
         return ts->getSequencePosition();
      return 0.0f;
   }

   void animPlay(SimObject* object, S32 slot, S32 seq, F32 pos, F32 timeScale, F32 blend)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         sb->transitionThread(slot, seq, pos, timeScale, blend);
      else if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
      {
         const TSShape* shape = animShape(object);
         if (shape)
            ts->playSequence(shape->getName(shape->sequences[seq].nameIndex), timeScale, pos, blend);
      }
   }

   /// Whether the thread blends from its last sequence: its position is then
   /// the blend's, and isn't set.
   bool animBlending(SimObject* object, S32 slot)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         return sb->isThreadInTransition(slot);
      if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
         return ts->isSequenceInTransition();
      return false;
   }

   /// Keep a playing thread at a time scale, and at a position if asked.
   void animKeep(SimObject* object, S32 slot, F32 timeScale, bool setPos, F32 pos)
   {
      if (setPos && animBlending(object, slot))
         setPos = false;
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
      {
         if (sb->getThreadState(slot) != 0)  // not playing: play from where it is
            sb->playThread(slot);
         sb->setThreadTimeScale(slot, timeScale);
         if (setPos)
            sb->setThreadPosition(slot, mClampF(pos, 0.0f, 1.0f));
      }
      else if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
      {
         ts->setSequenceTimeScale(timeScale);
         if (setPos)
            ts->setSequencePosition(pos);
      }
   }

   /// Take a sequence off a shape: a ShapeBase's thread goes, a TSStatic's
   /// ambient thread stops where it is.
   void animClear(SimObject* object, S32 slot)
   {
      if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
         sb->destroyThread(slot);
      else if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
         ts->clearSequence();
   }

   F32 wrapAngle(F32 a)
   {
      while (a > M_PI_F) a -= M_2PI_F;
      while (a < -M_PI_F) a += M_2PI_F;
      return a;
   }

   /// Heading clockwise from +Y, as Torque's yaw.
   F32 yawOf(const Point3F& dir, F32 fallback)
   {
      return Point2F(dir.x, dir.y).lenSquared() > 1e-10f ? mAtan2(dir.x, dir.y) : fallback;
   }

   F32 yawOfMatrix(const MatrixF& mat)
   {
      Point3F f;
      mat.getColumn(1, &f);
      return yawOf(f, 0.0f);
   }

   /// A transform facing yaw, pitched and banked.
   MatrixF facing(const Point3F& pos, F32 yaw, F32 pitch, F32 roll)
   {
      const F32 sy = mSin(yaw), cy = mCos(yaw), sp = mSin(pitch), cp = mCos(pitch);
      Point3F f(sy * cp, cy * cp, sp);
      Point3F r(cy, -sy, 0.0f);
      Point3F u = mCross(r, f);
      if (roll != 0.0f)
      {
         const F32 sr = mSin(roll), cr = mCos(roll);
         Point3F r2 = r * cr + u * sr;
         Point3F u2 = u * cr - r * sr;
         r = r2;
         u = u2;
      }
      MatrixF mat(true);
      mat.setColumn(0, r);
      mat.setColumn(1, f);
      mat.setColumn(2, u);
      mat.setPosition(pos);
      return mat;
   }

   /// A Path's markers in their order.
   void pathMarkers(SimPath::Path* path, Vector<Marker*>& out)
   {
      out.clear();
      for (SimSetIterator it(path); *it; ++it)
      {
         Marker* m = dynamic_cast<Marker*>(*it);
         if (m)
         {
            S32 at = out.size();
            while (at > 0 && out[at - 1]->mSeqNum > m->mSeqNum)
               at--;
            out.insert(at, m);
         }
      }
   }

   /// Drop a point onto what is below it: terrain, or a static object.
   Point3F dropToGround(const Point3F& p, SceneObject* self)
   {
      RayInfo ri;
      const U32 mask = TerrainObjectType | TerrainLikeObjectType | StaticShapeObjectType | StaticObjectType | InteriorLikeObjectType;
      const bool had = self && self->isCollisionEnabled();
      if (had)
         self->disableCollision();
      Point3F out = p;
      if (gServerContainer.castRay(p + Point3F(0, 0, 25.0f), p - Point3F(0, 0, 1000.0f), mask, &ri))
         out = ri.point;
      if (had)
         self->enableCollision();
      return out;
   }

   /// Objects of a class in the level: the root scene, then MissionCleanup.
   SimObject* findInGroup(SimGroup* group, const char* className, S32 depth)
   {
      if (!group || depth > 16)
         return NULL;
      for (SimSetIterator it(group); *it; ++it)
      {
         SimObject* obj = *it;
         if (isOfClass(obj, className))
         {
            NetObject* net = dynamic_cast<NetObject*>(obj);
            if (!net || net->isServerObject())
               return obj;
         }
      }
      for (S32 i = 0; i < group->size(); i++)
      {
         SimGroup* child = dynamic_cast<SimGroup*>((*group)[i]);
         if (child && !dynamic_cast<SimPath::Path*>(child))
            if (SimObject* found = findInGroup(child, className, depth + 1))
               return found;
      }
      return NULL;
   }

   SimObject* findLevelObject(const char* className)
   {
      SimObject* found = findInGroup(Scene::getRootScene(), className, 0);
      if (!found)
      {
         SimGroup* cleanup = NULL;
         if (Sim::findObject("MissionCleanup", cleanup))
            found = findInGroup(cleanup, className, 0);
      }
      return found;
   }

   const char* sSceneNames[TimelineTrack::SceneCount] = { "time", "fog", "fogR", "fogG", "fogB", "wind", "sky", "sun" };

   /// Each Scene value's object class and field.
   void sceneTarget(S32 value, const char*& className, const char*& field)
   {
      switch (value)
      {
         case TimelineTrack::SceneTime: className = "TimeOfDay"; field = "time"; break;
         case TimelineTrack::SceneFog: className = "LevelInfo"; field = "fogDensity"; break;
         case TimelineTrack::SceneFogR:
         case TimelineTrack::SceneFogG:
         case TimelineTrack::SceneFogB: className = "LevelInfo"; field = "fogColor"; break;
         case TimelineTrack::SceneWind: className = "ForestWindEmitter"; field = "strength"; break;
         case TimelineTrack::SceneSky: className = "ScatterSky"; field = "skyBrightness"; break;
         default: className = "ScatterSky"; field = "brightness"; break;
      }
   }

   /// The level script's path, as exec gave it, with ".dso" taken off.
   bool samePath(const char* a, const char* b)
   {
      if (!a || !b || !*a || !*b)
         return false;
      char fa[1024], fb[1024];
      Platform::makeFullPathName(a, fa, sizeof(fa));
      Platform::makeFullPathName(b, fb, sizeof(fb));
      String sa(fa), sb(fb);
      if (String::ToLower(sa).endsWith(".dso")) sa = sa.substr(0, sa.length() - 4);
      if (String::ToLower(sb).endsWith(".dso")) sb = sb.substr(0, sb.length() - 4);
      return sa.equal(sb, String::NoCase);
   }

   bool levelScriptDefines(const String& name)
   {
      const char* script = Con::getVariable("$Timeline::levelScript");
      if (!script || !*script || !isIdentifier(name))
         return false;
      Namespace::Entry* entry = Namespace::global()->lookup(StringTable->insert(name.c_str()));
      if (!entry || !entry->mModule || entry->mType != Namespace::Entry::ConsoleFunctionType)
         return false;
      return samePath(entry->mModule->getPath(), script);
   }
}

TimelineTrack::TargetState& TimelineTrack::stateFor(SimObject* target)
{
   for (S32 i = mStates.size() - 1; i >= 0; i--)
      if (mStates[i].target.isNull())
         mStates.erase(i);
   for (S32 i = 0; i < mStates.size(); i++)
      if (mStates[i].target.getObject() == target)
         return mStates[i];
   mStates.increment();
   TargetState& s = mStates.last();
   s.target = target;
   s.clip = -1;
   s.ended = false;
   s.lastTime = 0;
   s.dir = 1;
   s.seq = -1;
   s.slot = 0;
   s.hasOrigin = false;
   s.origin.identity();
   return s;
}

void TimelineTrack::resetState(SimObject* target)
{
   if (!target)
   {
      mStates.clear();
      return;
   }
   for (S32 i = mStates.size() - 1; i >= 0; i--)
      if (mStates[i].target.isNull() || mStates[i].target.getObject() == target)
         mStates.erase(i);
}

String TimelineTrack::saveAnimation(SimObject* object)
{
   String out;
   if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
   {
      for (U32 i = 0; i < ShapeBase::MaxScriptThreads; i++)
         out += String::ToString("%d %d %g %g ", sb->getThreadSequence(i), sb->getThreadState(i),
                                 sb->getThreadTimeScale(i), sb->getThreadPos(i));
   }
   else if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
   {
      const char* name = ts->getSequenceName();
      out = String::ToString("%s %d %g %g", *name ? name : "-", ts->isAnimated() ? 1 : 0,
                             ts->getSequenceTimeScale(), ts->getSequencePosition());
   }
   return out;
}

void TimelineTrack::restoreAnimation(SimObject* object, const String& saved)
{
   Vector<String> w;
   splitWords(saved.c_str(), w);
   if (ShapeBase* sb = dynamic_cast<ShapeBase*>(object))
   {
      for (U32 i = 0; i < ShapeBase::MaxScriptThreads && (S32)(i * 4 + 3) < w.size(); i++)
      {
         const S32 seq = dAtoi(w[i * 4]);
         const S32 state = dAtoi(w[i * 4 + 1]);
         const F32 scale = dAtof(w[i * 4 + 2]);
         const F32 pos = dAtof(w[i * 4 + 3]);
         if (seq < 0)
         {
            if (sb->getThreadSequence(i) >= 0)
               sb->destroyThread(i);
            continue;
         }
         sb->transitionThread(i, seq, pos, scale, 0.0f);
         if (state == 1)
            sb->stopThread(i);
         else if (state == 2)
            sb->pauseThread(i);
      }
   }
   else if (TSStatic* ts = dynamic_cast<TSStatic*>(object))
   {
      if (w.size() < 4 || w[0] == String("-"))
      {
         if (*ts->getSequenceName())
            ts->clearSequence();
         return;
      }
      ts->playSequence(w[0], dAtof(w[2]), dAtof(w[3]), 0.0f);
      if (!dAtob(w[1]))
         ts->stopSequence();
   }
}

S32 TimelineTrack::clipLength(const Clip& clip)
{
   if (mKindId == KindAnimation && clip.length == 0 && dStricmp(clip.what, "play") == 0)
   {
      AnimArgs a;
      parseAnim(clip.args, a);
      SeqInfo info;
      if (a.loop || !seqInfo(animShape(getTarget()), a.seq, info))
         return 0;
      return (S32)mCeil(info.duration / mFabs(a.speed) * 1000.0f);
   }
   if (mKindId == KindPath && dStricmp(clip.what, "path") == 0)
   {
      for (S32 i = 0; i < mClips.size(); i++)
         if (mClips[i].time == clip.time && mClips[i].args == clip.args)
         {
            SceneObject* object = dynamic_cast<SceneObject*>(getTarget());
            if (!object)
               return clip.length;
            TargetState& state = stateFor(object);
            const bool had = state.hasOrigin;
            if (!had)
               state.origin = object->getTransform();
            Walk* walk = walkFor(i, object, state);
            return walk ? (S32)mCeil(walk->duration) : clip.length;
         }
   }
   return clip.length;
}

S32 TimelineTrack::clipLength(S32 time, S32 length, const char* what, const char* args)
{
   if (mDirty)
      parse();
   Vector<String> words;
   splitWords(args, words);
   String joined;
   for (S32 i = 0; i < words.size(); i++)
      joined += (i ? " " : "") + words[i];
   for (S32 i = 0; i < mClips.size(); i++)
      if (mClips[i].time == time && mClips[i].length == length && dStricmp(mClips[i].what, what) == 0 &&
          mClips[i].args.equal(joined, String::NoCase))
         return clipLength(mClips[i]);
   return length;
}

void TimelineTrack::applyAnimation(S32 time, SimObject* target)
{
   const TSShape* shape = animShape(target);
   if (!shape)
   {
      warnOnce(String::ToString("anim-shape-%d", getId()),
               String::ToString("%s: an Animation track needs a shape (ShapeBase or TSStatic), not %s", getIdString(),
                                target->getClassName()));
      return;
   }
   TargetState& st = stateFor(target);
   if (time != st.lastTime)
      st.dir = time > st.lastTime ? 1 : -1;
   st.lastTime = time;

   // The clip in force: the last that has started.
   S32 active = -1;
   for (S32 i = 0; i < mClips.size(); i++)
      if (mClips[i].time <= time && dStricmp(mClips[i].what, "play") == 0)
         active = i;
   AnimArgs a;
   SeqInfo info;
   info.index = -1;
   bool ended = false;
   F32 pos = 0.0f;
   if (active >= 0)
   {
      const Clip& clip = mClips[active];
      parseAnim(clip.args, a);
      if (!seqInfo(shape, a.seq, info))
      {
         warnOnce(String::ToString("anim-seq-%d-%s", getId(), a.seq.c_str()),
                  String::ToString("%s: the shape of %s has no sequence \"%s\"", getIdString(), target->getIdString(),
                                   a.seq.c_str()));
         active = -1;
      }
      else
      {
         const S32 len = clipLength(clip);
         const S32 local = time - clip.time;
         if (len > 0 && local >= len)
            ended = true;
         const F32 elapsed = F32(ended ? len : local) / 1000.0f * a.speed;
         pos = (a.speed >= 0.0f ? 0.0f : 1.0f) + elapsed / info.duration;
         if (a.loop)
            pos -= mFloor(pos);
         else
            pos = mClampF(pos, 0.0f, 1.0f);
         // A loop clip's end shows its last frame, not its first.
         if (ended && a.loop && pos < 0.0001f && len > 0)
            pos = 1.0f;
      }
   }

   const S32 current = animSeq(target, st.slot);
   const bool mine = current < 0 || current == st.seq;
   const F32 scale = smPreview ? 0.0f : a.speed * st.dir;

   if (active != st.clip || ended != st.ended)
   {
      if (active < 0)
      {
         // Before its first clip: the sequence comes off.
         if (st.clip >= 0 && current >= 0 && current == st.seq)
            animClear(target, st.slot);
      }
      else if (ended)
      {
         // After a clip: its last frame stays.
         const S32 now = animSeq(target, a.slot);
         if (now < 0 || now == info.index || now == st.seq)
         {
            if (now != info.index)
               animPlay(target, a.slot, info.index, pos, 0.0f, 0.0f);
            animKeep(target, a.slot, 0.0f, true, pos);
         }
      }
      else
      {
         // A clip starts: blend from what plays, unless the editor poses it.
         const S32 now = animSeq(target, a.slot);
         const F32 blend = (smPreview || now < 0 || now == info.index) ? 0.0f : a.blend;
         animPlay(target, a.slot, info.index, pos, scale, blend);
      }
      st.clip = active;
      st.ended = ended;
      st.seq = active >= 0 ? info.index : -1;
      st.slot = active >= 0 ? a.slot : st.slot;
      return;
   }

   if (active < 0 || ended || !mine)
      return;
   // Within a clip: keep the thread in step with the timeline.
   F32 off = mFabs(animPos(target, a.slot) - pos);
   if (a.loop)
      off = getMin(off, 1.0f - off);
   animKeep(target, a.slot, scale, smPreview || off * info.duration > 0.1f, pos);
}

TimelineTrack::Walk* TimelineTrack::walkFor(S32 index, SceneObject* object, TargetState& state)
{
   if (index < 0 || index >= mClips.size())
      return NULL;
   while (mWalks.size() < mClips.size())
   {
      mWalks.increment();
      mWalks.last().ok = false;
   }

   // Where it starts: where the clip before left it, or where the object was.
   Point3F start;
   state.origin.getColumn(3, &start);
   F32 startYaw = yawOfMatrix(state.origin);
   bool chained = false;
   for (S32 i = index - 1; i >= 0; i--)
      if (dStricmp(mClips[i].what, "path") == 0)
      {
         Walk* prev = walkFor(i, object, state);
         if (prev && prev->ok)
         {
            start = prev->endPos;
            startYaw = prev->endYaw;
            chained = true;
         }
         break;
      }

   const Clip& clip = mClips[index];
   PathArgs a;
   parsePath(clip.args, a);
   SimPath::Path* path = dynamic_cast<SimPath::Path*>(findTarget(a.path));
   Walk& w = mWalks[index];
   if (!path)
   {
      warnOnce(String::ToString("path-%d-%s", getId(), a.path.c_str()),
               String::ToString("%s: no Path \"%s\" for a path clip", getIdString(), a.path.c_str()));
      w.ok = false;
      w.key = String();
      return NULL;
   }
   Vector<Marker*> markers;
   pathMarkers(path, markers);

   // What the walk is built from; rebuilt when any of it changes.
   // Where the object starts matters only when it walks from there, or
   // carries on from the clip before.
   String key = String::ToString("%d|%s|%d|%d|", path->getId(), clip.args.c_str(), clip.length, path->isLooping() ? 1 : 0);
   if (a.fromHere || chained)
      key += String::ToString("%g %g %g %g|", start.x, start.y, start.z, startYaw);
   for (S32 i = 0; i < markers.size(); i++)
   {
      const Point3F p = markers[i]->getPosition();
      key += String::ToString("%g %g %g %d %d,", p.x, p.y, p.z, markers[i]->mMSToNext, markers[i]->mSmoothingType);
   }
   if (w.ok && w.key == key)
      return &w;
   w.key = key;
   w.ok = false;
   w.points.clear();
   w.dist.clear();
   w.times.clear();
   w.yaw.clear();
   if (markers.empty() || (markers.size() < 2 && !a.fromHere))
   {
      warnOnce(String::ToString("path-short-%d-%s", getId(), a.path.c_str()),
               String::ToString("%s: Path \"%s\" needs two markers or more", getIdString(), a.path.c_str()));
      return NULL;
   }

   const S32 n = markers.size();
   const bool looping = path->isLooping() && n > 2;
   const S32 segments = looping ? n : n - 1;
   const S32 steps = 16;
   Vector<Point3F> p;
   p.setSize(n);
   for (S32 i = 0; i < n; i++)
      p[i] = markers[i]->getPosition();

   // The curve, sampled, with each sample's time: within a stretch between
   // two markers the speed is even.
   auto addStretch = [&](const Vector<Point3F>& pts, F32 ms)
   {
      F32 len = 0.0f;
      Point3F last = w.points.empty() ? pts[0] : w.points.last();
      for (S32 i = 0; i < pts.size(); i++)
      {
         len += (pts[i] - last).len();
         last = pts[i];
      }
      F32 t = w.times.empty() ? 0.0f : w.times.last();
      last = w.points.empty() ? pts[0] : w.points.last();
      for (S32 i = 0; i < pts.size(); i++)
      {
         const F32 d = (pts[i] - last).len();
         t += len > 0.0f ? ms * d / len : ms / pts.size();
         if (w.points.empty())
            t = 0.0f;
         w.points.push_back(pts[i]);
         w.times.push_back(t);
         last = pts[i];
      }
   };

   // Each stretch's points, dropped onto the ground if asked.
   auto stretchPoints = [&](S32 seg, Vector<Point3F>& out)
   {
      out.clear();
      const S32 i0 = seg, i1 = (seg + 1) % n;
      const bool spline = markers[i0]->mSmoothingType == Marker::SmoothingTypeSpline;
      const Point3F& b = p[i0];
      const Point3F& c = p[i1];
      const Point3F& a0 = looping ? p[(i0 + n - 1) % n] : p[getMax(i0 - 1, 0)];
      const Point3F& d0 = looping ? p[(i1 + 1) % n] : p[getMin(i1 + 1, n - 1)];
      for (S32 s = 1; s <= steps; s++)
      {
         const F32 t = F32(s) / steps;
         Point3F q;
         if (spline)
            q.set(catmullRom(a0.x, b.x, c.x, d0.x, t), catmullRom(a0.y, b.y, c.y, d0.y, t), catmullRom(a0.z, b.z, c.z, d0.z, t));
         else
            q = b + (c - b) * t;
         out.push_back(a.ground ? dropToGround(q, object) : q);
      }
   };

   auto stretchLength = [&](const Vector<Point3F>& pts, const Point3F& from)
   {
      F32 len = 0.0f;
      Point3F last = from;
      for (S32 i = 0; i < pts.size(); i++)
      {
         len += (pts[i] - last).len();
         last = pts[i];
      }
      return len;
   };

   Vector<Point3F> pts;
   const Point3F first = a.ground ? dropToGround(p[0], object) : p[0];
   if (a.fromHere)
   {
      // From where the object is to the first marker, straight.
      const Point3F here = start;
      Vector<Point3F> one;
      one.push_back(here);
      addStretch(one, 0.0f);
      stretchPoints(0, pts);
      F32 legSpeed = a.speed;
      if (legSpeed <= 0.0f && segments > 0)
         legSpeed = stretchLength(pts, first) / (getMax((F32)markers[0]->mMSToNext, 1.0f) / 1000.0f);
      if (legSpeed <= 0.0f)
         legSpeed = 1.0f;
      const F32 legLen = (first - here).len();
      Vector<Point3F> leg;
      const S32 legSteps = getMax(2, (S32)mCeil(legLen / 2.0f));
      for (S32 s = 1; s <= legSteps; s++)
      {
         const Point3F q = here + (first - here) * (F32(s) / legSteps);
         leg.push_back(a.ground ? dropToGround(q, object) : q);
      }
      addStretch(leg, legLen / legSpeed * 1000.0f);
   }
   else
   {
      Vector<Point3F> one;
      one.push_back(first);
      addStretch(one, 0.0f);
   }
   for (S32 seg = 0; seg < segments; seg++)
   {
      stretchPoints(seg, pts);
      const F32 len = stretchLength(pts, w.points.last());
      const F32 ms = a.speed > 0.0f ? len / a.speed * 1000.0f : getMax((F32)markers[seg]->mMSToNext, 1.0f);
      addStretch(pts, ms);
   }

   // A length without a speed fits the walk to it.
   if (a.speed <= 0.0f && clip.length > 0 && w.times.last() > 0.0f)
   {
      const F32 scale = clip.length / w.times.last();
      for (S32 i = 0; i < w.times.size(); i++)
         w.times[i] *= scale;
   }
   w.dist.setSize(w.points.size());
   w.dist[0] = 0.0f;
   for (S32 i = 1; i < w.points.size(); i++)
      w.dist[i] = w.dist[i - 1] + (w.points[i] - w.points[i - 1]).len();
   w.duration = w.times.last();
   w.endPos = w.points.last();

   // The heading every 32 ms, turning toward the way ahead no faster than
   // turn degrees a second.
   auto aheadAt = [&](F32 ms, F32 fallback)
   {
      S32 j = 0;
      while (j + 2 < w.times.size() && w.times[j + 1] <= ms)
         j++;
      for (S32 k = j; k + 1 < w.points.size(); k++)
      {
         const Point3F d = w.points[k + 1] - w.points[k];
         if (Point2F(d.x, d.y).lenSquared() > 1e-8f)
            return yawOf(d, fallback);
      }
      return fallback;
   };
   F32 yaw = (a.fromHere || chained) ? startYaw : aheadAt(0.0f, startYaw);
   const F32 maxStep = a.turn > 0.0f ? mDegToRad(a.turn) * TickMs / 1000.0f : 1000.0f;
   const S32 count = (S32)mCeil(w.duration / TickMs) + 1;
   w.yaw.setSize(count + 1);
   w.yaw[0] = yaw;
   for (S32 s = 1; s <= count; s++)
   {
      const F32 want = aheadAt(getMin(s * (F32)TickMs, w.duration), yaw);
      yaw = wrapAngle(yaw + mClampF(wrapAngle(want - yaw), -maxStep, maxStep));
      w.yaw[s] = yaw;
   }
   const F32 endAt = w.duration / TickMs;
   const S32 e0 = getMin((S32)mFloor(endAt), count);
   const S32 e1 = getMin(e0 + 1, count);
   w.endYaw = wrapAngle(w.yaw[e0] + wrapAngle(w.yaw[e1] - w.yaw[e0]) * (endAt - e0));
   w.ok = true;
   return &w;
}

void TimelineTrack::applyPath(S32 time, SimObject* target)
{
   SceneObject* object = dynamic_cast<SceneObject*>(target);
   if (!object)
      return;
   TargetState& st = stateFor(target);
   if (time != st.lastTime)
      st.dir = time > st.lastTime ? 1 : -1;
   st.lastTime = time;

   S32 active = -1;
   for (S32 i = 0; i < mClips.size(); i++)
      if (mClips[i].time <= time && dStricmp(mClips[i].what, "path") == 0)
         active = i;
   if (active < 0)
   {
      // Before its first clip the object is where it was.
      if (st.clip >= 0)
      {
         if (st.hasOrigin)
            object->setTransform(st.origin);
         if (st.seq >= 0 && animSeq(target, st.slot) == st.seq)
            animClear(target, st.slot);
      }
      st.clip = -1;
      st.ended = false;
      st.hasOrigin = false;
      st.seq = -1;
      return;
   }
   if (!st.hasOrigin)
   {
      st.origin = object->getTransform();
      st.hasOrigin = true;
   }
   Walk* walk = walkFor(active, object, st);
   if (!walk || !walk->ok)
      return;
   const Clip& clip = mClips[active];
   PathArgs a;
   parsePath(clip.args, a);

   const F32 local = mClampF(F32(time - clip.time), 0.0f, walk->duration);
   const bool ended = time - clip.time >= walk->duration;
   const bool changed = active != st.clip || ended != st.ended;
   st.clip = active;
   st.ended = ended;

   // Where on the walk, and how fast.
   S32 j = 0;
   while (j + 2 < walk->times.size() && walk->times[j + 1] <= local)
      j++;
   const S32 j1 = getMin(j + 1, walk->points.size() - 1);
   const F32 span = walk->times[j1] - walk->times[j];
   const F32 f = span > 0.0f ? mClampF((local - walk->times[j]) / span, 0.0f, 1.0f) : 1.0f;
   const Point3F pos = walk->points[j] + (walk->points[j1] - walk->points[j]) * f;
   const F32 distance = walk->dist[j] + (walk->dist[j1] - walk->dist[j]) * f;
   const F32 speed = span > 0.0f ? (walk->dist[j1] - walk->dist[j]) / (span / 1000.0f) : 0.0f;

   // The heading, eased; the pitch along the slope unless upright; a bank
   // into turns for flyers.
   const F32 at = local / TickMs;
   const S32 s0 = getMin((S32)mFloor(at), walk->yaw.size() - 1);
   const S32 s1 = getMin(s0 + 1, walk->yaw.size() - 1);
   const F32 turnRate = wrapAngle(walk->yaw[s1] - walk->yaw[s0]) / (TickMs / 1000.0f);
   const F32 yaw = ended ? walk->endYaw : wrapAngle(walk->yaw[s0] + wrapAngle(walk->yaw[s1] - walk->yaw[s0]) * (at - s0));
   F32 pitch = 0.0f;
   if (!a.upright)
   {
      const Point3F d = walk->points[j1] - walk->points[j];
      const F32 h = Point2F(d.x, d.y).len();
      if (h > 1e-4f)
         pitch = mAtan2(d.z, h);
   }
   const F32 roll = a.bank && !ended ? mClampF(turnRate * 0.25f, -M_PI_F / 4.0f, M_PI_F / 4.0f) : 0.0f;
   if (!ended || changed || smPreview)
      object->setTransform(facing(ended ? walk->endPos : pos, yaw, ended ? 0.0f : (a.upright ? 0.0f : pitch), roll));

   // Feet in step: the walk (or run) sequence at speed / ground speed.
   const TSShape* shape = animShape(target);
   if (!shape)
      return;
   const bool running = a.run.isNotEmpty() && a.runAbove > 0.0f && speed > a.runAbove;
   SeqInfo info;
   const String& seqName = running ? a.run : a.walk;
   if (!seqInfo(shape, seqName, info))
   {
      warnOnce(String::ToString("path-seq-%d-%s", getId(), seqName.c_str()),
               String::ToString("%s: the shape of %s has no sequence \"%s\" to walk with", getIdString(),
                                target->getIdString(), seqName.c_str()));
      return;
   }
   F32 cycle = running ? (a.runGroundSpeed > 0.0f ? a.runGroundSpeed : info.cycleDistance) :
                         (a.groundSpeed > 0.0f ? a.groundSpeed : info.cycleDistance);
   if (cycle <= 0.0f && running && a.groundSpeed > 0.0f)
      cycle = a.groundSpeed;
   if (cycle <= 0.0f)
      warnOnce(String::ToString("path-ground-%d-%s", getId(), seqName.c_str()),
               String::ToString("%s: \"%s\" has no ground transform and the clip gives no groundSpeed=; it plays at "
                                "its own speed", getIdString(), seqName.c_str()));
   const F32 rate = cycle > 0.0f ? speed * info.duration / cycle : 1.0f;
   F32 phase = cycle > 0.0f ? distance / cycle : local / 1000.0f / info.duration;
   phase -= mFloor(phase);

   const S32 current = animSeq(target, a.slot);
   if (ended)
   {
      // It stands where it stopped.
      if (changed && current >= 0 && current == st.seq)
         animKeep(target, a.slot, 0.0f, true, phase);
      return;
   }
   const F32 scale = smPreview ? 0.0f : rate * st.dir;
   if (current != info.index)
   {
      // Blend from what it played (an animation clip's last pose, or walk
      // to run), unless the editor poses it.
      animPlay(target, a.slot, info.index, phase, scale, (smPreview || current < 0) ? 0.0f : a.blend);
   }
   else
   {
      F32 off = mFabs(animPos(target, a.slot) - phase);
      off = getMin(off, 1.0f - off);
      animKeep(target, a.slot, scale, smPreview || changed || off * info.duration > 0.1f, phase);
   }
   st.seq = info.index;
   st.slot = a.slot;
}

void TimelineTrack::evaluateScene(S32 time, F32* out, U32& mask) const
{
   mask = 0;
   for (S32 c = 0; c < SceneCount; c++)
   {
      const U32 bit = 1 << c;
      const Key* before = NULL;
      const Key* after = NULL;
      for (S32 i = 0; i < mKeys.size(); i++)
      {
         if (!(mKeys[i].mask & bit) || mKeys[i].value.size() <= c)
            continue;
         if (mKeys[i].time <= time)
            before = &mKeys[i];
         else if (!after)
            after = &mKeys[i];
      }
      if (!before && !after)
         continue;
      mask |= bit;
      if (!before)
         out[c] = after->value[c];
      else if (!after)
         out[c] = before->value[c];
      else
      {
         const S32 span = after->time - before->time;
         const F32 t = ease(before->ease, span > 0 ? F32(time - before->time) / F32(span) : 1.0f);
         out[c] = before->value[c] + (after->value[c] - before->value[c]) * t;
      }
   }
}

void TimelineTrack::applyScene(S32 time, SimObject* target)
{
   F32 v[SceneCount];
   U32 mask;
   evaluateScene(time, v, mask);
   if (!mask)
      return;
   // Each value goes to the first object of its kind in the level (or the
   // track's target, if it is that kind); only changes are sent.
   SimObject* touched[SceneCount];
   S32 touchedCount = 0;
   for (S32 c = 0; c < SceneCount; c++)
   {
      if (!(mask & (1 << c)))
         continue;
      const char* className;
      const char* field;
      sceneTarget(c, className, field);
      SimObject* obj = (target && isOfClass(target, className)) ? target : findLevelObject(className);
      if (!obj)
      {
         warnOnce(String::ToString("scene-%d-%s", getId(), className),
                  String::ToString("%s: a Scene key sets %s, but the level has no %s", getIdString(), sSceneNames[c],
                                   className));
         continue;
      }
      StringTableEntry slot = StringTable->insert(field);
      String text;
      if (c >= SceneFogR && c <= SceneFogB)
      {
         if (c != SceneFogR && (mask & (1 << SceneFogR)))
            continue;
         // The colour as one field: values the keys don't set are kept.
         Vector<String> old;
         splitWords(obj->getDataField(slot, NULL), old);
         F32 rgb[3];
         for (S32 k = 0; k < 3; k++)
            rgb[k] = (mask & (1 << (SceneFogR + k))) ? v[SceneFogR + k] : (old.size() > k ? (F32)dAtof(old[k]) : 0.0f);
         const F32 alpha = old.size() > 3 ? dAtof(old[3]) : 1.0f;
         bool same = old.size() >= 3;
         for (S32 k = 0; k < 3 && same; k++)
            same = mFabs(dAtof(old[k]) - rgb[k]) < 1e-5f;
         if (same)
            continue;
         text = String::ToString("%g %g %g %g", rgb[0], rgb[1], rgb[2], alpha);
      }
      else
      {
         const F32 old = dAtof(obj->getDataField(slot, NULL));
         if (mFabs(old - v[c]) < 1e-6f)
            continue;
         text = String::ToString("%g", v[c]);
      }
      obj->setDataField(slot, NULL, text.c_str());
      bool have = false;
      for (S32 k = 0; k < touchedCount; k++)
         have = have || touched[k] == obj;
      if (!have)
         touched[touchedCount++] = obj;
   }
   for (S32 k = 0; k < touchedCount; k++)
      if (!isOfClass(touched[k], "TimeOfDay"))
         touched[k]->inspectPostApply();
}

void TimelineTrack::sceneFields(Vector<SimObject*>& objects, Vector<StringTableEntry>& fields)
{
   if (mDirty)
      parse();
   U32 mask = 0;
   for (S32 i = 0; i < mKeys.size(); i++)
      mask |= mKeys[i].mask;
   SimObject* target = getTarget();
   for (S32 c = 0; c < SceneCount; c++)
   {
      if (!(mask & (1 << c)))
         continue;
      const char* className;
      const char* field;
      sceneTarget(c, className, field);
      SimObject* obj = (target && isOfClass(target, className)) ? target : findLevelObject(className);
      if (!obj)
         continue;
      StringTableEntry slot = StringTable->insert(field);
      bool have = false;
      for (S32 k = 0; k < objects.size(); k++)
         have = have || (objects[k] == obj && fields[k] == slot);
      if (!have)
      {
         objects.push_back(obj);
         fields.push_back(slot);
      }
   }
}

//-----------------------------------------------------------------------------
// Script clips
//-----------------------------------------------------------------------------

bool TimelineTrack::canCall(const char* text)
{
   String name(text ? text : "");
   if (dStrnicmp(name, "TimelineScript::", 16) == 0)
      name = name.substr(16);
   if (!isIdentifier(name))
      return false;
   SimObject* handlers = Sim::findObject("TimelineScript");
   if (isScriptMethod(handlers, name))
      return true;
   return levelScriptDefines(name);
}

String TimelineTrack::callableFunctions()
{
   String out;
   VectorPtr<Namespace::Entry*> entries;
   SimObject* handlers = Sim::findObject("TimelineScript");
   if (handlers && handlers->getNamespace())
   {
      handlers->getNamespace()->getEntryList(&entries);
      for (S32 i = 0; i < entries.size(); i++)
      {
         Namespace::Entry* e = entries[i];
         if (e->mModule && e->mNamespace && e->mNamespace->mName && dStricmp(e->mNamespace->mName, "TimelineScript") == 0)
            out += String(out.isEmpty() ? "" : " ") + e->mFunctionName;
      }
   }
   const char* script = Con::getVariable("$Timeline::levelScript");
   if (script && *script)
   {
      entries.clear();
      Namespace::global()->getEntryList(&entries);
      for (S32 i = 0; i < entries.size(); i++)
      {
         Namespace::Entry* e = entries[i];
         if (e->mModule && e->mType == Namespace::Entry::ConsoleFunctionType && samePath(e->mModule->getPath(), script))
            out += String(out.isEmpty() ? "" : " ") + e->mFunctionName;
      }
   }
   return out;
}

void TimelineTrack::callScript(TimelineRunner* runner, const Clip& clip, SimObject* target)
{
   Timeline* timeline = runner->mTimeline;
   Vector<String> words;
   splitWords(clip.args.c_str(), words);
   String name = words.empty() ? String() : words[0];
   String args;
   for (S32 i = 1; i < words.size(); i++)
      args += (i > 1 ? " " : "") + words[i];
   if (dStrnicmp(name, "TimelineScript::", 16) == 0)
      name = name.substr(16);

   // A function by name, never text to evaluate: a TimelineScript method,
   // or one the level's script defines.
   SimObject* handlers = Sim::findObject("TimelineScript");
   if (isIdentifier(name) && isScriptMethod(handlers, name))
      Con::executef(handlers, name.c_str(), timeline->getIdString(), target ? target->getIdString() : "", args.c_str());
   else if (levelScriptDefines(name))
      Con::executef(name.c_str(), timeline->getIdString(), target ? target->getIdString() : "", args.c_str());
   else
      warnOnce(String::ToString("call-%s", name.c_str()),
               String::ToString("%s: a Script clip can't call \"%s\": it is neither a TimelineScript method nor a "
                                "function of the level's script", getIdString(), name.c_str()));
}


void TimelineTrack::apply(S32 time, SimObject* target)
{
   if (mDirty)
      parse();
   if (mMute)
      return;
   switch (mKindId)
   {
      case KindAnimation:
         if (target && !mClips.empty())
            applyAnimation(time, target);
         return;
      case KindPath:
         if (target && !mClips.empty())
            applyPath(time, target);
         return;
      case KindScene:
         if (!mKeys.empty())
            applyScene(time, target);
         return;
      default:
         break;
   }
   if (mKeys.empty() || mKindId == KindEvents || mKindId == KindSub || mKindId == KindWait || mKindId == KindScript)
      return;

   if (mKindId == KindCamera)
   {
      // The values are kept for the cutscene's cameras; a named camera is
      // driven as well.
      evaluate(time, mCameraValue);
      if (target)
         applyCamera(target, mCameraValue);
      return;
   }
   if (!target)
      return;

   Vector<F32> v;
   evaluate(time, v);
   switch (mKindId)
   {
      case KindObject: applyObject(target, v); break;
      case KindLight: applyLight(target, v); break;
      case KindField: applyField(target, v); break;
      default: break;
   }
}

void TimelineTrack::fire(TimelineRunner* runner, S32 from, S32 to)
{
   if (mDirty)
      parse();
   if (mMute || mClips.empty() || from == to)
      return;

   // A clip fires when its time is crossed: (from, to] going forwards,
   // [to, from) going backwards, in the order they're crossed.
   if (to > from)
   {
      for (S32 i = 0; i < mClips.size(); i++)
         if (mClips[i].time > from && mClips[i].time <= to)
            fireClip(runner, mClips[i], true);
   }
   else
   {
      for (S32 i = mClips.size() - 1; i >= 0; i--)
         if (mClips[i].time >= to && mClips[i].time < from)
            fireClip(runner, mClips[i], false);
   }
}

void TimelineTrack::fireClip(TimelineRunner* runner, const Clip& clip, bool forward)
{
   Timeline* timeline = runner->mTimeline;
   if (!timeline)
      return;
   SimObject* target = runner->targetFor(this);
   const char* what = clip.what.c_str();

   if (mKindId == KindSub)
   {
      if (dStricmp(what, "sub") == 0)
         runner->startSub(this, clip, forward);
      else
         Con::warnf("%s: a Sub track's clips are \"time length sub <timeline> ...\", not \"%s\"", getIdString(), what);
      return;
   }
   if (mKindId == KindWait)
   {
      // Played backwards, or skipped, a wait doesn't hold.
      if (dStricmp(what, "wait") != 0)
         Con::warnf("%s: a Wait track's clips are \"time 0 wait <condition> ...\", not \"%s\"", getIdString(), what);
      else if (forward && !runner->mSkipping && !runner->waitMet(clip))
      {
         TimelineRunner::Wait wait;
         wait.track = this;
         wait.clip = clip;
         runner->mWaits.push_back(wait);
      }
      return;
   }

   // Animation and Path clips are set by apply, as keys are.
   if (mKindId == KindAnimation || mKindId == KindPath || mKindId == KindScene)
      return;
   if (mKindId == KindScript)
   {
      // Played backwards, a call doesn't happen.
      if (dStricmp(what, "call") != 0)
         Con::warnf("%s: a Script track's clips are \"time 0 call <function> [arguments]\", not \"%s\"", getIdString(), what);
      else if (forward)
         callScript(runner, clip, target);
      return;
   }

   if (dStricmp(what, "event") == 0)
   {
      timeline->onEvent_callback(clip.args.c_str(), this);
      return;
   }

   if (dStricmp(what, "hide") == 0 || dStricmp(what, "show") == 0)
   {
      // Played backwards, a hide shows and a show hides.
      bool hide = dStricmp(what, "hide") == 0;
      if (!forward)
         hide = !hide;
      SceneObject* object = dynamic_cast<SceneObject*>(target);
      if (object)
         object->setHidden(hide);
      return;
   }

   if (dStricmp(what, "teleport") == 0)
   {
      if (!forward)
         return;
      SceneObject* object = dynamic_cast<SceneObject*>(target);
      SceneObject* to = dynamic_cast<SceneObject*>(runner->findMapped(clip.args));
      if (object && to)
         object->setTransform(to->getTransform());
      else
         Con::warnf("%s: teleport needs a target and a place, \"%s\"", getIdString(), clip.args.c_str());
      return;
   }

   // Anything else is a method of the TimelineEvents script object (message,
   // sound, damage, endLevel, spawn ... and any the level's script adds). A
   // clip names a function; it never holds script to run.
   SimObject* handlers = Sim::findObject("TimelineEvents");
   if (isScriptMethod(handlers, what))
      Con::executef(handlers, what, timeline->getIdString(), target ? target->getIdString() : "",
                    clip.args.c_str(), forward ? "1" : "0", String::ToString(clip.length).c_str());
   else
      Con::warnf("%s: no event \"%s\" (TimelineEvents::%s)", getIdString(), what, what);
}

//-----------------------------------------------------------------------------
// Timeline
//-----------------------------------------------------------------------------

/// One client watching a cutscene: what it had before, to hand back, and the
/// cameras it has meanwhile.
struct Timeline::Viewer
{
   SimObjectPtr<GameConnection> client;
   SimObjectPtr<GameBase> control;     ///< its control object before
   SimObjectPtr<GameBase> camera;      ///< its camera object before (often none)
   bool firstPerson;
   F32 fov;
   SimObjectPtr<Camera> view;          ///< the camera it looks through
   bool ownsView;                      ///< made by the timeline, deleted at the end
   SimObjectPtr<Camera> sink;          ///< its control object while input is locked
};

namespace
{
   /// Timelines whose cutscene is running, for skips.
   Vector<SimObjectPtr<Timeline> > sCutscenes;

   CameraData* cutsceneCameraData()
   {
      CameraData* data = NULL;
      if (Sim::findObject("Observer", data))
         return data;
      SimGroup* blocks = Sim::getDataBlockGroup();
      for (SimSetIterator it(blocks); *it; ++it)
      {
         data = dynamic_cast<CameraData*>(*it);
         if (data)
            return data;
      }
      return NULL;
   }

   void setCameraStationary(Camera* camera)
   {
      camera->setDataField(StringTable->insert("controlMode"), NULL, "Stationary");
   }

   /// A stationary camera for a cutscene, kept out of the level file.
   Camera* makeCutsceneCamera(const char* what)
   {
      CameraData* data = cutsceneCameraData();
      if (!data)
      {
         Con::warnf("Timeline: no CameraData datablock (such as Observer) for the %s camera", what);
         return NULL;
      }
      Camera* camera = new Camera();
      camera->setDataBlock(data);
      setCameraStationary(camera);
      if (!camera->registerObject())
      {
         delete camera;
         return NULL;
      }
      camera->setCanSave(false);
      SimGroup* cleanup = NULL;
      if (Sim::findObject("MissionCleanup", cleanup))
         cleanup->addObject(camera);
      return camera;
   }

   void cameraMatrix(const Vector<F32>& v, MatrixF& mat)
   {
      mat.identity();
      if (v.size() >= 7)
      {
         Point3F axis(v[3], v[4], v[5]);
         if (axis.lenSquared() > 1e-8f)
         {
            axis.normalize();
            AngAxisF(axis, v[6]).setMatrix(&mat);
         }
      }
      if (v.size() >= 3)
         mat.setPosition(Point3F(v[0], v[1], v[2]));
   }

   void tellClient(GameConnection* client, bool on, bool letterbox, bool skippable)
   {
      if (Con::isFunction("timelineCutsceneClient"))
         Con::executef("timelineCutsceneClient", client->getIdString(), on ? "1" : "0", letterbox ? "1" : "0",
                       skippable ? "1" : "0");
   }
}

Timeline::Timeline()
   : mLength(0),
     mLoop(false),
     mLoopCount(-1),
     mAutoPlay(false),
     mRunner(NULL),
     mExtraRunners(0),
     mAutoStarted(false),
     mCutscene(true),
     mLetterbox(true),
     mLockInput(true),
     mSkippable(true),
     mAudience(StringTable->insert("all")),
     mCutsceneOn(false),
     mCutsceneRunner(0)
{
}

void Timeline::initPersistFields()
{
   docsURL;
   addField("length", TypeS32, Offset(mLength, Timeline),
      "The length in ms; 0 means up to the last key or clip.");
   addField("loop", TypeBool, Offset(mLoop, Timeline), "Start again at the end.");
   addField("loopCount", TypeS32, Offset(mLoopCount, Timeline),
      "How many times it loops; -1 for ever.");
   addField("autoPlay", TypeBool, Offset(mAutoPlay, Timeline),
      "Play when the level has loaded (unless $Timeline::noAutoPlay is set, as the editor does).");
   addGroup("Cutscene");
   addField("cutscene", TypeBool, Offset(mCutscene, Timeline),
      "A Camera track takes the audience's camera while the timeline plays, and gives it back at the end.");
   addField("letterbox", TypeBool, Offset(mLetterbox, Timeline), "Black bars at the top and bottom of the screen.");
   addField("lockInput", TypeBool, Offset(mLockInput, Timeline),
      "The audience's moves don't reach their player while the cutscene runs.");
   addField("skippable", TypeBool, Offset(mSkippable, Timeline),
      "The audience can skip it (Enter): it jumps to the end, firing every clip not yet fired.");
   addField("audience", TypeCaseString, Offset(mAudience, Timeline),
      "Who sees the cutscene: \"all\" clients, or \"trigger\", only the client whose object entered the trigger "
      "that started it (or the one given to playFor).");
   endGroup("Cutscene");
   Parent::initPersistFields();
}

bool Timeline::onAdd()
{
   if (!Parent::onAdd())
      return false;
   mRunner = new TimelineRunner(this, true);
   // Ticks only to start an autoPlay; play() turns ticking on.
   setProcessTicks(mAutoPlay);
   return true;
}

void Timeline::onRemove()
{
   Busy busy;
   // Its runners stop; what they started inline stops with them. A parent
   // holding on one of them goes on.
   const Vector<TimelineRunner*>& runners = TimelineRunner::all();
   Vector<U32> ids;
   for (S32 i = 0; i < runners.size(); i++)
      if (runners[i]->mTimeline.getObject() == this && !runners[i]->mDone)
         ids.push_back(runners[i]->mId);
   for (S32 i = 0; i < ids.size(); i++)
   {
      TimelineRunner* runner = TimelineRunner::find(ids[i]);
      if (runner && runner->mPlaying)
         runner->stop();
   }
   endCutscene();
   if (mRunner)
   {
      // Deleted once nothing runs through it.
      mRunner->markDone();
      mRunner->mPrimary = false;
      mRunner = NULL;
   }
   for (S32 i = 0; i < runners.size(); i++)
      if (runners[i]->mTimeline.getObject() == this)
         runners[i]->markDone();
   setProcessTicks(false);
   Parent::onRemove();
}

S32 Timeline::getLength()
{
   if (mLength > 0)
      return mLength;
   S32 end = 0;
   for (SimSetIterator it(this); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track)
         end = getMax(end, track->getEnd());
   }
   return end;
}

S32 Timeline::getTime() const
{
   return mRunner ? mRunner->mTime : 0;
}

S32 Timeline::getDirection() const
{
   return mRunner ? mRunner->mDirection : 1;
}

bool Timeline::isPlaying() const
{
   return mRunner && mRunner->mPlaying && !mRunner->mPaused;
}

void Timeline::updateTicking()
{
   if (!isProperlyAdded() || isRemoved())
      return;
   bool tick = (mAutoPlay && !mAutoStarted) || (mRunner && mRunner->mPlaying && mRunner->isRoot());
   if (mExtraRunners <= 0 || tick)
   {
      setProcessTicks(tick);
      return;
   }
   const Vector<TimelineRunner*>& runners = TimelineRunner::all();
   for (S32 i = 0; i < runners.size() && !tick; i++)
   {
      TimelineRunner* runner = runners[i];
      if (runner->mTimeline.getObject() == this && runner->mPlaying && !runner->mDone && runner->isRoot())
         tick = true;
   }
   setProcessTicks(tick);
}

void Timeline::play(S32 from)
{
   Busy busy;
   if (!mRunner)
      return;
   // Played from script or a trigger, the primary runner is on its own.
   if (!mRunner->mPlaying)
      mRunner->reset();
   mRunner->play(from);
}

void Timeline::playBackward()
{
   if (!mRunner)
      return;
   mRunner->setDirection(-1);
   if (!mRunner->mPlaying && mRunner->mTime <= 0)
      return;
   play();
}

void Timeline::stop()
{
   Busy busy;
   // Every runner of this timeline stops, and what each started inline.
   const Vector<TimelineRunner*>& runners = TimelineRunner::all();
   Vector<U32> ids;
   for (S32 i = 0; i < runners.size(); i++)
      if (runners[i]->mTimeline.getObject() == this && runners[i]->mPlaying && !runners[i]->mDone)
         ids.push_back(runners[i]->mId);
   for (S32 i = 0; i < ids.size(); i++)
   {
      TimelineRunner* runner = TimelineRunner::find(ids[i]);
      if (runner)
         runner->stop();
   }
   if (mRunner)
      mRunner->mPaused = false;
   endCutscene();
   updateTicking();
}

void Timeline::playFor(GameConnection* client, S32 from)
{
   if (!mRunner || !mRunner->mPlaying)
      mStarter = client;
   play(from);
}

void Timeline::skip()
{
   Busy busy;
   // The cutscene's runner if one runs, else the primary; and if that is
   // held inline by a parent, the outermost parent, so a skip skips the
   // whole nested sequence.
   TimelineRunner* runner = mCutsceneOn ? TimelineRunner::find(mCutsceneRunner) : NULL;
   if (!runner || !runner->mPlaying)
      runner = mRunner;
   if (!runner)
      return;
   for (S32 guard = 0; guard < TimelineRunner::MaxDepth * 2 && runner->mInline; guard++)
   {
      TimelineRunner* parent = TimelineRunner::find(runner->mParent);
      if (!parent || !parent->mPlaying)
         break;
      runner = parent;
   }
   runner->skip();
}

//-----------------------------------------------------------------------------
// Cutscenes
//-----------------------------------------------------------------------------

TimelineTrack* Timeline::cutsceneTrack()
{
   for (SimSetIterator it(this); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track && !track->mMute && track->getKind() == TimelineTrack::KindCamera && !track->getKeys().empty())
         return track;
   }
   return NULL;
}

void Timeline::startCutscene(TimelineRunner* runner)
{
   if (mCutsceneOn || !mCutscene)
      return;
   TimelineTrack* track = cutsceneTrack();
   if (!track)
      return;

   // Who watches: the client that started it, or everyone.
   Vector<GameConnection*> clients;
   GameConnection* starter = dynamic_cast<GameConnection*>(mStarter.getObject());
   if (dStricmp(mAudience, "trigger") == 0 && starter)
      clients.push_back(starter);
   else
   {
      if (dStricmp(mAudience, "trigger") == 0)
         Con::printf("%s: audience \"trigger\" with no client that started it; showing it to every client", getIdString());
      SimGroup* group = Sim::getClientGroup();
      for (U32 i = 0; group && i < group->size(); i++)
      {
         GameConnection* client = dynamic_cast<GameConnection*>((*group)[i]);
         if (client && !client->isAIControlled())
            clients.push_back(client);
      }
   }
   if (clients.empty())
      return;

   mCutsceneOn = true;
   mCutsceneRunner = runner ? runner->mId : 0;
   sCutscenes.push_back(this);

   // A Camera track's own camera is lent to the first viewer.
   Camera* named = dynamic_cast<Camera*>(track->getTarget());
   mNamedCamera = named;
   if (named)
   {
      mNamedCameraMode = named->getDataField(StringTable->insert("controlMode"), NULL);
      setCameraStationary(named);
   }

   for (S32 i = 0; i < clients.size(); i++)
   {
      GameConnection* client = clients[i];
      Viewer* viewer = new Viewer;
      viewer->client = client;
      viewer->control = client->getControlObject();
      viewer->camera = client->getCameraObjectSet();
      viewer->firstPerson = client->getFirstPersonSetting();
      viewer->fov = 90.0f;
      client->getControlCameraFov(&viewer->fov);

      Camera* view = (i == 0 && named && named->getControllingClient() == NULL) ? named : NULL;
      viewer->ownsView = view == NULL;
      if (!view)
         view = makeCutsceneCamera("cutscene");
      viewer->view = view;
      mViewers.push_back(viewer);
      if (!view)
         continue;

      client->objectLocalScopeAlways(view);
      client->setCameraObject(view);
      client->setFirstPerson(false);
      if (mLockInput)
      {
         // Moves go to a camera that ignores them; the player, with no
         // controlling client, gets none.
         Camera* sink = makeCutsceneCamera("input");
         viewer->sink = sink;
         if (sink)
         {
            client->objectLocalScopeAlways(sink);
            client->setControlObject(sink);
         }
      }
      tellClient(client, true, mLetterbox, mSkippable);
   }
}

void Timeline::updateViewers()
{
   TimelineTrack* track = cutsceneTrack();
   if (!track)
      return;
   const Vector<F32>& v = track->getCameraValue();
   if (v.size() < 3)
      return;
   MatrixF mat;
   cameraMatrix(v, mat);
   for (S32 i = 0; i < mViewers.size(); i++)
   {
      Viewer* viewer = mViewers[i];
      if (!viewer->view.isNull() && viewer->view.getObject() != mNamedCamera.getObject())
         static_cast<SceneObject*>(viewer->view.getObject())->setTransform(mat);
      if (!viewer->sink.isNull())
         static_cast<SceneObject*>(viewer->sink.getObject())->setTransform(mat);
      // The field of view: the key's, or what the client had. Whole degrees,
      // as the connection sends them.
      GameConnection* client = viewer->client;
      if (client && !viewer->view.isNull())
         client->setControlCameraFov(mFloor((v.size() >= 8 ? v[7] : viewer->fov) + 0.5f));
   }
}

void Timeline::endCutscene()
{
   if (!mCutsceneOn)
      return;
   mCutsceneOn = false;
   for (S32 i = sCutscenes.size() - 1; i >= 0; i--)
      if (sCutscenes[i].isNull() || sCutscenes[i].getObject() == this)
         sCutscenes.erase(i);

   for (S32 i = 0; i < mViewers.size(); i++)
   {
      Viewer* viewer = mViewers[i];
      GameConnection* client = viewer->client;
      bool keepView = false;
      if (client)
      {
         // Hand back what it had. If its control object has gone meanwhile,
         // it keeps the cutscene camera rather than nothing.
         GameBase* control = viewer->control;
         if (!control && !viewer->view.isNull())
         {
            control = viewer->view;
            keepView = viewer->ownsView;
         }
         client->setControlObject(control);
         client->setCameraObject(viewer->camera);
         client->setFirstPerson(viewer->firstPerson);
         client->setControlCameraFov(viewer->fov);
         if (!viewer->view.isNull() && !keepView)
            client->objectLocalClearAlways(viewer->view);
         if (!viewer->sink.isNull())
            client->objectLocalClearAlways(viewer->sink);
         tellClient(client, false, false, false);
      }
      if (!viewer->sink.isNull())
         viewer->sink->safeDeleteObject();
      if (viewer->ownsView && !keepView && !viewer->view.isNull())
         viewer->view->safeDeleteObject();
      delete viewer;
   }
   mViewers.clear();

   Camera* named = dynamic_cast<Camera*>(mNamedCamera.getObject());
   if (named && mNamedCameraMode.isNotEmpty())
      named->setDataField(StringTable->insert("controlMode"), NULL, mNamedCameraMode.c_str());
   mNamedCamera = NULL;
   mStarter = NULL;
   mCutsceneRunner = 0;
}

bool Timeline::hasViewer(GameConnection* client) const
{
   for (S32 i = 0; i < mViewers.size(); i++)
      if (client && mViewers[i]->client.getObject() == client)
         return true;
   return false;
}

SceneObject* Timeline::getViewCamera(GameConnection* client) const
{
   for (S32 i = 0; i < mViewers.size(); i++)
      if (client && mViewers[i]->client.getObject() == client)
         return mViewers[i]->view;
   return NULL;
}

S32 Timeline::skipFor(GameConnection* client)
{
   Vector<SimObjectPtr<Timeline> > running = sCutscenes;
   S32 skipped = 0;
   for (S32 i = 0; i < running.size(); i++)
   {
      Timeline* timeline = running[i];
      if (timeline && timeline->mCutsceneOn && timeline->mSkippable && timeline->hasViewer(client))
      {
         timeline->skip();
         skipped++;
      }
   }
   return skipped;
}

void Timeline::pause()
{
   if (mRunner && mRunner->mPlaying)
      mRunner->mPaused = true;
}

void Timeline::setTime(S32 time)
{
   Busy busy;
   if (mRunner)
      mRunner->setTime(time);
}

void Timeline::reverse()
{
   if (mRunner)
      mRunner->setDirection(-mRunner->mDirection);
}

void Timeline::step(S32 ms)
{
   Busy busy;
   SimObjectPtr<Timeline> self(this);
   // Most timelines have only their own runner.
   if (mExtraRunners <= 0)
   {
      if (mRunner && mRunner->mPlaying && mRunner->isRoot())
         mRunner->advance(ms);
      if (!self.isNull())
         updateTicking();
      return;
   }
   // Every runner of this timeline that runs on its own; inline children
   // run inside their parents' steps.
   const Vector<TimelineRunner*>& runners = TimelineRunner::all();
   Vector<U32> ids;
   for (S32 i = 0; i < runners.size(); i++)
   {
      TimelineRunner* runner = runners[i];
      if (runner->mTimeline.getObject() == this && runner->mPlaying && !runner->mDone && runner->isRoot())
         ids.push_back(runner->mId);
   }
   for (S32 i = 0; i < ids.size() && !self.isNull(); i++)
   {
      TimelineRunner* runner = TimelineRunner::find(ids[i]);
      if (runner && runner->mPlaying && runner->isRoot())
         runner->advance(ms);
   }
   if (!self.isNull())
      updateTicking();
}

void Timeline::processTick()
{
   Busy busy;
   if (!mAutoStarted && mAutoPlay)
   {
      mAutoStarted = true;
      if (!Con::getBoolVariable("$Timeline::noAutoPlay", false))
      {
         play(0);
         return;
      }
      updateTicking();
      if (!isProcessingTicks())
         return;
   }
   step(TickMs);
}

Timeline* Timeline::find(const char* name)
{
   if (!name || !*name)
      return NULL;
   Timeline* timeline = dynamic_cast<Timeline*>(Sim::findObject(name));
   if (!timeline)
      Con::warnf("No timeline \"%s\"", name);
   return timeline;
}

void Timeline::triggerEntered(StringTableEntry name, bool* playedOnce, bool once, SceneObject* enter)
{
   if (once && playedOnce && *playedOnce)
      return;
   Timeline* timeline = find(name);
   if (!timeline)
      return;
   if (playedOnce)
      *playedOnce = true;
   // Forwards again from wherever it is: a door half closed opens again.
   if (timeline->mRunner)
      timeline->mRunner->setDirection(1);
   GameBase* object = dynamic_cast<GameBase*>(enter);
   timeline->playFor(object ? object->getControllingClient() : NULL);
}

void Timeline::triggerEmptied(StringTableEntry name, bool reverse)
{
   if (!reverse)
      return;
   Timeline* timeline = find(name);
   if (timeline)
      timeline->playBackward();
}

//-----------------------------------------------------------------------------
// Runners
//-----------------------------------------------------------------------------

TimelineRunner::TimelineRunner(Timeline* timeline, bool primary)
   : mId(sNextRunner++),
     mTimeline(timeline),
     mPrimary(primary),
     mTime(0),
     mDirection(1),
     mPlaying(false),
     mPaused(false),
     mLoopsDone(0),
     mLoopSet(false),
     mLoop(false),
     mLoopCount(-1),
     mParent(0),
     mInline(false),
     mDepth(1),
     mFromClip(-1),
     mSkipping(false),
     mDone(false)
{
   sRunners.push_back(this);
   if (!primary && timeline)
      timeline->mExtraRunners++;
}

void TimelineRunner::markDone()
{
   if (mDone)
      return;
   mDone = true;
   mPlaying = false;
   sEnded++;
   Timeline* timeline = mTimeline;
   if (!mPrimary && timeline)
      timeline->mExtraRunners--;
}

TimelineRunner* TimelineRunner::find(U32 id)
{
   if (!id)
      return NULL;
   for (S32 i = 0; i < sRunners.size(); i++)
      if (sRunners[i]->mId == id)
         return sRunners[i]->mDone ? NULL : sRunners[i];
   return NULL;
}

const Vector<TimelineRunner*>& TimelineRunner::all()
{
   return sRunners;
}

void TimelineRunner::sweep()
{
   sEnded = 0;
   for (S32 i = sRunners.size() - 1; i >= 0; i--)
      if (sRunners[i]->mDone)
      {
         delete sRunners[i];
         sRunners.erase(i);
      }
}

S32 TimelineRunner::length()
{
   Timeline* timeline = mTimeline;
   return timeline ? timeline->getLength() : 0;
}

bool TimelineRunner::isRoot() const
{
   return !mInline;
}

void TimelineRunner::reset()
{
   mParent = 0;
   mInline = false;
   mDepth = 1;
   mChain = timelineName(mTimeline);
   mFromTrack = NULL;
   mFromClip = -1;
   mMap.clear();
   mLoopSet = false;
}

void TimelineRunner::play(S32 from)
{
   Timeline* timeline = mTimeline;
   if (!timeline || mDone)
      return;
   const S32 len = length();
   const bool wasStopped = !mPlaying;
   if (from >= 0)
      mTime = mClamp(from, 0, len);
   else if (wasStopped && mDirection > 0 && mTime >= len)
      mTime = 0;
   else if (wasStopped && mDirection < 0 && mTime <= 0)
      mTime = len;

   SimObjectPtr<Timeline> self(timeline);
   if (wasStopped)
   {
      // Animation and Path tracks start afresh on their objects: a path
      // clip that walks from where the object is starts from there now.
      for (SimSetIterator it(timeline); *it; ++it)
      {
         TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
         if (track && (track->mKindId == TimelineTrack::KindAnimation || track->mKindId == TimelineTrack::KindPath))
         {
            SimObject* target = targetFor(track);
            if (target)
               track->resetState(target);
         }
      }
      mLoopsDone = 0;
      mHolds.clear();
      mWaits.clear();
      mPlaying = true;
      mPaused = false;
      timeline->startCutscene(this);
      // Clips at the very start fire as it starts.
      if (mDirection > 0 && mTime == 0)
         fireAll(-1, 0);
      if (self.isNull() || !mPlaying)
         return;
   }
   mPlaying = true;
   mPaused = false;
   applyAll(mTime);
   timeline->updateTicking();
   if (wasStopped)
      timeline->onStart_callback();
}

void TimelineRunner::stop()
{
   mPlaying = false;
   mPaused = false;
   // What it started inline stops with it; what it started alongside goes on.
   Vector<U32> holds = mHolds;
   mHolds.clear();
   mWaits.clear();
   for (S32 i = 0; i < holds.size(); i++)
   {
      TimelineRunner* child = find(holds[i]);
      if (child && child->mPlaying && child->mInline && child->mParent == mId)
         child->stop();
   }
   Timeline* timeline = mTimeline;
   if (timeline)
   {
      if (timeline->mCutsceneOn && timeline->mCutsceneRunner == mId)
         timeline->endCutscene();
      timeline->updateTicking();
   }
   if (!mPrimary)
      markDone();
}

void TimelineRunner::finish()
{
   SimObjectPtr<Timeline> timeline(mTimeline);
   stop();
   if (!timeline.isNull())
      timeline->onEnd_callback();
}

void TimelineRunner::setDirection(S32 direction)
{
   mDirection = direction < 0 ? -1 : 1;
   // A parent turning round turns round the children it holds for.
   for (S32 i = 0; i < mHolds.size(); i++)
   {
      TimelineRunner* child = find(mHolds[i]);
      if (child && child->mParent == mId && child->mInline)
         child->setDirection(mDirection);
   }
   if (mDirection < 0)
      mWaits.clear();
}

void TimelineRunner::setTime(S32 time)
{
   // A seek: values move, clips between don't fire.
   mTime = mClamp(time, 0, length());
   applyAll(mTime);
}

void TimelineRunner::applyAll(S32 time)
{
   Timeline* timeline = mTimeline;
   if (!timeline)
      return;
   for (SimSetIterator it(timeline); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track)
         track->apply(time, targetFor(track));
   }
   if (timeline->mCutsceneOn && timeline->mCutsceneRunner == mId)
      timeline->updateViewers();
}

void TimelineRunner::fireAll(S32 from, S32 to)
{
   Timeline* timeline = mTimeline;
   if (!timeline)
      return;
   // Clips can delete things; walk a copy of the track list.
   Vector<SimObjectPtr<TimelineTrack> > tracks;
   for (SimSetIterator it(timeline); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track)
         tracks.push_back(track);
   }
   SimObjectPtr<Timeline> self(timeline);
   for (S32 i = 0; i < tracks.size() && !self.isNull() && !mDone; i++)
      if (!tracks[i].isNull())
         tracks[i]->fire(this, from, to);
}

void TimelineRunner::fireInOrder(S32 from, S32 to)
{
   Timeline* timeline = mTimeline;
   if (from == to || !timeline)
      return;
   struct Pending
   {
      SimObjectPtr<TimelineTrack> track;
      TimelineTrack::Clip clip;
   };
   Vector<Pending> pending;
   const bool forward = to > from;
   for (SimSetIterator it(timeline); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (!track || track->mMute)
         continue;
      const Vector<TimelineTrack::Clip>& clips = track->getClips();
      for (S32 i = 0; i < clips.size(); i++)
      {
         const S32 t = clips[i].time;
         if (forward ? (t > from && t <= to) : (t >= to && t < from))
         {
            Pending p;
            p.track = track;
            p.clip = clips[i];
            // Keep time order, and track order at equal times; backwards,
            // the latest first.
            S32 at = pending.size();
            while (at > 0 && (forward ? pending[at - 1].clip.time > t : pending[at - 1].clip.time < t))
               at--;
            pending.insert(at, p);
         }
      }
   }
   SimObjectPtr<Timeline> self(timeline);
   for (S32 i = 0; i < pending.size() && !self.isNull() && !mDone; i++)
      if (!pending[i].track.isNull())
         pending[i].track->fireClip(this, pending[i].clip, forward);
}

bool TimelineRunner::nextHold(S32 from, S32 to, S32& at)
{
   Timeline* timeline = mTimeline;
   if (from == to || mSkipping || !timeline)
      return false;
   const bool forward = to > from;
   bool found = false;
   for (SimSetIterator it(timeline); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (!track || track->mMute)
         continue;
      const Vector<TimelineTrack::Clip>& clips = track->getClips();
      const TimelineTrack::Kind kind = track->mKindId;
      if (kind != TimelineTrack::KindSub && !(kind == TimelineTrack::KindWait && forward))
         continue;
      for (S32 i = 0; i < clips.size(); i++)
      {
         if (!clips[i].hold)
            continue;
         const S32 t = clips[i].time;
         const bool in = forward ? (t > from && t <= to) : (t >= to && t < from);
         if (in && (!found || (forward ? t < at : t > at)))
         {
            at = t;
            found = true;
         }
      }
   }
   return found;
}

bool TimelineRunner::releaseHolds(S32& budget)
{
   if (!mHolds.empty())
   {
      // The inline children run with this runner's time; it goes on with
      // what's left when the last of them ends.
      S32 left = budget;
      bool running = false;
      Vector<U32> holds = mHolds;
      for (S32 i = 0; i < holds.size(); i++)
      {
         TimelineRunner* child = find(holds[i]);
         if (!child || !child->mPlaying || child->mParent != mId || !child->mInline)
            continue;
         const S32 rest = child->advance(budget);
         if (child->mPlaying && !child->mDone)
            running = true;
         else
            left = getMin(left, rest);
      }
      for (S32 i = mHolds.size() - 1; i >= 0; i--)
      {
         TimelineRunner* child = find(mHolds[i]);
         if (!child || !child->mPlaying || child->mParent != mId || !child->mInline)
            mHolds.erase(i);
      }
      if (!mPlaying)
         return true;
      if (running)
      {
         budget = 0;
         return false;
      }
      budget = left;
   }
   if (!mWaits.empty())
   {
      if (mDirection < 0 || mSkipping)
         mWaits.clear();
      else
      {
         for (S32 i = mWaits.size() - 1; i >= 0; i--)
            if (mWaits[i].track.isNull() || waitMet(mWaits[i].clip))
               mWaits.erase(i);
         if (!mWaits.empty())
         {
            budget = 0;
            return false;
         }
      }
   }
   return true;
}

S32 TimelineRunner::advance(S32 ms)
{
   if (!mPlaying || mDone)
      return ms;
   if (mPaused)
      return 0;
   Timeline* timeline = mTimeline;
   if (!timeline)
   {
      stop();
      return ms;
   }
   SimObjectPtr<Timeline> self(timeline);
   S32 budget = getMax(ms, 0);

   // Bounded: each pass moves to a hold point, an end or the step's end.
   for (S32 pass = 0; pass < 10000; pass++)
   {
      if (!releaseHolds(budget))
         return 0;
      if (self.isNull() || mDone)
         return 0;
      if (!mPlaying)
         return budget;

      const S32 len = length();
      const S32 edge = mDirection > 0 ? len : 0;
      if (mDirection > 0 ? mTime >= len : mTime <= 0)
      {
         // At the end (or the start, backwards): loop, or end.
         mTime = edge;
         const bool loop = mLoopSet ? mLoop : timeline->mLoop;
         const S32 count = mLoopSet ? mLoopCount : timeline->mLoopCount;
         const bool again = loop && (count < 0 || mLoopsDone < count) && len > 0;
         if (!again)
         {
            finish();
            return budget;
         }
         mLoopsDone++;
         timeline->onLoop_callback(mLoopsDone);
         if (self.isNull() || !mPlaying)
            return 0;
         mTime = mDirection > 0 ? 0 : len;
         // The first clips of the new loop: (-1, 0] forwards.
         if (mDirection > 0)
            fireAll(-1, 0);
         else
            fireAll(len + 1, len);
         if (self.isNull() || !mPlaying)
            return 0;
         applyAll(mTime);
         continue;
      }
      if (budget <= 0)
         return 0;

      S32 to = mTime + mDirection * budget;
      if (mDirection > 0 ? to > len : to < 0)
         to = edge;
      // Stop at an inline sub clip or a wait on the way.
      S32 hold;
      if (nextHold(mTime, to, hold))
         to = hold;
      const S32 from = mTime;
      fireAll(from, to);
      if (self.isNull() || mDone)
         return 0;
      budget -= mAbs(to - from);
      mTime = to;
      applyAll(mTime);
      if (!mPlaying)
         return budget;
      // The step's end, short of the timeline's end and with nothing to
      // hold for: done.
      if (budget <= 0 && to != edge && mHolds.empty() && mWaits.empty())
         return 0;
   }
   return 0;
}

void TimelineRunner::skip()
{
   Timeline* timeline = mTimeline;
   if (!mPlaying || mDone || !timeline)
      return;
   SimObjectPtr<Timeline> self(timeline);
   mSkipping = true;
   mWaits.clear();
   // The inline children it holds for skip to their ends first.
   Vector<U32> holds = mHolds;
   mHolds.clear();
   for (S32 i = 0; i < holds.size(); i++)
   {
      TimelineRunner* child = find(holds[i]);
      if (child && child->mPlaying && child->mInline && child->mParent == mId)
         child->skip();
   }
   if (self.isNull() || !mPlaying || mDone)
   {
      mSkipping = false;
      return;
   }
   // Every clip not yet fired, in order; inline sub clips crossed start
   // their children and skip them too, and waits pass.
   const S32 end = mDirection > 0 ? length() : 0;
   fireInOrder(mTime, end);
   if (self.isNull() || !mPlaying || mDone)
   {
      mSkipping = false;
      return;
   }
   mTime = end;
   applyAll(mTime);
   mSkipping = false;
   finish();
}

SimObject* TimelineRunner::resolve(TimelineTrack* track, const Vector<MapEntry>& map)
{
   SimObject* own = track->getTarget();
   for (S32 i = 0; i < map.size(); i++)
   {
      const MapEntry& e = map[i];
      if (track->mTarget.equal(e.from, String::NoCase) ||
          (own && TimelineTrack::findTarget(e.from) == own))
         return TimelineTrack::findTarget(e.to);
   }
   return own;
}

String TimelineRunner::mapName(const String& name, const Vector<MapEntry>& map)
{
   if (map.empty() || name.isEmpty())
      return name;
   SimObject* object = NULL;
   bool looked = false;
   for (S32 i = 0; i < map.size(); i++)
   {
      if (name.equal(map[i].from, String::NoCase))
         return map[i].to;
      if (!looked)
      {
         object = TimelineTrack::findTarget(name);
         looked = true;
      }
      if (object && TimelineTrack::findTarget(map[i].from) == object)
         return map[i].to;
   }
   return name;
}

void TimelineRunner::parseMap(const String& text, Vector<MapEntry>& out)
{
   out.clear();
   const char* p = text.c_str();
   while (*p)
   {
      const char* end = p;
      while (*end && *end != ',')
         end++;
      const String pair(p, end - p);
      const S32 colon = pair.find(':');
      if (colon > 0 && colon < (S32)pair.length() - 1)
      {
         MapEntry e;
         e.from = pair.substr(0, colon);
         e.to = pair.substr(colon + 1);
         out.push_back(e);
      }
      else if (pair.isNotEmpty())
         Con::warnf("Timeline: a sub clip's map takes From:To pairs, not \"%s\"", pair.c_str());
      p = *end ? end + 1 : end;
   }
}

void TimelineRunner::composeMap(const Vector<MapEntry>& child, const Vector<MapEntry>& parent, Vector<MapEntry>& out)
{
   out.clear();
   for (S32 i = 0; i < child.size(); i++)
   {
      MapEntry e;
      e.from = child[i].from;
      e.to = mapName(child[i].to, parent);
      out.push_back(e);
   }
   for (S32 i = 0; i < parent.size(); i++)
   {
      bool named = false;
      for (S32 j = 0; j < child.size() && !named; j++)
         named = child[j].from.equal(parent[i].from, String::NoCase);
      if (!named)
         out.push_back(parent[i]);
   }
}

SimObject* TimelineRunner::targetFor(TimelineTrack* track)
{
   return mMap.empty() ? track->getTarget() : resolve(track, mMap);
}

SimObject* TimelineRunner::findMapped(const String& name)
{
   return TimelineTrack::findTarget(mapName(name, mMap));
}

void TimelineRunner::startSub(TimelineTrack* track, const TimelineTrack::Clip& clip, bool forward)
{
   String name, mapText;
   bool inl;
   S32 plays;
   parseSub(clip.args, name, inl, plays, mapText, track->getIdString());
   Timeline* child = dynamic_cast<Timeline*>(Sim::findObject(name));
   if (!child)
   {
      Con::warnf("%s: no timeline \"%s\" for a sub clip", track->getIdString(), name.c_str());
      return;
   }
   const String chain = mChain + " > " + timelineName(child);
   if (mDepth + 1 > MaxDepth)
   {
      Con::errorf("Timeline: nesting stops at %d deep: %s", MaxDepth, chain.c_str());
      return;
   }

   // Crossed again the other way, an alongside clip turns round the runner
   // it started if that is still going, rather than starting another.
   if (!inl)
      for (S32 i = 0; i < sRunners.size(); i++)
      {
         TimelineRunner* r = sRunners[i];
         if (!r->mDone && r->mPlaying && r->mParent == mId && !r->mInline && r->mFromTrack.getObject() == track &&
             r->mFromClip == clip.time)
         {
            r->setDirection(forward ? 1 : -1);
            return;
         }
      }

   // The child's own runner if it's free, else another runner of it.
   TimelineRunner* runner = child->mRunner;
   if (!runner || runner->mPlaying)
      runner = new TimelineRunner(child, false);
   runner->mParent = mId;
   runner->mInline = inl;
   runner->mDepth = mDepth + 1;
   runner->mChain = chain;
   runner->mFromTrack = track;
   runner->mFromClip = clip.time;
   Vector<MapEntry> own;
   parseMap(mapText, own);
   composeMap(own, mMap, runner->mMap);
   runner->mLoopSet = plays >= 0;
   runner->mLoop = plays != 1;
   runner->mLoopCount = plays == 0 ? -1 : plays - 1;
   runner->mDirection = forward ? 1 : -1;
   runner->mTime = forward ? 0 : runner->length();
   const U32 id = runner->mId;
   runner->play();
   runner = find(id);
   if (!runner)
      return;
   if (mSkipping && inl && runner->mPlaying)
      runner->skip();
   runner = find(id);
   if (inl && runner && runner->mPlaying)
      mHolds.push_back(id);
}

bool TimelineRunner::waitMet(const TimelineTrack::Clip& clip)
{
   Vector<String> words;
   splitWords(clip.args.c_str(), words);
   Timeline* timeline = mTimeline;
   const char* who = timeline ? timeline->getIdString() : "Timeline";
   if (words.empty())
      return true;
   const String& condition = words[0];

   if (dStricmp(condition, "inTrigger") == 0)
   {
      // An object, or the named one, is in the trigger.
      Trigger* trigger = words.size() > 1 ? dynamic_cast<Trigger*>(findMapped(words[1])) : NULL;
      if (!trigger)
      {
         Con::warnf("%s: wait inTrigger: no trigger \"%s\"; not waiting", who, words.size() > 1 ? words[1].c_str() : "");
         return true;
      }
      SimObject* object = NULL;
      if (words.size() > 2)
      {
         object = findMapped(words[2]);
         if (!object)
            return false;
      }
      const Vector<GameBase*>& inside = trigger->getObjects();
      for (S32 i = 0; i < inside.size(); i++)
         if (!object || inside[i] == object)
            return true;
      return false;
   }

   if (dStricmp(condition, "gone") == 0)
   {
      // The object is deleted or hidden.
      if (words.size() < 2)
         return true;
      SimObject* object = findMapped(words[1]);
      return !object || object->isHidden();
   }

   if (dStricmp(condition, "script") == 0)
   {
      // A method of the TimelineScript object, called by name, never text
      // to evaluate: TimelineScript::ready(%this, %timeline, %args).
      String name = words.size() > 1 ? words[1] : String();
      if (dStrnicmp(name, "TimelineScript::", 16) == 0)
         name = name.substr(16);
      String args;
      for (S32 i = 2; i < words.size(); i++)
         args += (i > 2 ? " " : "") + words[i];
      SimObject* handlers = Sim::findObject("TimelineScript");
      if (isIdentifier(name) && isScriptMethod(handlers, name))
         return Con::executef(handlers, name.c_str(), who, args.c_str()).getBool();
      // Or a function the level's script defines: name(%timeline, %args).
      if (levelScriptDefines(name))
         return Con::executef(name.c_str(), who, args.c_str()).getBool();
      warnOnce(String::ToString("wait-%s", name.c_str()),
               String::ToString("%s: wait script: no function TimelineScript::%s, nor %s in the level's script; not "
                                "waiting", who, name.c_str(), name.c_str()));
      return true;
   }

   Con::warnf("%s: no wait condition \"%s\" (inTrigger, gone or script); not waiting", who, condition.c_str());
   return true;
}

//-----------------------------------------------------------------------------
// Sub-timelines in the editor
//-----------------------------------------------------------------------------

namespace
{
   /// A sub clip of a timeline, for previews and lengths.
   struct SubInfo
   {
      S32 time;
      bool inl;
      S32 plays;
      S32 full;          ///< how long it plays: plays (at least once) times the child's full length
      Timeline* child;
      String map;
   };

   /// The sub clips of a timeline's tracks that aren't muted, in time order.
   void gatherSubs(Timeline* timeline, S32 depth, Vector<SubInfo>& out)
   {
      out.clear();
      for (SimSetIterator it(timeline); *it; ++it)
      {
         TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
         if (!track || track->getKind() != TimelineTrack::KindSub || dAtob(track->getDataField(StringTable->insert("mute"), NULL)))
            continue;
         const Vector<TimelineTrack::Clip>& clips = track->getClips();
         for (S32 i = 0; i < clips.size(); i++)
         {
            if (dStricmp(clips[i].what, "sub") != 0)
               continue;
            SubInfo sub;
            String name;
            parseSub(clips[i].args, name, sub.inl, sub.plays, sub.map, NULL);
            sub.child = dynamic_cast<Timeline*>(Sim::findObject(name));
            if (!sub.child || sub.child == timeline)
               continue;
            sub.time = clips[i].time;
            sub.plays = subPlays(sub.plays, sub.child);
            sub.full = getMax(sub.plays, 1) * sub.child->getFullLength(depth + 1);
            S32 at = out.size();
            while (at > 0 && out[at - 1].time > sub.time)
               at--;
            out.insert(at, sub);
         }
      }
   }

   /// How long the timeline holds at each time with inline sub clips: the
   /// longest of the clips there, since they run together.
   void holdTimes(const Vector<SubInfo>& subs, Vector<S32>& times, Vector<S32>& holds)
   {
      times.clear();
      holds.clear();
      for (S32 i = 0; i < subs.size(); i++)
      {
         if (!subs[i].inl)
            continue;
         if (!times.empty() && times.last() == subs[i].time)
            holds.last() = getMax(holds.last(), subs[i].full);
         else
         {
            times.push_back(subs[i].time);
            holds.push_back(subs[i].full);
         }
      }
   }
}

S32 Timeline::getFullLength(S32 depth)
{
   S32 len = getLength();
   if (depth >= TimelineRunner::MaxDepth)
      return len;
   Vector<SubInfo> subs;
   gatherSubs(this, depth, subs);
   Vector<S32> times, holds;
   holdTimes(subs, times, holds);
   for (S32 i = 0; i < holds.size(); i++)
      len += holds[i];
   return len;
}

namespace
{
   bool reaches(Timeline* from, Timeline* target, Vector<Timeline*>& path, Vector<Timeline*>& seen)
   {
      path.push_back(from);
      if (from == target)
         return true;
      for (S32 i = 0; i < seen.size(); i++)
         if (seen[i] == from)
         {
            path.pop_back();
            return false;
         }
      seen.push_back(from);
      for (SimSetIterator it(from); *it; ++it)
      {
         TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
         if (!track || track->getKind() != TimelineTrack::KindSub)
            continue;
         const Vector<TimelineTrack::Clip>& clips = track->getClips();
         for (S32 i = 0; i < clips.size(); i++)
         {
            String name, map;
            bool inl;
            S32 plays;
            parseSub(clips[i].args, name, inl, plays, map, NULL);
            Timeline* child = dynamic_cast<Timeline*>(Sim::findObject(name));
            if (child && reaches(child, target, path, seen))
               return true;
         }
      }
      path.pop_back();
      return false;
   }
}

String Timeline::nestingChain(const char* childName)
{
   Timeline* child = dynamic_cast<Timeline*>(Sim::findObject(childName));
   if (!child)
      return String();
   Vector<Timeline*> path, seen;
   path.push_back(this);
   if (!reaches(child, this, path, seen))
      return String();
   String chain;
   for (S32 i = 0; i < path.size(); i++)
      chain += (i ? " > " : "") + timelineName(path[i]);
   return chain;
}

namespace
{
   /// Preview a timeline a while after it started (elapsed ms), as it would
   /// be: its clock holds at inline sub clips while their children play.
   /// The top timeline's time is the panel's playhead, its own clock.
   void previewNested(Timeline* timeline, S32 elapsed, const Vector<TimelineRunner::MapEntry>& map, S32 depth, bool apply,
                      Vector<Timeline::PreviewTarget>* touched)
   {
      Vector<SubInfo> subs;
      gatherSubs(timeline, depth, subs);
      Vector<S32> times, holds;
      holdTimes(subs, times, holds);

      // Its clock at that elapsed time.
      S32 clock = elapsed;
      if (depth > 0)
      {
         S32 shift = 0;
         for (S32 i = 0; i < times.size(); i++)
         {
            if (elapsed - shift <= times[i])
               break;
            if (elapsed - shift <= times[i] + holds[i])
            {
               shift = elapsed - times[i];
               break;
            }
            shift += holds[i];
         }
         clock = mClamp(elapsed - shift, 0, timeline->getLength());

         // Its own tracks (the top one's are set by setTime).
         for (SimSetIterator it(timeline); *it; ++it)
         {
            TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
            if (!track || dAtob(track->getDataField(StringTable->insert("mute"), NULL)))
               continue;
            const TimelineTrack::Kind kind = track->getKind();
            if (kind != TimelineTrack::KindObject && kind != TimelineTrack::KindLight && kind != TimelineTrack::KindField &&
                kind != TimelineTrack::KindAnimation && kind != TimelineTrack::KindPath)
               continue;
            SimObject* target = TimelineRunner::resolve(track, map);
            if (!target)
               continue;
            if (touched)
            {
               Timeline::PreviewTarget t;
               t.track = track;
               t.target = target;
               touched->push_back(t);
            }
            if (apply)
               track->apply(clock, target);
         }
      }
      if (depth + 1 >= TimelineRunner::MaxDepth)
         return;

      // Its children, each from when its clip started.
      for (S32 i = 0; i < subs.size(); i++)
      {
         const SubInfo& sub = subs[i];
         S32 start = sub.time;
         for (S32 h = 0; depth > 0 && h < times.size() && times[h] < sub.time; h++)
            start += holds[h];
         S32 since = elapsed - start;
         if (since < 0)
            continue;
         const S32 once = sub.child->getFullLength(depth + 1);
         if (once <= 0)
            since = 0;
         else if (sub.plays == 1 || (sub.plays > 1 && since >= sub.plays * once))
            since = getMin(since, once);
         else
            since %= once;
         Vector<TimelineRunner::MapEntry> own, composed;
         TimelineRunner::parseMap(sub.map, own);
         TimelineRunner::composeMap(own, map, composed);
         previewNested(sub.child, since, composed, depth + 1, apply, touched);
      }
   }
}

S32 Timeline::subClipLength(const char* args, String* nameOut, bool* inlineOut)
{
   String name, map;
   bool inl;
   S32 plays;
   parseSub(String(args), name, inl, plays, map, NULL);
   if (nameOut)
      *nameOut = name;
   if (inlineOut)
      *inlineOut = inl;
   Timeline* child = dynamic_cast<Timeline*>(Sim::findObject(name));
   return child ? getMax(subPlays(plays, child), 1) * child->getFullLength(1) : 0;
}

void Timeline::previewSubs(S32 ms, bool apply, Vector<PreviewTarget>* touched)
{
   Vector<TimelineRunner::MapEntry> none;
   previewNested(this, ms, none, 0, apply, touched);
}

//-----------------------------------------------------------------------------
// Script
//-----------------------------------------------------------------------------

DefineEngineMethod(Timeline, play, void, (S32 from), (-1),
   "Play from where it is, or from a time in ms.\n")
{
   object->play(from);
}

DefineEngineMethod(Timeline, playBackward, void, (), ,
   "Play backwards from where it is.\n")
{
   object->playBackward();
}

DefineEngineMethod(Timeline, stop, void, (), , "Stop where it is.\n")
{
   object->stop();
}

DefineEngineMethod(Timeline, pause, void, (), , "Pause; play() goes on.\n")
{
   object->pause();
}

DefineEngineMethod(Timeline, setTime, void, (S32 time), ,
   "Move to a time in ms, setting every track's values. Clips between don't fire.\n")
{
   object->setTime(time);
}

DefineEngineMethod(Timeline, getTime, S32, (), , "The time in ms.\n")
{
   return object->getTime();
}

DefineEngineMethod(Timeline, getLength, S32, (), , "The length in ms.\n")
{
   return object->getLength();
}

DefineEngineMethod(Timeline, reverse, void, (), , "Turn round: forwards becomes backwards.\n")
{
   object->reverse();
}

DefineEngineMethod(Timeline, getDirection, S32, (), , "1 forwards, -1 backwards.\n")
{
   return object->getDirection();
}

DefineEngineMethod(Timeline, isPlaying, bool, (), , "Playing and not paused.\n")
{
   return object->isPlaying();
}

DefineEngineMethod(Timeline, skip, void, (), ,
   "Jump to the end: every clip not yet fired fires, in time order, every track takes its last value, and the "
   "timeline ends as it does at its end (onEnd, cameras handed back).\n")
{
   object->skip();
}

DefineEngineMethod(Timeline, playFor, void, (GameConnection* client, S32 from), (-1),
   "Play with this client as the one that started it: the audience when audience is \"trigger\".\n")
{
   object->playFor(client, from);
}

DefineEngineMethod(Timeline, isCutscene, bool, (), ,
   "Whether its cutscene is running: a Camera track has the audience's cameras.\n")
{
   return object->isCutsceneOn();
}

DefineEngineMethod(Timeline, isWatching, bool, (GameConnection* client), ,
   "Whether a client is in the running cutscene's audience.\n")
{
   return object->hasViewer(client);
}

DefineEngineMethod(Timeline, getCutsceneCamera, S32, (GameConnection* client), ,
   "The camera a client looks through while the cutscene runs, or 0.\n")
{
   SceneObject* camera = object->getViewCamera(client);
   return camera ? camera->getId() : 0;
}

DefineEngineMethod(Timeline, getRunnerCount, S32, (), ,
   "How many runners of this timeline are playing: its own, and others that sub clips started while it was busy.\n")
{
   S32 count = 0;
   const Vector<TimelineRunner*>& runners = TimelineRunner::all();
   for (S32 i = 0; i < runners.size(); i++)
      if (runners[i]->mTimeline.getObject() == object && runners[i]->mPlaying && !runners[i]->mDone)
         count++;
   return count;
}

DefineEngineMethod(Timeline, isHolding, bool, (), ,
   "Whether it holds at a sub clip for an inline child, or at a wait.\n")
{
   TimelineRunner* runner = object->getRunner();
   return runner && runner->mPlaying && (!runner->mHolds.empty() || !runner->mWaits.empty());
}

DefineEngineMethod(Timeline, getFullLength, S32, (), ,
   "The length with each inline sub-timeline's full length added: how long it plays without waits.\n")
{
   return object->getFullLength();
}

DefineEngineMethod(Timeline, nestingChain, String, (const char* child), ,
   "Whether a sub clip starting the named timeline would start this one again through sub clips: the chain "
   "(\"A > B > A\"), or \"\" if it wouldn't.\n")
{
   return object->nestingChain(child);
}

DefineEngineFunction(timelineSkip, S32, (GameConnection* client), ,
   "Skip every skippable cutscene the client is watching. Returns how many were skipped.\n"
   "@ingroup Timeline\n")
{
   return Timeline::skipFor(client);
}

DefineEngineMethod(Timeline, step, void, (S32 ms), (TickMs),
   "Advance by a time in ms as ticks do; for tests.\n")
{
   object->step(ms);
}

DefineEngineFunction(timelinePlay, bool, (const char* name), ,
   "Play the named timeline from where it is. Returns false if there's no such timeline.\n"
   "@ingroup Timeline\n")
{
   Timeline* timeline = Timeline::find(name);
   if (!timeline)
      return false;
   timeline->play();
   return true;
}

DefineEngineFunction(timelineStop, bool, (const char* name), ,
   "Stop the named timeline.\n@ingroup Timeline\n")
{
   Timeline* timeline = Timeline::find(name);
   if (!timeline)
      return false;
   timeline->stop();
   return true;
}

DefineEngineMethod(TimelineTrack, getEnd, S32, (), ,
   "The time of the last key, or the end of the last clip, in ms.\n")
{
   return object->getEnd();
}

DefineEngineMethod(TimelineTrack, getKeyCount, S32, (), , "How many keys it has.\n")
{
   return object->getKeys().size();
}

DefineEngineMethod(TimelineTrack, getClipCount, S32, (), , "How many clips it has.\n")
{
   return object->getClips().size();
}

DefineEngineMethod(TimelineTrack, getValueAt, const char*, (S32 time), ,
   "The track's values at a time in ms, eased as playing does; \"\" if it has no keys.\n")
{
   Vector<F32> v;
   object->valueAt(time, v);
   String text;
   for (S32 i = 0; i < v.size(); i++)
      text += String::ToString(i ? " %g" : "%g", v[i]);
   return Con::getReturnBuffer(text);
}

DefineEngineMethod(TimelineTrack, getTargetObject, S32, (), ,
   "The object it drives, or 0.\n")
{
   SimObject* target = object->getTarget();
   return target ? target->getId() : 0;
}

DefineEngineMethod(TimelineTrack, getClipLength, S32, (S32 index), ,
   "How long the clip with this index (in time order) lasts, in ms: its length, or for an Animation clip of length "
   "0 its sequence to the end, and for a Path clip the walk's time.\n")
{
   const Vector<TimelineTrack::Clip>& clips = object->getClips();
   if (index < 0 || index >= clips.size())
      return 0;
   return object->clipLength(clips[index]);
}

DefineEngineMethod(TimelineTrack, resetState, void, (), ,
   "Forget what the track's Animation or Path clips did to their objects, as starting the timeline again does.\n")
{
   object->resetState();
}

DefineEngineFunction(timelineCanCall, bool, (const char* name), ,
   "Whether a Script clip or a script wait may call this function: a TimelineScript method, or a function the "
   "level's script defines.\n@ingroup Timeline\n")
{
   return TimelineTrack::canCall(name);
}

DefineEngineFunction(timelineCallableFunctions, String, (), ,
   "The functions Script clips and script waits may call, space separated: TimelineScript methods, then the level "
   "script's functions.\n@ingroup Timeline\n")
{
   return TimelineTrack::callableFunctions();
}

DefineEngineFunction(timelineSequenceInfo, String, (SimObject* object, const char* sequence), ,
   "A shape's sequence as timeline clips see it: \"index duration cyclic cycleDistance\", where duration is in "
   "seconds and cycleDistance is the metres its ground transform covers in one cycle (0 if it has none); \"\" if the "
   "object is no ShapeBase or TSStatic or has no such sequence.\n@ingroup Timeline\n")
{
   SeqInfo info;
   if (!object || !seqInfo(animShape(object), sequence, info))
      return String();
   return String::ToString("%d %g %d %g", info.index, info.duration, info.cyclic ? 1 : 0, info.cycleDistance);
}
