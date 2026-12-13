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
#include "T3D/gameBase/processList.h"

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
      "What the track drives: Object, Light, Field or Events.");
   addField("target", TypeRealString, Offset(mTarget, TimelineTrack),
      "The object it drives: its persistent id, or its name.");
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
         for (S32 i = 1; i < words.size(); i++)
         {
            if (isNumber(words[i]))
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
         for (S32 i = 3; i < words.size(); i++)
         {
            if (i > 3)
               clip.args += " ";
            clip.args += words[i];
         }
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
   for (S32 i = 0; i < mClips.size(); i++)
      end = getMax(end, mClips[i].time + mClips[i].length);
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

   if (mKindId == KindObject && count >= 7)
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

void TimelineTrack::apply(S32 time)
{
   if (mDirty)
      parse();
   if (mMute || mKeys.empty() || mKindId == KindEvents)
      return;

   SimObject* target = getTarget();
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

void TimelineTrack::fire(Timeline* timeline, S32 from, S32 to)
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
            fireClip(timeline, mClips[i], true);
   }
   else
   {
      for (S32 i = mClips.size() - 1; i >= 0; i--)
         if (mClips[i].time >= to && mClips[i].time < from)
            fireClip(timeline, mClips[i], false);
   }
}

void TimelineTrack::fireClip(Timeline* timeline, const Clip& clip, bool forward)
{
   SimObject* target = getTarget();
   const char* what = clip.what.c_str();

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
      SceneObject* to = dynamic_cast<SceneObject*>(findTarget(clip.args));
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
   if (handlers && handlers->isMethod(what))
      Con::executef(handlers, what, timeline->getIdString(), target ? target->getIdString() : "",
                    clip.args.c_str(), forward ? "1" : "0", String::ToString(clip.length).c_str());
   else
      Con::warnf("%s: no event \"%s\" (TimelineEvents::%s)", getIdString(), what, what);
}

//-----------------------------------------------------------------------------
// Timeline
//-----------------------------------------------------------------------------

Timeline::Timeline()
   : mLength(0),
     mLoop(false),
     mLoopCount(-1),
     mAutoPlay(false),
     mTime(0),
     mDirection(1),
     mPlaying(false),
     mPaused(false),
     mLoopsDone(0),
     mAutoStarted(false)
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
   Parent::initPersistFields();
}

bool Timeline::onAdd()
{
   if (!Parent::onAdd())
      return false;
   // Ticks only to start an autoPlay; play() turns ticking on.
   setProcessTicks(mAutoPlay);
   return true;
}

void Timeline::onRemove()
{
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

void Timeline::applyAll(S32 time)
{
   for (SimSetIterator it(this); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track)
         track->apply(time);
   }
}

void Timeline::fireAll(S32 from, S32 to)
{
   // Clips can delete things; walk a copy of the track list.
   Vector<SimObjectPtr<TimelineTrack> > tracks;
   for (SimSetIterator it(this); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track)
         tracks.push_back(track);
   }
   SimObjectPtr<Timeline> self(this);
   for (S32 i = 0; i < tracks.size() && !self.isNull(); i++)
      if (!tracks[i].isNull())
         tracks[i]->fire(this, from, to);
}

void Timeline::play(S32 from)
{
   const bool wasStopped = !mPlaying;
   if (from >= 0)
      mTime = mClamp(from, 0, getLength());
   else if (wasStopped && mDirection > 0 && mTime >= getLength())
      mTime = 0;
   else if (wasStopped && mDirection < 0 && mTime <= 0)
      mTime = getLength();

   if (wasStopped)
   {
      mLoopsDone = 0;
      // Clips at the very start fire as it starts.
      if (mDirection > 0 && mTime == 0)
         fireAll(-1, 0);
   }
   mPlaying = true;
   mPaused = false;
   applyAll(mTime);
   setProcessTicks(true);
   if (wasStopped)
      onStart_callback();
}

void Timeline::playBackward()
{
   mDirection = -1;
   if (!mPlaying && mTime <= 0)
      return;
   play();
}

void Timeline::stop()
{
   mPlaying = false;
   mPaused = false;
   setProcessTicks(false);
}

void Timeline::pause()
{
   if (mPlaying)
      mPaused = true;
}

void Timeline::setTime(S32 time)
{
   // A seek: values move, clips between don't fire.
   mTime = mClamp(time, 0, getLength());
   applyAll(mTime);
}

void Timeline::reverse()
{
   mDirection = -mDirection;
}

void Timeline::step(S32 ms)
{
   if (!mPlaying || mPaused)
      return;

   const S32 length = getLength();
   S32 from = mTime;
   S32 to = mTime + mDirection * ms;
   SimObjectPtr<Timeline> self(this);

   while (true)
   {
      const bool pastEnd = mDirection > 0 ? to >= length : to <= 0;
      const S32 edge = mDirection > 0 ? length : 0;
      if (!pastEnd)
      {
         fireAll(from, to);
         if (self.isNull())
            return;
         mTime = to;
         applyAll(mTime);
         return;
      }

      // Reached the end: fire up to it and set every track's last value.
      fireAll(from, edge);
      if (self.isNull())
         return;
      mTime = edge;
      applyAll(mTime);

      const bool again = mLoop && (mLoopCount < 0 || mLoopsDone < mLoopCount) && length > 0;
      if (!again)
      {
         stop();
         onEnd_callback();
         return;
      }
      mLoopsDone++;
      onLoop_callback(mLoopsDone);
      if (self.isNull() || !mPlaying)
         return;

      // Carry what's left of the step into the next time round.
      const S32 rest = mAbs(to - edge);
      from = mDirection > 0 ? 0 : length;
      // The first clips of the new loop: (-1, 0] forwards.
      if (mDirection > 0)
         fireAll(-1, 0);
      else
         fireAll(length + 1, length);
      to = from + mDirection * rest;
   }
}

void Timeline::processTick()
{
   if (!mAutoStarted && mAutoPlay)
   {
      mAutoStarted = true;
      if (!Con::getBoolVariable("$Timeline::noAutoPlay", false))
      {
         play(0);
         return;
      }
      if (!mPlaying)
      {
         setProcessTicks(false);
         return;
      }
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

void Timeline::triggerEntered(StringTableEntry name, bool* playedOnce, bool once)
{
   if (once && playedOnce && *playedOnce)
      return;
   Timeline* timeline = find(name);
   if (!timeline)
      return;
   if (playedOnce)
      *playedOnce = true;
   // Forwards again from wherever it is: a door half closed opens again.
   timeline->mDirection = 1;
   timeline->play();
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

DefineEngineMethod(TimelineTrack, getTargetObject, S32, (), ,
   "The object it drives, or 0.\n")
{
   SimObject* target = object->getTarget();
   return target ? target->getId() : 0;
}
