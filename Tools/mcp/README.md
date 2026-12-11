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
- The commands can't run script, start programs or read files. `mission_save` saves the open level to its own file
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

`commands` answers with what can run now: each has `name`, `needs`, `help` and `params` (`name`, `type`,
`optional`, and `values` for an enum). Types are `string`, `number`, `vec3` (three numbers), `number|vec3`, `bool`
and `enum`.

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

New commands go in `Templates/BaseGame/game/tools/worldEditor/scripts/commandPort.ed.tscript`: one `cpCommand(name,
needs, params, help)` line and a `CommandPort_<name with _ for .>(%args)` function that reads `%args.j_<param>` and
returns JSON (build it with `cpNew()`, `j_` fields and `cpDone()`), or calls `cpFail(text)`.
