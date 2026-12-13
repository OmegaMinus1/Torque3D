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
#ifndef _MMATRIX_H_
#include "math/mMatrix.h"
#endif

class Timeline;
class TimelineRunner;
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
      KindSub,       ///< clips that start other timelines
      KindWait,      ///< clips that hold the timeline until something is true
      KindAnimation, ///< clips that play a sequence on a shape
      KindPath,      ///< clips that walk an object along a Path
      KindScene,     ///< time of day, fog, wind and sky keys
      KindScript,    ///< clips that call a level script function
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
      U32 mask;      ///< a Scene key: which of its named values it sets
   };

   /// A Scene key's named values, in the order of a Key's value.
   enum SceneValue
   {
      SceneTime,     ///< TimeOfDay time, 0 to 1 (more wraps)
      SceneFog,      ///< LevelInfo fogDensity
      SceneFogR, SceneFogG, SceneFogB,   ///< LevelInfo fogColor
      SceneWind,     ///< ForestWindEmitter strength
      SceneSky,      ///< ScatterSky skyBrightness
      SceneSun,      ///< ScatterSky brightness (its light)
      SceneCount
   };

   /// A Path clip's walk, built from its Path's markers and cached.
   struct Walk
   {
      String key;               ///< what it was built from
      bool ok;
      Vector<Point3F> points;   ///< the curve, sampled, dropped onto the ground if asked
      Vector<F32> dist;         ///< metres from the start at each point
      Vector<F32> times;        ///< ms from the start at each point
      Vector<F32> yaw;          ///< the eased heading every 32 ms, radians
      F32 duration;             ///< ms
      Point3F endPos;
      F32 endYaw;
   };

   /// What an Animation or Path track last did to one object.
   struct TargetState
   {
      SimObjectPtr<SimObject> target;
      S32 clip;          ///< the clip in force, -1 for none
      bool ended;        ///< past that clip's end
      S32 lastTime;
      S32 dir;
      S32 seq;           ///< the sequence it last set
      S32 slot;
      bool hasOrigin;    ///< a Path track: where the object was when its first clip began
      MatrixF origin;
   };

   struct Clip
   {
      S32 time;
      S32 length;
      String what;
      String args;
      bool hold;     ///< an inline sub clip or a wait: the timeline may hold here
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
   Vector<TargetState> mStates;
   Vector<Walk> mWalks;        ///< by clip index

   friend class Timeline;

   void parse();
   void evaluate(S32 time, Vector<F32>& out) const;
   bool fieldAllowed(SimObject* target);
   void applyObject(SimObject* target, const Vector<F32>& v);
   void applyLight(SimObject* target, const Vector<F32>& v);
   void applyField(SimObject* target, const Vector<F32>& v);
   void applyCamera(SimObject* target, const Vector<F32>& v);
   void applyAnimation(S32 time, SimObject* target);
   void applyPath(S32 time, SimObject* target);
   void applyScene(S32 time, SimObject* target);
   void evaluateScene(S32 time, F32* out, U32& mask) const;
   TargetState& stateFor(SimObject* target);
   /// The walk of a Path clip by index, built from the one before it.
   Walk* walkFor(S32 clip, SceneObject* object, TargetState& state);
   void callScript(TimelineRunner* runner, const Clip& clip, SimObject* target);
   void fireClip(TimelineRunner* runner, const Clip& clip, bool forward);
   friend class TimelineRunner;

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

   /// Set the track's continuous values at a time, on its target or another.
   void apply(S32 time) { apply(time, getTarget()); }
   void apply(S32 time, SimObject* target);
   /// Fire the clips whose time is crossed going from one time to another.
   void fire(TimelineRunner* runner, S32 from, S32 to);

   /// The track's values at a time, as keys are eased.
   void valueAt(S32 time, Vector<F32>& out);
   /// A Camera track's values as last applied: x y z ax ay az angle [fov].
   const Vector<F32>& getCameraValue() const { return mCameraValue; }

   const Vector<Key>& getKeys() { if (mDirty) parse(); return mKeys; }
   const Vector<Clip>& getClips() { if (mDirty) parse(); return mClips; }

   static Ease easeFromName(const char* name, bool* known = NULL);
   static F32 ease(Ease ease, F32 t);

   /// How long a clip lasts: its length, or for an Animation clip of length
   /// 0 the sequence to its end, and for a Path clip the walk's time.
   S32 clipLength(const Clip& clip);
   /// The same for the clip with this time and arguments, as the panel
   /// draws it, or length if there's none.
   S32 clipLength(S32 time, S32 length, const char* what, const char* args);
   /// Forget what the track did to an object (all of them if NULL): a
   /// timeline started again, or a preview put back.
   void resetState(SimObject* target = NULL);
   /// The level objects and fields a Scene track sets, for previews.
   void sceneFields(Vector<SimObject*>& objects, Vector<StringTableEntry>& fields);

   /// Set while the editor previews: sequences are posed, not played.
   static bool smPreview;

   /// A shape's script thread state, saved and put back by previews.
   static String saveAnimation(SimObject* object);
   static void restoreAnimation(SimObject* object, const String& saved);

   /// Whether a Script clip or a script wait may call a function: a
   /// TimelineScript method, or a function the level's script defines.
   static bool canCall(const char* name);
   /// The functions it may call, space separated.
   static String callableFunctions();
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

   TimelineRunner* mRunner;     ///< the primary runner, which the script API drives
   S32 mExtraRunners;           ///< its other runners not yet ended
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
   U32 mCutsceneRunner;         ///< the runner whose Camera track drives the cutscene
   SimObjectPtr<SimObject> mStarter;          ///< the client whose object entered the trigger
   SimObjectPtr<SimObject> mNamedCamera;      ///< a Camera track's own camera, lent to the first viewer
   String mNamedCameraMode;

   friend class TimelineRunner;

   TimelineTrack* cutsceneTrack();
   void startCutscene(TimelineRunner* runner);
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
   S32 getTime() const;
   S32 getDirection() const;
   bool isPlaying() const;
   TimelineRunner* getRunner() const { return mRunner; }
   /// Tick or not: while any of its runners plays on its own (not held
   /// inline by a parent), or an autoPlay is due.
   void updateTicking();

   void play(S32 from = -1);
   void playBackward();
   void stop();
   void pause();
   void setTime(S32 time);
   void reverse();
   /// Jump to the end: fire every clip not yet fired, in order, set every
   /// track's last value, then end as reaching the end does.
   void skip();

   /// Advance by a time in ms: what a tick does, callable for tests. Every
   /// runner of this timeline that isn't held inline by a parent steps.
   void step(S32 ms);

   /// The length with every inline sub-timeline's own full length added,
   /// as the editor draws it. Waits count as nothing.
   S32 getFullLength(S32 depth = 0);
   /// Whether starting a timeline from this one would start this one again
   /// through its sub clips: the chain ("A > B > A"), or "" if it wouldn't.
   String nestingChain(const char* child);
   /// Set the sub-timelines' targets to their values at a time of this
   /// timeline, as the editor previews them (nothing fires). With apply
   /// false, only list the tracks and the objects they would set.
   struct PreviewTarget { SimObjectPtr<TimelineTrack> track; SimObjectPtr<SimObject> target; };
   void previewSubs(S32 ms, bool apply, Vector<PreviewTarget>* touched);
   /// A sub clip's child (from its arguments), whether it's inline, and the
   /// length the editor draws for it: the child's full length times its plays.
   static S32 subClipLength(const char* args, String* name = NULL, bool* isInline = NULL);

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

/// A running timeline. Every running timeline is a runner with its own clock,
/// all in one list. A Timeline has a primary runner, which its script API
/// (play, stop, getTime ...) drives; a sub clip starts the child's primary
/// runner if it is free, or another runner of the same timeline if not, so
/// one timeline can run several times at once on different targets. Runners
/// are not saved.
class TimelineRunner
{
public:
   struct MapEntry { String from; String to; };
   struct Wait { SimObjectPtr<TimelineTrack> track; TimelineTrack::Clip clip; };

   U32 mId;
   SimObjectPtr<Timeline> mTimeline;
   bool mPrimary;
   S32 mTime;
   S32 mDirection;
   bool mPlaying;
   bool mPaused;
   S32 mLoopsDone;
   bool mLoopSet;          ///< a sub clip's loops= overrides the timeline's loop fields
   bool mLoop;
   S32 mLoopCount;

   U32 mParent;            ///< the runner that started it, or 0
   bool mInline;           ///< its parent holds until it ends
   S32 mDepth;             ///< 1 for a timeline started on its own
   String mChain;          ///< "Intro > Door opens", for messages
   SimObjectPtr<TimelineTrack> mFromTrack;   ///< the sub clip that started it
   S32 mFromClip;
   Vector<MapEntry> mMap;  ///< retargeting, composed with its parents'

   Vector<U32> mHolds;     ///< inline children it waits for
   Vector<Wait> mWaits;    ///< waits not yet true
   bool mSkipping;
   bool mDone;             ///< ended, not primary: deleted when nothing runs
   void markDone();

   TimelineRunner(Timeline* timeline, bool primary);

   static const S32 MaxDepth = 8;
   static TimelineRunner* find(U32 id);
   static const Vector<TimelineRunner*>& all();
   /// Delete ended runners once nothing is running through them.
   static void sweep();

   S32 length();
   bool isRoot() const;
   /// A started-on-its-own runner: no parent, no map, the timeline's loops.
   void reset();
   void play(S32 from = -1);
   void stop();
   /// Advance by ms. Returns what's left of it if the runner ended, else 0.
   S32 advance(S32 ms);
   void skip();
   void setDirection(S32 direction);
   void setTime(S32 time);

   void applyAll(S32 time);
   void fireAll(S32 from, S32 to);
   /// Fire every clip crossed from one time to another, all tracks together
   /// in time order: what a skip does.
   void fireInOrder(S32 from, S32 to);

   /// The object a track drives on this runner: its target, retargeted.
   SimObject* targetFor(TimelineTrack* track);
   /// An object named in a clip, retargeted.
   SimObject* findMapped(const String& name);
   static SimObject* resolve(TimelineTrack* track, const Vector<MapEntry>& map);
   static String mapName(const String& name, const Vector<MapEntry>& map);
   static void parseMap(const String& text, Vector<MapEntry>& out);
   /// The child's map in the parent's terms: each To through the parent's
   /// map, and the parent's own entries the child doesn't name.
   static void composeMap(const Vector<MapEntry>& child, const Vector<MapEntry>& parent, Vector<MapEntry>& out);

   /// A sub clip: start its child, inline or alongside.
   void startSub(TimelineTrack* track, const TimelineTrack::Clip& clip, bool forward);
   bool waitMet(const TimelineTrack::Clip& clip);

private:
   void finish();
   bool nextHold(S32 from, S32 to, S32& at);
   /// Run the inline children and check the waits. False while it holds.
   bool releaseHolds(S32& budget);
};

#endif
