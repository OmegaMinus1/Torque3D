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
class GameConnection;
class SceneObject;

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
      KindCamera,    ///< position, look and field of view of the cutscene camera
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
   Vector<F32> mCameraValue;   ///< a Camera track's last values

   friend class Timeline;

   void parse();
   void evaluate(S32 time, Vector<F32>& out) const;
   bool fieldAllowed(SimObject* target);
   void applyObject(SimObject* target, const Vector<F32>& v);
   void applyLight(SimObject* target, const Vector<F32>& v);
   void applyField(SimObject* target, const Vector<F32>& v);
   void applyCamera(SimObject* target, const Vector<F32>& v);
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

   /// The track's values at a time, as keys are eased.
   void valueAt(S32 time, Vector<F32>& out);
   /// A Camera track's values as last applied: x y z ax ay az angle [fov].
   const Vector<F32>& getCameraValue() const { return mCameraValue; }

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

   // Cutscenes.
   bool mCutscene;
   bool mLetterbox;
   bool mLockInput;
   bool mSkippable;
   StringTableEntry mAudience;

   struct Viewer;
   Vector<Viewer*> mViewers;    ///< the audience while a cutscene runs
   bool mCutsceneOn;
   SimObjectPtr<SimObject> mStarter;          ///< the client whose object entered the trigger
   SimObjectPtr<SimObject> mNamedCamera;      ///< a Camera track's own camera, lent to the first viewer
   String mNamedCameraMode;

   void applyAll(S32 time);
   void fireAll(S32 from, S32 to);
   /// Fire every clip crossed from one time to another, all tracks together
   /// in time order: what a skip does.
   void fireInOrder(S32 from, S32 to);

   TimelineTrack* cutsceneTrack();
   void startCutscene();
   void endCutscene();
   void updateViewers();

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
   /// Jump to the end: fire every clip not yet fired, in order, set every
   /// track's last value, then end as reaching the end does.
   void skip();

   /// Advance by a time in ms: what a tick does, callable for tests.
   void step(S32 ms);

   /// Play for one client: the audience when it is "trigger".
   void playFor(GameConnection* client, S32 from = -1);
   bool isCutsceneOn() const { return mCutsceneOn; }
   bool isSkippable() const { return mSkippable; }
   bool hasViewer(GameConnection* client) const;
   /// The camera a client looks through while the cutscene runs, or NULL.
   SceneObject* getViewCamera(GameConnection* client) const;
   /// Skip every skippable cutscene a client is watching. Returns how many.
   static S32 skipFor(GameConnection* client);

   /// What a Trigger with a timeline field calls.
   static void triggerEntered(StringTableEntry name, bool* playedOnce, bool once, SceneObject* enter = NULL);
   static void triggerEmptied(StringTableEntry name, bool reverse);
   static Timeline* find(const char* name);
};

#endif
