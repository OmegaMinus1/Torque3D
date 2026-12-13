//-----------------------------------------------------------------------------
// Timelines: named, saved sequences of keys and clips that run on the server.
// See DESIGN.md next to this file.
//-----------------------------------------------------------------------------

#ifndef _TIMELINE_H_
#define _TIMELINE_H_

#ifndef _SIMSET_H_
#include "console/simSet.h"
#endif
#ifndef _ITICKABLE_H_
#include "core/iTickable.h"
#endif
#ifndef _SIMOBJECT_H_
#include "console/simObject.h"
#endif

class Timeline;

/// One track of a timeline: a target and its keys (continuous values) or
/// clips (things that happen at a time). Keys and clips are the dynamic
/// fields key0, key1 ... and clip0, clip1 ..., which a level file writes as
/// key[0] = "..." so a track can hold any number of them.
class TimelineTrack : public SimObject
{
   typedef SimObject Parent;

public:
   enum Kind
   {
      KindObject,    ///< position, rotation and scale of a SceneObject
      KindLight,     ///< brightness, colour and range of a LightBase
      KindField,     ///< one plain number, colour or point field
      KindEvents,    ///< instant clips
      KindUnknown
   };

   enum Ease
   {
      EaseSmooth,
      EaseLinear,
      EaseStep
   };

   struct Key
   {
      S32 time;
      Vector<F32> value;
      Ease ease;
   };

   struct Clip
   {
      S32 time;
      S32 length;
      String what;
      String args;
   };

protected:
   StringTableEntry mKind;
   String mTarget;
   StringTableEntry mField;
   String mLabel;
   bool mMute;
   bool mCurve;

   Kind mKindId;
   Vector<Key> mKeys;
   Vector<Clip> mClips;
   bool mDirty;
   SimObjectPtr<SimObject> mTargetObject;
   String mTargetResolved;
   bool mFieldChecked;
   bool mFieldAllowed;

   void parse();
   void evaluate(S32 time, Vector<F32>& out) const;
   bool fieldAllowed(SimObject* target);
   void applyObject(SimObject* target, const Vector<F32>& v);
   void applyLight(SimObject* target, const Vector<F32>& v);
   void applyField(SimObject* target, const Vector<F32>& v);
   void fireClip(Timeline* timeline, const Clip& clip, bool forward);

public:
   TimelineTrack();
   DECLARE_CONOBJECT(TimelineTrack);

   static void initPersistFields();
   bool onAdd() override;
   void onDynamicModified(const char* slotName, const char* newValue) override;

   Kind getKind();
   /// The time of the last key or the end of the last clip, in ms.
   S32 getEnd();
   SimObject* getTarget();
   static SimObject* findTarget(const String& name);

   /// Set the track's continuous values at a time.
   void apply(S32 time);
   /// Fire the clips whose time is crossed going from one time to another.
   void fire(Timeline* timeline, S32 from, S32 to);

   const Vector<Key>& getKeys() { if (mDirty) parse(); return mKeys; }
   const Vector<Clip>& getClips() { if (mDirty) parse(); return mClips; }

   static Ease easeFromName(const char* name, bool* known = NULL);
   static F32 ease(Ease ease, F32 t);
};

/// A timeline: TimelineTracks as children, its own clock, and the playing
/// state. It ticks with the server's 32 ms tick.
class Timeline : public SimGroup, public virtual ITickable
{
   typedef SimGroup Parent;

protected:
   S32 mLength;
   bool mLoop;
   S32 mLoopCount;
   bool mAutoPlay;

   S32 mTime;
   S32 mDirection;
   bool mPlaying;
   bool mPaused;
   S32 mLoopsDone;
   bool mAutoStarted;

   void applyAll(S32 time);
   void fireAll(S32 from, S32 to);

public:
   Timeline();
   DECLARE_CONOBJECT(Timeline);
   DECLARE_CALLBACK(void, onStart, ());
   DECLARE_CALLBACK(void, onEnd, ());
   DECLARE_CALLBACK(void, onLoop, (S32 loops));
   DECLARE_CALLBACK(void, onEvent, (const char* name, TimelineTrack* track));

   static void initPersistFields();
   bool onAdd() override;
   void onRemove() override;

   // ITickable
   void interpolateTick(F32 delta) override {}
   void processTick() override;
   void advanceTime(F32 timeDelta) override {}

   /// The length: the length field, or else the end of the last track.
   S32 getLength();
   S32 getTime() const { return mTime; }
   S32 getDirection() const { return mDirection; }
   bool isPlaying() const { return mPlaying && !mPaused; }

   void play(S32 from = -1);
   void playBackward();
   void stop();
   void pause();
   void setTime(S32 time);
   void reverse();

   /// Advance by a time in ms: what a tick does, callable for tests.
   void step(S32 ms);

   /// What a Trigger with a timeline field calls.
   static void triggerEntered(StringTableEntry name, bool* playedOnce, bool once);
   static void triggerEmptied(StringTableEntry name, bool reverse);
   static Timeline* find(const char* name);
};

#endif
