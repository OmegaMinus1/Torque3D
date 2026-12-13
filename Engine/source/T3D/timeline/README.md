# Timelines

Named sequences of keys and clips, saved in the level, that run on the server: doors that open when you walk in,
lights that dim, an event at a time. The design, and what comes after this first step, is in [DESIGN.md](DESIGN.md).
Steps T1, the runtime, T2, the editor panel, T3, cameras and cutscenes, T4, sub-timelines and waits, and T5,
animation, path, scene and script tracks with the level's script, are done. The command port's `timeline.*` commands
(T6) are still to come.

## A timeline in a level

```
new Timeline(GateOpens) {
   autoPlay = "0";
   new TimelineTrack() {
      kind = "Object";
      target = "Gate";                                // a name, or the object's persistentId
      key[0] = "0    10 20 0   0 0 1 0      smooth";
      key[1] = "1500 10 20 4   0 0 1 1.5708";
   };
   new TimelineTrack() {
      kind = "Light";
      target = "GateLamp";
      key[0] = "0    1  1 0.8 0.6";                    // brightness, colour, [radius or range]
      key[1] = "1500 4  1 0.8 0.6  12";
   };
   new TimelineTrack() {
      kind = "Events";
      target = "Gate";
      clip[0] = "0    0    sound FPSGameplay:gateCreak";
      clip[1] = "1500 3000 message The gate is open";
      clip[2] = "1500 0    event opened";               // calls GateOpens::onEvent(%this, "opened", %track)
   };
};

new Trigger(GateTrigger) {
   dataBlock = "DefaultTrigger";
   timeline = "GateOpens";
   timelineReverse = "1";                             // closes when the last one steps out
};
```

Times are in milliseconds. A timeline lasts until its last key or the end of its last clip, unless `length` says
otherwise. `loop` and `loopCount` (-1 for ever) repeat it.

### Tracks

| kind | key values | drives |
|---|---|---|
| `Object` | `x y z` [`ax ay az angle`] [`sx sy sz`] | a SceneObject's position, rotation (axis and radians, eased the shortest way) and scale. `curve = "1"` runs the position along a curve through the keys. |
| `Light` | `brightness` [`r g b`] [`radius`] | a light's brightness, colour, and a point light's radius or a spot light's range |
| `Field` | the field's numbers | one number, colour or point field, named by `field`. Script and command fields, and other types, are refused. |
| `Events` | clips: `time length what arguments` | see below |
| `Camera` | `x y z ax ay az angle` [`fov`] | the cutscene camera: see "Cameras and cutscenes" |
| `Sub` | clips: `time length sub <timeline> ...` | other timelines: see "Sub-timelines and waits" |
| `Wait` | clips: `time 0 wait <condition> ...` | holds the timeline until something is true |
| `Animation` | clips: `time length play <sequence> ...` | sequences on a shape: see "Animation clips" |
| `Path` | clips: `time length path <Path> ...` | an object walking a `Path`: see "Path clips" |
| `Scene` | `time=` `fog=` `fogColor=` `wind=` `sky=` `sun=` | the level's time of day, fog, wind and sky: see "Scene keys" |
| `Script` | clips: `time 0 call <function> [arguments]` | the level script's functions: see "The level's script" |

A key ends with an optional ease, `smooth` (the default), `linear` or `step`. It says how the value leaves that key on
its way to the next. Before the first key and after the last, a track holds its value. `mute = "1"` turns a track off.

### Event clips

A clip fires when the playhead crosses its time, forwards or backwards.

- `hide` and `show` hide or show the target. Played backwards, each does the other.
- `teleport <place>` moves the target to another object's transform.
- `event <name>` calls the timeline's `onEvent(%name, %track)`.
- Anything else calls the `TimelineEvents` script object's method of that name, with
  `(%timeline, %target, %args, %forward, %length)`. The core scripts give `message`, `sound`, `damage`, `spawn` and
  `endLevel`; a level's script adds its own as `function TimelineEvents::openVault(%this, ...)`. A clip names a
  function and never holds script to run.

## Script

- `%timeline.play([fromMs])`, `playBackward()`, `stop()`, `pause()`, `reverse()`. `stop()` stops every runner of the
  timeline (see "Sub-timelines and waits"); the others act on its own runner.
- `setTime(ms)` seeks: values move, but the clips in between don't fire.
- `getTime()`, `getLength()`, `getDirection()`, `isPlaying()`.
- `step(ms)` advances as a tick does; for tests.
- `timelinePlay(name)` and `timelineStop(name)`.
- Callbacks: `onStart`, `onEnd`, `onLoop(%loops)`, `onEvent(%name, %track)`.
- Tracks have `getKeyCount()`, `getClipCount()`, `getEnd()` and `getTargetObject()`. Setting `%track.key[3]` from
  script is picked up on the next tick.

## Triggers

A Trigger's `timeline` field plays that timeline when the first object enters. `timelineOnce` plays it only the first
time. `timelineReverse` plays it backwards from where it is when the last object leaves. Entering again turns it
forwards again, so a door half closed opens again.

## autoPlay

`autoPlay = "1"` plays a timeline on the first server tick after it's added, which is when its level loads. The editor
sets `$Timeline::noAutoPlay` while it is open, so timelines added while editing don't play.

## Cameras and cutscenes

A `Camera` track's keys are a position, a look as an axis and an angle in radians, and an optional field of view in
degrees: `key[0] = "0  10 0 4  0 0 1 1.5708  60"`. They ease as Object keys do, the look the shortest way round, and
`curve = "1"` runs the position along a Catmull-Rom curve through the keys. A Camera holds only pitch and yaw, so a
look with roll loses the roll.

```
new Timeline(GateIntro) {
   cutscene = "1";  letterbox = "1";  lockInput = "1";  skippable = "1";  audience = "trigger";
   new TimelineTrack() {
      kind = "Camera";  curve = "1";
      key[0] = "0     0 -20 6   0 0 1 0       70";
      key[1] = "3000  10 -10 5  0 0 1 0.7854  55";
      key[2] = "6000  20 0 4    0 0 1 1.5708  55";
   };
};
```

While a timeline with a Camera track plays, it is a cutscene. These fields say how it runs:

| field | default | |
|---|---|---|
| `cutscene` | 1 | The Camera track takes the audience's camera. With 0, a Camera track only drives its `target`. |
| `letterbox` | 1 | Black bars at the top and bottom of each watching client's screen. They slide in and out. |
| `lockInput` | 1 | The watching clients' moves don't reach their players. |
| `skippable` | 1 | A watching client can press Enter to skip. |
| `audience` | `all` | `all` clients, or `trigger`: only the client whose object entered the trigger that started it. |

- **The camera.** Without a `target`, the timeline makes a stationary `Camera` for each watching client (from the
  `Observer` datablock, or the first CameraData there is) and deletes it at the end. With a `target` naming a Camera,
  the first client looks through that camera and any others get their own. Each client gets its camera through
  `GameConnection::setCameraObject` with first person off, and its field of view through `setControlCameraFov`, in
  whole degrees as the connection sends it. A track without field of view keys keeps the client's own.
- **Smooth on clients.** A stationary Camera that isn't the client's control object now eases on the client from where
  it was to where the server put it over each 32 ms tick, so the cutscene camera doesn't step. A jump of more than
  10 m, or more than a quarter turn, in one tick is a cut and isn't eased.
- **Locked input.** Each watching client's control object becomes a second, stationary Camera that ignores moves. The
  player then has no controlling client, gets no moves and stands as an unattended player does (it still falls and
  slows down). Nothing on the client changes, and at the end only the control object has to be given back. With
  `lockInput = "0"` the player keeps control and moves while the camera is taken.
- **The end.** When the timeline ends, stops, is skipped or is deleted, each client gets back the control object,
  camera object, first person setting and field of view it had. A client that has disconnected is passed over. A
  client whose player was deleted during the cutscene keeps the cutscene camera rather than nothing.
- **Skipping.** Enter sends `serverCmdTimelineSkip`. Escape is the game's pause menu, and the game has no "use" key.
  `timelineSkip(%client)` skips every skippable cutscene that client watches, and `%timeline.skip()` skips one. A skip
  fires every clip between the playhead and the end in time order across all tracks, sets every track's last value,
  then ends as reaching the end does: cameras go back, then `onEnd`. A looping timeline doesn't loop again.
- **Who watches.** A trigger passes on the client that controls the object that entered. `%timeline.playFor(%client)`
  does the same from script. With `audience = "trigger"` and no such client, every client watches.
- **The client.** `core/clientServer/scripts/client/timeline.tscript` draws the bars and the "Enter: skip" hint over
  the game's view (`clientCmdTimelineCutscene`), and pushes `TimelineCutsceneMap` for the Enter key while a cutscene
  can be skipped. `$Timeline::letterboxSize` is each bar's part of the screen's height, 0.12. AI connections get
  nothing. HUD controls the game draws above its view, such as the weapon icon, still show over the bars.
- **Script.** `isCutscene()`, `isWatching(%client)`, `getCutsceneCamera(%client)`, `skip()` and `playFor(%client,
  [fromMs])` on a timeline; `getValueAt(ms)` on a track gives its eased values at a time.

In the editor, **Add camera** makes a Camera track keyed with the editor camera's view and field of view
(`$pref::WorldEditor::cameraFOV`) at the playhead. With a Camera track selected, **Key here** keys the editor camera
into it. With **Preview camera** on, scrubbing and Play move the editor camera along the first Camera track that isn't
muted, and Stop, hiding the panel or closing the editor put it back with its field of view. Each is one undo.

## The editor panel

View > Timeline, or Shift T, shows a strip along the bottom of the World Editor's 3D view. (T and K were already
taken by the Object Editor.) Pick a timeline from its list, or press New. A new timeline goes into the level's root
scene and is saved with the level.

- **Add track** makes a track for each selected object: a Light track for a light, an Object track for anything else
  in the scene. An object without a name is targeted by its persistent id.
- **Key here**, or Shift K, keys each selected object at the playhead, making its track if it has none. An Object key
  holds the position, rotation and scale; a Light key the brightness, colour and radius or range. A key already at
  that time is replaced.
- Click the ruler to scrub. Click a key or clip to select it, Shift-click to add to the selection, or drag a box.
  Drag the selection in time; it snaps to 10 ms, and Alt-drag copies. The wheel zooms, Shift-wheel scrolls in time,
  Ctrl-wheel scrolls the tracks, and a right-drag pans. A right-drag on the ruler sets the loop region.
- The row above the tracks edits the selected key's time, value and ease, or a clip's time and the rest of it.
- The box at the right of a track's label mutes it. Delete keys, or Delete with the panel focused, deletes the
  selected keys and clips.
- Play previews from the playhead in real time, and Loop repeats the loop region, or the whole timeline.

Scrubbing and Play move the editor's real objects to their values at the playhead, so a scene can be set by eye.
Previews don't fire clips. Stop puts every object back as it was before the preview, and so do hiding the panel,
closing the editor and saving the level, so a preview never edits the level.

Every change is one undo in the editor's Edit menu: a key, a drag, a field edit, a mute, a track added or deleted, and
a timeline made, copied, renamed or deleted. Deleted tracks and timelines are held aside, so undo brings back the
same objects.

The panel doesn't yet show keys in the Inspector, take objects dragged from the scene tree, or make Field and Events
tracks; those are made in the level file or from script for now.

### Animation, path, scene and script clips in the editor

The box on the third row takes the rest of a clip, and a button puts it at the playhead. Each is one undo.

- **Add anim**: `<sequence> [speed=1] [blend=0.25] [loop]` on the selected shape (a ShapeBase or TSStatic), or the
  selected track's target. A sequence the shape doesn't have is refused.
- **Add path**: select the Path (or one of its markers) and the object to walk it, or the object's track, then type the
  rest (`speed=2 seq=walk ground`). The path is named in the clip by its name, or its persistent id.
- **Add scene**: `time=0.5 fog=0.02 ...`, a Scene key; a key at the playhead is replaced.
- **Add call**: `<function> [arguments]`. A function that can't be called is refused, and the status bar lists those
  that can.

Animation clips are drawn as long as they play, path clips as long as the walk, both labelled with the sequence or the
path; call clips show their function. Selecting a path clip selects its Path in the scene, which shows its markers and
curve to edit with the path tools. Scrubbing poses shapes at their sequence's place (the thread is set, not played),
walks path clips' objects along their paths and sets the scene's values, and so does Play. Sub-timelines' animation
and path tracks preview too. Call clips don't fire. Stop puts back the objects' places, their animation threads and the
scene's values.

## Sub-timelines and waits

```
new Timeline(DoorOpens) {
   new TimelineTrack() { kind = "Object"; target = "DoorA";
      key[0] = "0    10 20 0"; key[1] = "1500 10 20 4"; };
};

new Timeline(Alarm) {
   new TimelineTrack() {
      kind = "Sub";
      clip[0] = "0    0 sub DoorOpens alongside map=DoorA:GateEast";
      clip[1] = "0    0 sub DoorOpens inline map=DoorA:GateWest";
      clip[2] = "2000 0 sub Sirens loops=3";
   };
   new TimelineTrack() {
      kind = "Wait";
      clip[0] = "2500 0 wait inTrigger ControlRoom";
   };
};
```

### Runners

Every running timeline is a runner with its own clock, all in one list on the server. A timeline's own runner is what
`play`, `stop`, `getTime` and the rest act on. When a sub clip starts a timeline whose own runner is busy, it starts
another runner of it, so one timeline can run several times at once: above, `DoorOpens` opens both gates together.
Runners are not saved. `%timeline.getRunnerCount()` says how many of a timeline's runners are playing, and `stop()`
stops all of them.

### Sub clips

A Sub track's clips are `time length sub <timeline> [inline|alongside] [loops=N] [map=From:To,From2:To2]`.

- **Inline** (the default): the parent's clock holds at the clip's time until the child ends, then goes on with what
  is left of the tick. Inline clips at the same time run together, and the parent waits for the last of them.
- **Alongside**: the parent goes on. The child keeps running after the parent ends or stops.
- `loops=N` plays the child N times; `loops=0` plays it for ever. Without it, the child's own `loop` fields apply.
- `map=From:To,...` retargets: the child's tracks whose target is `From`, by name or persistent id, drive `To`
  instead, and the clips' objects (a teleport's place, a wait's trigger or object) are mapped the same way. Maps pass
  down through nested children.
- The clip's length isn't used. The panel draws the clip as long as the child plays.
- **Backwards.** Crossed backwards, an inline clip plays its child backwards from its end, and the parent holds until
  the child is back at its start. Turning a parent round while it holds turns its inline children round too. An
  alongside clip crossed backwards turns round the runner it started if that is still playing; if not, it starts the
  child backwards from its end. So a door opened alongside closes again when its trigger plays the parent backwards.
- **Stop and skip.** Stopping a timeline stops what it started inline; what it started alongside goes on. Skipping
  skips the inline children it holds for first, firing their clips in time order and setting their end values, then
  the rest of the parent. Inline clips crossed during a skip start their children and skip them too, in order.
  Alongside clips crossed during a skip start their children as normal. Skipping a timeline that runs as an inline
  child, by Enter in its cutscene or by `skip()`, skips the outermost parent that holds for it.
- **Nesting.** A timeline may not start itself through its children. The panel refuses such a clip. At run time,
  nesting stops at 8 deep and the console says where:
  `Timeline: nesting stops at 8 deep: Intro > Loop > Loop > ...`.
  `%timeline.nestingChain(%child)` gives the chain a sub clip to `%child` would make, or "".

### Wait clips

A Wait track's clips are `time 0 wait <condition> <arguments>`. The timeline holds at that time until the condition is
true, checked each tick. While it waits its clock doesn't move. `%timeline.isHolding()` says whether it is waiting, for
a wait or an inline child.

| condition | true when |
|---|---|
| `inTrigger <trigger> [object]` | an object, or the named one, is in the trigger |
| `gone <object>` | the object is deleted or hidden |
| `script <function> [arguments]` | `TimelineScript::<function>(%this, %timeline, %args)` returns true |

A script wait names a method of the `TimelineScript` object, which the core scripts make; a level adds its own as
`function TimelineScript::vaultOpen(%this, %timeline, %args)`. It is called by name and never evaluates text. A
condition that can't be checked (no such trigger or function) warns once and doesn't hold. Played backwards, waits
don't hold, and a skip passes them. There is no `switches` condition: the engine has no switch object for it to read.

### In the editor

- Sub clips are violet blocks with the child's name, as long as the child plays (its length, with its own inline
  children, times its loops); alongside ones are darker. Waits are orange, with their condition beside them.
- Double-click a sub clip to open its timeline. The trail under the buttons shows how you got there
  ("Level > Alarm > DoorOpens"), and Back goes up a step. Picking a timeline from the list starts a new trail.
- Type in the box on the third row and press **Add sub** (`DoorOpens alongside map=DoorA:GateEast`) or **Add wait**
  (`inTrigger ControlRoom`) for a clip at the playhead. It goes on the selected Sub or Wait track, or the first, or a
  new one. Each is one undo. The fields row edits a sub or wait clip as it does any clip.
- A sub clip that would make the timeline start itself is refused when added or edited, and the status bar shows the
  chain.
- Scrubbing a parent previews its sub-timelines, retargeted, as they would be at that time: each child starts at its
  clip and runs on from there, holding at its own inline clips while their children play. Nothing fires. Stop puts
  them back. At the top, the playhead is the parent's own clock, so the parent's own keys after an inline clip show
  at their times while the child previews over the clip's block; when it runs, those keys come after the child ends.

## Animation clips

An Animation track's target is a shape: a `ShapeBase` (a player, an AIPlayer, a StaticShape) or a `TSStatic`. Its clips
are `time length play <sequence> [speed=1] [blend=0.25] [loop] [slot=0]`.

```
new TimelineTrack() {
   kind = "Animation";  target = "Bear";
   clip[0] = "0    0    play roar";                   // to the sequence's end
   clip[1] = "3000 4000 play idle loop speed=0.8 blend=0.4";
};
```

- The clip in force is the last one that has started. Its sequence plays at `speed` (negative plays it backwards),
  from its start. When a clip starts, the shape blends from the sequence it was playing over `blend` seconds.
- A clip of length 0 plays the sequence once, to its end: it lasts the sequence's duration over its speed, and the panel
  draws it that long. A `loop` clip of length 0 plays until the next clip.
- After a clip ends, its last frame holds. Before the track's first clip the sequence is taken off the shape.
- Played backwards, the sequence plays backwards. Seeking puts the thread where the timeline says. While a clip plays,
  the thread runs on its own and is only put back in step if it drifts by more than a tenth of a second (or by
  `setTime`), so it isn't sent to clients every tick.
- On a ShapeBase a clip drives script thread `slot` (0 to 3), as `playThread` does. The blend is a new
  `ShapeBase::transitionThread`, sent to clients so they blend too. `getThreadSequence(slot)`, `getThreadTimeScale(slot)`,
  `getThreadPosition(slot)`, `getThreadState(slot)` and `isThreadInTransition(slot)` read a thread from script.
- A TSStatic had only its `ambient` sequence. It now has `ambientSequence` (the sequence `playAmbient` plays) and
  `playSequence(name, timeScale, pos, blend)`, `stopSequence()`, `clearSequence()`, `setSequencePosition(pos)`,
  `setSequenceTimeScale(scale)`, `getSequence()`, `getSequencePosition()`, `getSequenceTimeScale()` and
  `isSequencePlaying()`, sent to clients. A clip drives its ambient thread; `slot` doesn't apply.
- `timelineSequenceInfo(%shape, %sequence)` gives "index duration cyclic cycleDistance" for a sequence, and
  `%track.getClipLength(%i)` a clip's length as it plays.

## Path clips

A Path track walks its target along a `Path`, the markers `PathCamera` and `PathShape` use. Its clips are
`time length path <Path> [speed=m/s] [seq=walk] [groundSpeed=m] [run=run runAbove=m/s runGroundSpeed=m] [ground]
[fromHere] [turn=deg/s] [bank] [upright] [blend=0.25] [slot=0]`.

```
new TimelineTrack() {
   kind = "Animation";  target = "Bear";
   clip[0] = "0 0 play roar";
};
new TimelineTrack() {
   kind = "Path";  target = "Bear";
   clip[0] = "2400 0 path PlainWalk speed=3 seq=walk run=run runAbove=5 ground fromHere turn=60";
};
```

- **The curve.** The object follows the markers in their `seqNum` order, through a Catmull-Rom curve where a marker's
  `smoothingType` is `Spline` and straight where it is `Linear` (or `Accelerate`) to the next one. A looping Path
  (`isLooping`, with three markers or more) is walked once round, back to its first marker.
- **Speed.** `speed=` walks it at that many metres a second. Without it, each stretch between two markers takes the
  first marker's `msToNext`, so the speed can change along the path. A clip with a length and no `speed=` fits the walk
  to that length, keeping the markers' proportions. With `speed=`, the clip's length isn't used. The clip lasts the
  walk, and the panel draws it that long.
- **Facing.** The object faces the way ahead and turns toward it no faster than `turn` degrees a second (180 by
  default, 0 for no limit), so a corner is a turn and not a snap. The heading is worked out every 32 ms from the
  clip's start, so scrubbing and seeking give the same heading as playing. It pitches with the slope unless `upright`.
  `bank` rolls it into turns, a quarter of the turn rate, at most 45 degrees.
- **Feet in step.** `seq` (default `walk`) plays at `speed / groundSpeed` cycles a second, so its time scale is
  `speed * duration / groundSpeed`, and its position is the distance walked over `groundSpeed`, so the feet keep
  their place in the cycle whatever the speed does. `groundSpeed` is the distance one cycle covers: typed, or else
  found from the sequence's ground transform. A typed one wins over the ground transform. With neither, the sequence
  plays at its own speed and the console says so once. Above `runAbove` m/s it switches to `run`, with its own
  `runGroundSpeed` (or its ground transform, or `groundSpeed`), blending over `blend` seconds either way.
- **Ground.** `ground` drops each point of the curve onto what is below it: terrain, a ground plane or a static shape,
  found with a ray from 25 m above the point. A climb counts in the distance walked.
- **From here.** `fromHere` walks first in a straight line from where the object is when the clip starts to the first
  marker, at the clip's speed (or the first stretch's). It turns from the way the object faced.
- **One after another.** A second path clip on the track starts where the first one left the object and turns from the
  way it faced. Between clips the object stands where the last one stopped, facing along the path. Before the track's
  first clip it is put back where it was when that clip started.
- **Backwards.** Played backwards, the object walks the path back as a rewind: it faces the way it walked and its
  sequence plays backwards.
- The walk is built once and kept until the path, its markers or the clip change, or the object moves before a
  `fromHere` clip starts.
- Clips on one track shouldn't overlap: the later one takes over where the earlier one ended.

## Scene keys

A Scene track's keys set the level's look by name: `key[0] = "0 time=0.25 fog=0.01 fogColor=0.6,0.6,0.7 wind=1
sky=30 sun=1 [ease]"`. A key names only the values it sets; each value eases between the keys that name it and holds
before the first and after the last.

| name | sets | |
|---|---|---|
| `time` | `TimeOfDay.time` | 0 to 1. Values past 1 wrap, so 0.9 to 1.1 passes midnight. |
| `fog` | `LevelInfo.fogDensity` | |
| `fogColor` | `LevelInfo.fogColor` | r,g,b with commas |
| `wind` | `ForestWindEmitter.strength` | the wind that sways forests |
| `sky` | `ScatterSky.skyBrightness` | |
| `sun` | `ScatterSky.brightness` | the ScatterSky's light |

Each value goes to the first object of its class in the level, or to the track's `target` if that is one. A value is
sent to clients only when it changes. A PostFX preset blend isn't there: presets are client scripts that set PostFX
fields, with no way to blend between two of them, so a Field track on a PostFX value is the nearest thing.
`%track.getValueAt(ms)` gives a Scene track's values in the order of the table, with fog colour as three numbers.

## The level's script

A level can bring a script for its timelines: `<level>.timeline.tscript`, next to its `.mis`
(`EmptyLevel.timeline.tscript` for `EmptyLevel.mis`). When the level loads on the server it runs, after the level's
objects exist (`timelineLoadLevelScript` in `core/clientServer/scripts/server/timeline.tscript`, called from
`loadMissionStage2`). `$Timeline::levelScript` holds its path while the level runs.

```
// EmptyLevel.timeline.tscript
function openVault(%timeline, %target, %args) { Vault.setHidden(true); }
function guardsGone(%timeline, %args) { return Guard1.isHidden() && Guard2.isHidden(); }
```

- **Script clips.** A Script track's clips are `time 0 call <function> [arguments]`. The function is called with
  `(%timeline, %target, %args)`, or for a `TimelineScript` method `(%this, %timeline, %target, %args)`. A clip names a
  function and never holds text to evaluate.
- **Script waits.** `wait script <function> [arguments]` now takes the level script's functions too, called with
  `(%timeline, %args)`, as well as `TimelineScript` methods.
- **What may be called.** A `TimelineScript` method that a script defines, or a function the level's script defines,
  checked by the file the function was compiled from. Anything else (an engine function, a global from another script,
  an inherited method such as `delete`) is refused, and the console says so once. `timelineCanCall(%name)` checks a
  name and `timelineCallableFunctions()` lists them. Event clips' `TimelineEvents` methods are held to the same rule:
  only methods a script defines.
- Played backwards a call clip doesn't call. A skip calls the ones it passes, in order.
- TorqueScript has no sandbox, so a level's script is trusted like any other script the game runs. The editor says so
  once for each level that brings one, in a message box and the console.

## The command port

Programs that drive the editor through its command port (`Tools/mcp/README.md`) can look at and play timelines:
- `timeline.list` gives every timeline's name, length, tracks, whether it's playing and its time.
- `timeline.state` gives one of them.
- `timeline.play` plays one, from where it is or from `from` (ms), backwards with `backward`.
- `timeline.stop` stops it where it is.
- `timeline.scrub` (editor only) shows the level at a time.

While the World Editor is open, play and scrub go through the timeline panel's preview, so they never edit the level,
and stop puts everything back. While the level is being played they play for real. A `timeline` event says when one
starts or ends. The port can't make or change timelines.

## How it runs

Timelines are server objects and aren't ghosted. A playing timeline ticks with the server every 32 ms and moves real
objects, which reach clients as any move does. A timeline ticks while one of its runners plays on its own; inline
children run inside their parents' ticks.

## Test

The T1 test plays timelines at fixed steps in an empty level. It checks:
- positions, rotation, brightness, colour and a field, with linear and smooth eases;
- that a refused field is left alone;
- event, hide and custom clips with their arguments;
- the end values and `onEnd`;
- playing backwards (a hide turning into a show), seeking, looping with a count;
- saving and reloading;
- a persistent-id target;
- a trigger door that opens and closes;
- `autoPlay`;
- the cost of 50 timelines.

31 checks, all passing on Vulkan with no validation errors. Fifty timelines of three tracks cost 0.155 ms a tick,
measured from script, so that includes 50 script calls a tick that normal ticking doesn't make.

The T2 test opens the World Editor on an empty level and works the panel through its script functions: Key here for an
object and a light, a track for an unnamed object, scrubbing, Play, restoring on Stop, on hiding the panel and on
closing the editor, that previews fire no clips, drags of keys and clips with undo and redo, Alt-drag copies, deleting
keys and tracks, editing a key's fields, muting, new, copy, rename and delete of timelines with undo, and that an
autoPlay timeline doesn't play in the editor. 54 checks, all passing on Vulkan with no validation errors.

The T3 test plays cutscenes in an empty level. It checks that the client's camera object is the timeline's camera,
the camera's place on the curve, its look and the field of view at fixed steps, the client's ghost of it and its field
of view, and the letterbox and skip hint on the client. It checks that forward moves don't move a locked player and do
move an unlocked one, and that a skip by Enter fires the clips left in time order across tracks and sets end values.
After the end, control, camera, field of view and first person are handed back, with the player where it was. It
plays a trigger-started cutscene with `audience = "trigger"`, and deletes a second connection mid-cutscene. In the
editor it checks Add camera, Key here on a Camera track with undo and redo, and that Preview camera moves the editor
camera on scrub and Play and that Stop puts it back. 55 checks, all passing on Vulkan with no validation errors.

The T4 test plays sub-timelines and waits in an empty level with fixed steps. It checks that an inline child holds the
parent at the clip's time and hands back the rest of the step, that alongside doesn't hold and outlives the parent,
one door timeline retargeted onto two doors at once (with its hide clip), nesting stopped at 8 deep for a timeline
that starts itself and for two that start each other, that stop stops inline children and not alongside ones, skip on
a parent (its inline child's clips in order, end values), an inline child played backwards, and each wait: `gone` by
deleting and by hiding, `script` with a global flipped, `inTrigger` with the player teleported in, waits passed
backwards and by a skip. In the editor it opens sub clips by double-click three deep, checks the trail, Back and the
trail's first step, the refused self-nesting clip on Add sub and on editing a clip, Add sub and Add wait with undo and
redo, and the preview of a child two deep, retargeted, before, during and after its clip, with no clips fired. 67
checks, all passing on Vulkan with no validation errors. T1 to T3 still pass, and fifty timelines still cost about
0.16 ms a tick.

The T5 test runs in the empty level with `EmptyLevel.timeline.tscript` written next to it for the test. It checks that
the level's script ran, which functions may be called and which are refused (a global from another script, an engine
function, `eval`), call clips with their arguments and a `TimelineScript` method, no calls backwards, and a script wait
on a level function. On an AIPlayer with the soldier shape it checks an animation clip's thread, speed and position,
the hold after its end, a loop with a length, backwards, the thread taken off before the first clip, and a blend; a
TSStatic soldier plays and holds a sequence. The soldier walks a closed 20 m square whose sides take 10 s and 4 s:
2 m/s on `Side` with a typed 1.5 m cycle, and 5 m/s on `Run` above 3 m/s, whose 5 m cycle comes from its ground
transform. At fixed steps it checks the position, the heading through a corner turning at 90 degrees a second, the
sequence and its time scale (`speed * duration / cycle`) and phase, the end facing along the path, walking back,
`fromHere` with `speed=`, a second clip after it with `turn=0`, and `ground` dropping a path 5 m up onto the ground
plane and over a barrel. A Scene track eases time of day, fog density, fog colour, sky and sun brightness and wind.
A walk in real time is screenshotted. In the editor it checks the level script warning, Add anim, Add path, Add scene
and Add call with their refusals and undo, that selecting a path clip selects its Path, the previews (a posed
sequence, the walk, the scene, no calls) and that Stop puts back the walker, the sequences and the scene. 77 checks,
all passing on Vulkan with no validation errors. T1 to T4 still pass.
