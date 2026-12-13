# Timelines

Named sequences of keys and clips, saved in the level, that run on the server: doors that open when you walk in,
lights that dim, an event at a time. The design, and what comes after this first step, is in [DESIGN.md](DESIGN.md).
Steps T1, the runtime, and T2, the editor panel, are done. Cutscene cameras (T3), sub-timelines and waits (T4), and
animation, path and scene tracks (T5) are still to come.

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

- `%timeline.play([fromMs])`, `playBackward()`, `stop()`, `pause()`, `reverse()`.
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

## How it runs

Timelines are server objects and aren't ghosted. A playing timeline ticks with the server every 32 ms and moves real
objects, which reach clients as any move does. A timeline that isn't playing doesn't tick.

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
