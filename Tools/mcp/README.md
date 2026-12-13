# The World Editor's command port, and an MCP server for it

Other programs on the same computer can drive the World Editor: a script, a tutorial, or an AI assistant through
MCP. They all talk to one thing, the command port, which the game opens on 127.0.0.1 only.

## Switching it on

It's off until you switch it on:

- `Torque3D -commandPort` (port 7311), or `Torque3D -commandPort 7312` for another;
- `commandPortStart();` in the console (`commandPortStop();` closes it, and disconnects everyone);
- `$pref::WorldEditor::commandPort = true;` (and `$pref::WorldEditor::commandPortNumber`) to have it on at start.

The console then says `Command port: listening on 127.0.0.1:7311`. Nothing on the network can connect, whatever
`$pref::Net::BindAddress` says.

## An AI assistant

`torque3d_mcp.py` is an MCP server (Python 3.8 or later, nothing to install). For Claude Code:

    claude mcp add torque3d -- python3 /full/path/to/Tools/mcp/torque3d_mcp.py

or in a project's `.mcp.json`:

```json
{ "mcpServers": { "torque3d": { "command": "python3", "args": ["/full/path/to/Tools/mcp/torque3d_mcp.py"] } } }
```

Add `"--port", "7312"` to the args for another port.

Every command is a tool, named with `_` for `.` (`scene.info` is `scene_info`). The tools follow what can run: with
a level loaded the assistant sees the viewing tools and `editor_open`; once the editor is open, the editing tools
appear; once something is selected, `delete` and `duplicate`. The server tells the assistant each time the list
changes (`notifications/tools/list_changed`). One more tool, `connect`, is always there, so starting order doesn't
matter: if the game isn't running yet, start it with `-commandPort` and ask the assistant to connect.

Every edit is an undo step in the editor, like your own: Ctrl+Z takes back what the assistant did, one step at a
time.

## What's safe

- Local only, and off until switched on.
- The commands can't run script, start programs or read files. The only fields they set are asset fields (see
  "Swapping assets"), and what they read leaves script out. `mission_save` saves the open level to its own file
  and `screenshot` writes a PNG into `screenshots/` under the game folder; nothing else writes.
- Don't build on the telnet console for this: that evaluates any script it's sent.

## The protocol

TCP on 127.0.0.1, one JSON object a line (UTF-8, ending in a line feed) each way.

Asking: `{"id": 1, "cmd": "place", "args": {"shape": "FPSGameplay:barrelred_unbk", "position": [2, 0, 3]}}`.
`id` is anything and comes back with the answer; `args` may be left out.

Answers: `{"id": 1, "ok": true, "result": {...}}` or `{"id": 1, "ok": false, "error": "place needs ..."}`.

Events come whenever they happen, with no `id`:

| Event | When | `data` |
|---|---|---|
| `hello` | on connecting | `{"app": "torque3d-world-editor", "protocol": 1, "port": 7311}` |
| `selection` | the selection changed (by anyone) | `{"kind": "object", "id": .., "name": .., "type": .., "count": ..}` or `{"kind": "none"}` |
| `commands` | what can run changed | none: ask `commands` again |
| `scene` | the object count or the undo steps changed | `{"loaded": true, "objects": 716, "undo": 3}` |
| `play` | play started or stopped (the editor closed or opened, by anyone) | `{"playing": true, "player": "x y z"}` |
| `loaded` | a level was loaded | `{"level": "data/.../Pacific.mis", "objects": 716, "markers": 4}` |
| `timeline` | a timeline started or ended (or its editor preview did) | as `timeline.state` gives it |

`commands` answers with what can run now: each has `name`, `needs`, `help` and `params` (`name`, `type`,
`optional`, and `values` for an enum). Types are `string`, `number`, `vec3` (three numbers), `number|vec3`, `bool`,
`enum` and `json` (a JSON object).

Units: metres with Z up, angles in degrees, colours 0 to 1.

## The commands

"Needs": *any*; *mission* (a level loaded); *editor* (the World Editor open); *selection* (something selected).
`?` marks an optional argument. `object` is an id or a name; left out, it's the first selected object.

| Command | Needs | Arguments | What it does |
|---|---|---|---|
| `commands` | any | | what can run now |
| `scene.info` | any | | the level, object count, the selection, undo and redo counts |
| `screenshot` | any | `name?` | save the window as `screenshots/<name>.png` |
| `editor.open` | mission | | open the World Editor, as F11 does |
| `objects.list` | mission | `class?`, `name?` (pattern), `limit?` | the level's objects |
| `object.info` | mission | `object?` | id, name, type, position, rotation, scale, shape |
| `camera.info` | mission | | where the camera is and where it looks |
| `camera.set` | mission | `position`, `yaw?`, `pitch?` | put the camera there |
| `select` | editor | `object`, `add?` | select an object |
| `select.clear` | editor | | select nothing |
| `place` | editor | `shape` (a ShapeAsset id), `position`, `yaw?`, `scale?`, `name?` | place a TSStatic |
| `light.add` | editor | `kind` (point, spot), `position`, `color?`, `brightness?`, `range?`, `name?` | add a light |
| `move` | editor | `object?`, `position?` or `by?` | move to, or by |
| `turn` | editor | `object?`, `rotation?`, `yaw?` or `by?` | turn (yaw and by are about Z) |
| `size` | editor | `object?`, `scale` | set the scale |
| `undo`, `redo` | editor | | the editor's undo and redo |
| `mission.save` | editor | | save the level |
| `delete` | selection | | delete the selection |
| `duplicate` | selection | `by?` (default 1 0 0) | copy the selection, moved by an offset |
| `object.get` | mission | `object?` | an object's id, class, name and fields, as text |
| `object.set` | editor | `object?`, `field`, `value` | swap one of its assets for another of the same kind; an undo step |
| `marker.list` | mission | | the spawn points, waypoints and camera bookmarks: index, name, kind, position, yaw |
| `marker.go` | editor | `name?` or `index?` | select a marker and fly the camera to it |
| `play.start` | mission | `from?` player, here or spawn; `spawn?` | close the editor and play: where the player was, at the camera, or at a spawn point |
| `play.stop` | mission | | open the editor again |
| `play.state` | any | | whether the level is being played, and where the player is |
| `scene.get` | mission | `object?`, `selection?` | the level's objects as JSON (or one object or group, or the selection) |
| `scene.swap` | editor | `scene` | swap assets across the level from JSON as `scene.get` gives it; one undo step |
| `timeline.list` | mission | | the level's timelines: name, length, tracks, whether each is playing and its time |
| `timeline.state` | mission | `name` | one timeline's time, length, whether it's playing, its direction |
| `timeline.play` | mission | `name`, `from?` (ms), `backward?` | play it; in the editor this is the timeline panel's preview |
| `timeline.stop` | mission | `name` | stop it where it is; in the editor, stop the preview and put everything back |
| `timeline.scrub` | editor | `name`, `time` (ms) | show the level at that time in the timeline panel (a preview) |

### Timelines

The `timeline.*` commands play and look at the level's timelines; they don't make or change them, so the rule that the
port only swaps assets still holds. Timelines are made and keyed in the editor's timeline panel (see
`Engine/source/T3D/timeline/README.md`). While the World Editor is open, `timeline.play` and `timeline.scrub` are the
panel's preview: they show the level at a time without editing it, and `timeline.stop` puts everything back. While
the level is being played, `timeline.play` and `timeline.stop` play the timeline for real.

### Swapping assets

The port changes an object's content only by swapping its assets: a field that names a shape, animation, material,
image, sound or cubemap asset can be set to another declared asset of the same kind. Nothing else can be set, and
nothing is added or removed except by `place`, `light.add`, `duplicate` and `delete`.

`object.get` gives an object's fields as a level file keeps them (those not at a new object's value), as text:
`{"id": 4123, "class": "TSStatic", "name": "Crate1", "fields": {"position": "2 0 3", "shapeAsset":
"FPSGameplay:barrelred_unbk"}}`. An array field's elements are `field[i]`. `object.set` swaps one:

    {"cmd": "object.set", "args": {"object": "Crate1", "field": "shapeAsset", "value": "FPSGameplay:barrelgreen_unbk"}}

`scene.get` gives many objects as JSON, `{"objects": [{"id", "class", "name", "fields", "objects": [...]}]}` (a
group's objects in its `objects`), and `scene.swap` takes that back: each object, found by its id or else by its
name, and only if it's of the same class, takes the asset fields given for it. Other fields are ignored, so a program
can `scene.get` the level, change the assets it wants (a new rock everywhere, the night versions of the materials)
and hand it all back as one undo step. The answer counts what was swapped, unchanged and ignored, and lists
problems (an object not found, an asset not declared or of the wrong kind).

`object.get` and `scene.get` leave out script: command fields, fields that are run as script (a spawn sphere's
`spawnProperties` and `spawnIf`), and dynamic fields.

New commands go in `Templates/BaseGame/game/tools/worldEditor/scripts/commandPort.ed.tscript`: one `cpCommand(name,
needs, params, help)` line and a `CommandPort_<name with _ for .>(%args)` function that reads `%args.j_<param>` and
returns JSON (build it with `cpNew()`, `j_` fields and `cpDone()`), or calls `cpFail(text)`.
