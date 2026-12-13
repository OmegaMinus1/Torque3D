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
      "What the track drives: Object, Light, Field, Events or Camera.");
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
   evaluate(time, out);
}

void TimelineTrack::apply(S32 time, SimObject* target)
{
   if (mDirty)
      parse();
   if (mMute || mKeys.empty() || mKindId == KindEvents)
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
   if (handlers && handlers->isMethod(what))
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
      mLoopsDone = 0;
      mHolds.clear();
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
      if (budget <= 0 && to != edge && mHolds.empty())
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
   // Every clip not yet fired, in order.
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
