# Descriptions

Hand-written descriptions for script API items whose engine doc string is empty or only a fragment.
`build-docs.js` merges them in; the engine source is not changed. One file per category
(`@ingroup` name, or `Other`), e.g. `gameObjects.json`:

```json
{
  "SceneObject.position": "Where the object is in the world, in metres, as \"x y z\". ...",
  "SceneObject::getParent": "...",
  "Player": "...",
  "getTerrainHeight": "...",
  "$pref::Video::displayDevice": "...",
  "GFXBlend": "..."
}
```

Keys: `Class`, `Class.field`, `Class::method` (callbacks too), `function` or `Namespace::function`, `$variable`,
`Enum`. A key must name an item in `scriptapi.json`; the generator reports keys that don't.

## Style

- Plain English for game developers who script Torque3D, not engine programmers. Short sentences.
- 1–3 sentences for a field or method, up to a short paragraph for a class. Start with what it is or does,
  not "This field..." or "Returns..." boilerplate: "Where the object is in the world." / "Mounts an image
  to a slot on the shape."
- Say what the code says and nothing else. Read the C++ (the field's `addField` and where the member is used;
  the method's body) before writing. Give units, ranges, defaults and side effects when the code shows them
  (default from the constructor; clamps in `onAdd`/`setField`/`inspectPostApply`). Never guess: if the
  code doesn't make it clear, leave the item out and list it in your report.
- Name related items with backticks, using their keys: `ShapeBase::mountImage`, `GameBase.dataBlock`.
- Don't repeat the type or signature; the page shows them. Don't restate a parameter list.
- Mention when something only works on the server or the client, needs a datablock, or is editor-only, when
  the code shows it.
- US or UK spelling: follow the engine (`color` in identifiers; prose may say colour). Keep it consistent
  within a file: use "color".
- No marketing words, no "simply", "easily", "powerful".
