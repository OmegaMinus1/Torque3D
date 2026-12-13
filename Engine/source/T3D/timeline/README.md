# Timelines

Named sequences of keys and clips, saved in the level, that run on the server: doors that open when you walk in,
lights that dim, an event at a time. The design, and what comes after this first step, is in [DESIGN.md](DESIGN.md).
Steps T1, the runtime, T2, the editor panel, T3, cameras and cutscenes, and T4, sub-timelines and waits, are done.
Animation, path and scene tracks (T5) are still to come.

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
