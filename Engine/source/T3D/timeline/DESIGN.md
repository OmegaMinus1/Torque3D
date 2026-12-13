# Timelines and sub-timelines for Torque3D and its editor: design (for approval)

Written 2026-12-13. Steps T1 to T6 are built; [README.md](README.md) says how they work as built, and section 12
lists where they differ from this design. Timelines let a level sequence
things over time without writing code: cutscenes, doors that open and lights that dim when a trigger fires, an alarm
used in many places and edited once.

This is our own system. Verve, the third-party sequencer whose sources sit in `Engine/source/Verve` (with its editor
in `tools/VerveEditor`), is not compiled into the fork and is left as it is: nothing here uses or changes it.

It builds on what Torque3D already has:
- objects that move on the server and interpolate on clients;
- `Trigger` and its datablock callbacks;
- `Camera` and `GameConnection`'s control object;
- `SFXSource` and sound assets;
- `TimeOfDay`, `ScatterSky` and `LevelInfo`;
- `persistentId`, which every object can carry;
- the editor's `UndoManager`;
- the command port.

## 1. What a timeline is

A `Timeline` is a named object saved in the level (`.mis`), with its own clock. It holds **tracks**, which are
`TimelineTrack` children. Each track has a target (an object, a light, the camera, the level) and **keys** or
**clips** at times. A timeline lasts as long as its last key, or a length you set. It can loop, a number of times or
for ever, and can play backwards.

| Track | Holds | Drives |
|---|---|---|
| Camera | position, look and field of view keys, eased: the cutscene camera | a server `Camera` the clients look through, and `GameConnection::setControlCameraFov` |
| Object | position, rotation and scale keys for one object | `SceneObject::setTransform` / `setScale`; networked as a move is now |
| Animation | clips: play a sequence on a shape (thread, speed, blend) | `ShapeBase` threads; `TSStatic`'s ambient sequence |
| Path | clips: an object follows a `Path` (see 1a) | `SimPath` and its `Marker`s; the Object and Animation tracks' code |
| Light | brightness, colour and range keys | `LightBase` fields, sent to clients through its existing update |
| Field | keys for one plain number, colour or point field of an object | `setDataField` plus `inspectPostApply`; script and command fields can't be chosen (see 6) |
| Scene | time of day, fog, wind, the sky's brightness, a PostFX preset blend | `TimeOfDay`, `LevelInfo`, `ScatterSky`, PostFX |
| Events | instant clips: a message or caption, a sound, teleport, hide or show, spawn from a `SpawnSphere`, a trigger on or off, damage, end the level | existing engine calls |
| Sub-timeline | a clip that starts another timeline (see 2) | the runner |
| Wait | holds the timeline until something is true: an object is in a trigger, an object is gone, a script function returns true | the runner |
| Script | a clip that calls a function from the level's script (see 6) | TorqueScript |

Between keys, each value eases: linear, smooth (in and out), or a step. The default is smooth. Rotations ease along the
shortest way (quaternion slerp). Camera and object positions can follow a curve through their keys (Catmull-Rom, as
`CameraSpline` does) instead of straight lines.

## 1a. Path tracks: walking a creature along a path

The case is a creature that roars, then walks off across the plain: an animation clip, then a path clip.

- A path clip names a `Path` in the level (its `Marker`s, as `PathCamera` and `PathShape` use) and a speed in metres a
  second, or a length in time. The speed can change along the path, read from each marker's `msToNext`, or eased with
  speed keys on the clip.
- The object is placed on the curve through the markers (Catmull-Rom, or straight between them as a marker's
  `smoothingType` says) and **turns to face along it**. Turning is eased, with a most degrees a second, so a corner
  is a turn and not a snap. Optional banking for flyers, and a pitch that follows the slope or stays upright.
- **Feet in step.** A path clip names a sequence (`walk`, `run`) and that sequence's ground speed: the distance one
  cycle covers, found from the shape's ground transform when it has one, or typed. The sequence plays at
  `speed / groundSpeed`, so the feet don't slide when the speed changes. Above a speed you set, it switches to a
  second sequence (walk to run) with a blend.
- **Ground.** "Stick to the ground" drops each point onto the terrain or the objects below, so a path can be drawn
  roughly over hills.
- A path clip can start where the object is: it walks to the path's first marker, then follows it.
- At its end the object stays where it stopped, facing along the path, and the next clip (an idle, another roar)
  carries on from there. Played backwards, it walks the path back.
- In the editor, scrubbing a path clip walks the object along the path. Selecting the clip shows the path and its
  markers in the view, to edit with the existing path tools.

## 2. Sub-timelines (nesting)

- A sub-timeline clip starts a named timeline either **inline**, where the parent holds until it ends so the clip is
  as long as the child, or **alongside**, where the parent goes on. A loop count is optional.
- Every running timeline is its own **runner** with its own clock, all in one list on the server. Nesting is runners
  starting runners. So one timeline ("door opens", "alarm") can be used in many places and edited once.
- A sub-timeline clip can **retarget**: "door opens" written for `DoorA` can play on `DoorB`. The clip maps the
  child's targets to others.
- A timeline may not start itself through its children. The editor refuses such a clip. At run time nesting stops at
  8 deep, and the console says where.
- Stopping a timeline stops what it started inline. Runners it started alongside go on.

## 3. What starts one

- **A trigger.** A `Trigger` gets a `timeline` field. Entering starts the named timeline. `timelineOnce` plays it
  only the first time. `timelineReverse` plays it backwards when the last object steps out, so a door can close
  behind you. The datablock's callbacks still run as before.
- **Level start.** A timeline marked `autoPlay` runs when the level has loaded on the server: an intro.
- **Another timeline**, through sub-timeline clips.
- **Script.** `Intro.play()`, `stop()`, `pause()`, `setTime(ms)`, `reverse()`, and `timelinePlay("Intro")` by name.
  Callbacks `onStart`, `onEnd` and `onLoop`, plus `onEvent(%name)` for an event clip with a name.
- **The command port.** `timeline.list`, `timeline.play`, `timeline.stop` and `timeline.state` (see 9).

## 4. Cutscenes

A timeline with a camera track takes the camera while it runs. When it ends, it gives each client back its control
object where they were. Per timeline you choose:
- **Who sees it:** every client, or only the client whose object fired the trigger.
- **Letterbox:** black bars, drawn by a small client GUI turned on through `commandToClient`.
- **Locked input:** the player's moves are ignored while the camera is taken.
- **Skipping:** allowed or not. A skip (Enter, since Escape is the game's pause menu) sends
  `serverCmdTimelineSkip`. That jumps to the end with every track's last value applied and every event clip that
  hadn't fired yet fired in order. Skipping never leaves a door half open or a sound clip half started.

## 5. Networking

Timelines are server objects and are not ghosted. The runner ticks with the server (`ITickable`, every 32 ms) and moves
real objects, which reach clients the way every other move does, interpolated. A camera track moves a server `Camera`
whose transform the clients interpolate between ticks, so a 32 ms tick doesn't show. Only the letterbox, captions and
the skip prompt are client-side, through `commandToClient`. A dedicated server runs timelines the same way.

## 6. The level's script

- A level can name a script, `<level>.timeline.tscript`, next to its `.mis`. It is executed when the level loads.
  Script clips and Wait conditions call functions from it by name.
- Script clips may only call functions in the `TimelineScript::` namespace, or ones the level script defines.
  A clip names a function, never code to evaluate. The editor lists the ones that exist.
- Field tracks can't pick `TypeCommand` fields or ones whose names sound like script (command, script, callback,
  eval, spawnProperties, spawnIf). That's the same filter the command port uses for content swaps, so a level from
  elsewhere can't hide script in a timeline.
- TorqueScript has no sandbox, so a level's script is trusted like any other script the game runs. The editor says
  so when a downloaded level brings one.

## 7. The timeline panel (the editor)

- **The panel.** A strip docked under the 3D view in the World Editor. It can be dragged taller and hidden (`T`, or
  View > Timeline). On the left are the tracks with their targets, each with a solo, a mute and a lock. On the right
  is a time ruler, with keys as diamonds and clips as blocks. The selected timeline is picked from a list on the
  strip.
- **Drawing it:** a new C++ control, `GuiTimelineCtrl`, draws the ruler, rows, keys, clips and playhead with
  `GFXDrawUtil`. It takes mouse drags and sends script callbacks (`onKeyMoved`, `onScrub`, `onClipOpened` …). The
  panel's buttons and lists are ordinary GUI controls.
- **Scrubbing** the ruler moves the level in the editor: the editor's own server objects are set to their values at
  the playhead, so a cutscene is set by eye. The editor camera follows the camera track only if "preview camera" is
  on. Play, pause and a loop region work in the editor too. When you stop, everything is put back where it was before
  scrubbing, so scrubbing never edits the level.
- **"Key here"** (`K`) adds a key for the selection at the playhead. It records the object's transform, the light's
  values, or the editor camera's view for a camera track (as camera bookmarks do now). Dropping an object from the
  scene tree onto the panel makes a track for it.
- **Editing keys.** Keys and clips drag in time, Shift adds to the selection, and Alt-drag copies. A box select works
  too. A key's value, ease and curve are edited in the Inspector, which shows the selected key or clip.
- **Sub-timelines.** Double-clicking a sub-timeline clip opens that timeline, with a trail at the top
  ("Level > Intro > Door opens") to go back.
- **The list of timelines.** Timelines show in the scene tree under a `Timelines` group, and on the panel:
  new, copy, rename, delete.
- **Undo.** Every change is an undo action in the editor's `UndoManager`: one for a drag, one for a key, one for a
  track.
- **Playing.** "Play from here" (the editor's play-test) starts a timeline at the playhead in the running game.

## 8. Saved

A `Timeline` is saved in the `.mis` like any object:

```
new Timeline(Intro) {
   length = "12000";            // ms; 0 = up to the last key
   loop = "0";  autoPlay = "1";
   cutscene = "1";  letterbox = "1";  lockInput = "1";  skippable = "1";  audience = "all";
   new TimelineTrack() {
      kind = "Object";  target = "<the object's persistentId>";  label = "Gate";
      key[0] = "0 1.0 2.0 0.5 0 0 1 0 smooth";      // time, value…, ease
      key[1] = "4000 1.0 2.0 4.5 0 0 1 0 smooth";
   };
   new TimelineTrack() {
      kind = "Events";
      clip[0] = "1500 0 sound FPSGameplay:gate_open";  // time, length, what, its arguments
   };
};
```

Targets are saved by `persistentId`, with the object's name as a fallback, so renaming or moving an object doesn't
break a track. Timelines are scene-wide: a SubScene can hold its own, which start when it loads.

## 9. The command port

- `timeline.list` (mission): names, lengths, whether each is playing.
- `timeline.play`, `timeline.stop`, `timeline.state` (mission).
- `timeline.scrub` (editor): set the playhead.
- While the editor is open, `timeline.play` and `timeline.scrub` are the timeline panel's preview, and
  `timeline.stop` puts everything back. A plain `timeline.play` plays forwards; `backward` plays it backwards.
- A `timeline` event says when one starts or ends.

None of these edit the level, so the port's "only swap assets" rule still holds. Timelines are made and keyed in the
editor.

## 10. Build order

Each step gets its own commits, a test, and a README section.

1. **T1, the runtime.** `Timeline`, `TimelineTrack`, the runner, the Object, Light, Field and Events tracks with
   easing, `autoPlay`, the Trigger fields, the script API and callbacks, saving in `.mis`. Its test is a script test
   level, `-timelineTest`, that plays a timeline at a fixed tick and checks values against the expected ones.
2. **T2, the panel.** `GuiTimelineCtrl`, the editor strip, tracks, keys, scrubbing, Key here, the Inspector for keys,
   undo.
3. **T3, cutscenes.** Camera tracks with curves and field of view, letterbox, locked input, skip, audience.
4. **T4, nesting and waits.** Sub-timelines, inline and alongside, retargeting, and Wait tracks.
5. **T5, more tracks.** Animation, Path and Scene tracks, the level's script, and Script clips. The path test walks a
   shape around a closed path at two speeds and checks its position, heading and sequence rate at fixed ticks.
6. **T6, the port.** The `timeline.*` commands and the event, plus the MCP README.

A running timeline costs a few runners a tick: the test checks that 50 runners stay under 0.1 ms a tick.

## 11. Not in this design

- Recording a live play into keys ("record mode"). It could come after T2.
- Audio scrubbing, or audio waveforms on the ruler.
- A curve editor for eases beyond linear, smooth and step.
- Bringing in Verve's `.vsf` sequences.

## 12. Where T5 differs

- **Path speed.** The speed comes from `speed=`, the markers' `msToNext`, or a clip length the walk is fitted to.
  Speed keys on a clip aren't built.
- **Ground speed.** A typed `groundSpeed` wins over the shape's ground transform, which is used when none is typed.
- **Backwards.** A path played backwards is a rewind: the object faces the way it walked and its sequence plays
  backwards, rather than turning round.
- **Retargeting.** A sub clip's map retargets a path clip's object, not the Path it names.
- **Accelerate.** A marker whose `smoothingType` is `Accelerate` is walked straight, like `Linear`; the speed is the
  clip's.
- **Scene.** Wind is `ForestWindEmitter.strength`. There is no PostFX preset blend: presets are client scripts with no
  way to blend two of them. Sub-timelines' Scene tracks aren't previewed in the editor.
- **The editor's list.** Add call refuses a function it can't call and lists the ones it can in the status bar, rather
  than offering a list to pick from.
