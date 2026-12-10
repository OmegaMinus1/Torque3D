# scriptapi.json

`exportScriptAPI("path/scriptapi.json")` (Engine/source/console/engineDocJSON.cpp) writes the engine's
TorqueScript API as one JSON file. `Tools/docgen/build-docs.js` reads it and writes the reference site.

Doc strings are passed through raw: they hold Torque's Doxygen-style markup (`@brief`, `@param`,
`@return`, `@see`, `@ingroup`, `@tsexample` ... `@endtsexample`, `@internal`, `@note`, `@code`, ...).
The generator parses that markup; the exporter doesn't.

```jsonc
{
  "format": 1,
  "engine": { "version": "4.1", "appName": "Torque3D", "exportedAt": "2026-12-10T12:00:00Z" },

  "classes": [
    {
      "name": "PointLight",
      "parent": "LightBase",            // "" for a root class
      "doc": "@brief ...",              // the ConsoleDocClass text; "" when none
      "kind": "netobject",              // "object" | "netobject" | "datablock" | "event"
      "fields": [
        {
          "name": "radius",
          "type": "float",              // the console type's script-facing name
          "group": "Light",             // the addGroup() it sits in; "" when none
          "count": 1,                   // element count (arrays > 1)
          "doc": "Controls the falloff of the light emission",
          "protected": false            // registered with addProtectedField
        }
      ],
      "methods": [
        {
          "name": "setLightEnabled",
          "returns": "void",
          "args": "( bool state )",     // prototype argument list as the engine prints it
          "minArgs": 1,                 // script-visible counts, excluding %this
          "maxArgs": 1,
          "static": false,              // DefineEngineStaticMethod
          "doc": "@brief ..."
        }
      ],
      "callbacks": [
        { "name": "onAdd", "returns": "void", "args": "( SimObjectId obj )", "doc": "..." }
      ]
    }
  ],

  "functions": [                        // global functions, plus functions in a non-class namespace
    {
      "name": "getTerrainHeight",
      "namespace": "",                  // "" for global; else e.g. "Math"
      "returns": "bool",
      "args": "( Point2I position )",
      "minArgs": 1, "maxArgs": 1,
      "doc": "@brief ..."
    }
  ],

  "variables": [                        // Con::addVariable globals
    { "name": "$pref::Video::displayDevice", "type": "string", "doc": "..." }
  ],

  "enums": [
    {
      "name": "GFXBlend",
      "doc": "...",
      "bitfield": false,
      "values": [ { "name": "GFXBlendZero", "value": 1, "doc": "" } ]
    }
  ],

  "examples": [                         // every @tsexample block found in any doc string above
    {
      "owner": "PointLight::setLightEnabled",   // Class::member, a function name, or a class name
      "index": 0,                       // n-th example of that owner
      "code": "%light.setLightEnabled( false );",
      "syntaxOk": true,                 // parsed (not executed) by the TorqueScript compiler
      "error": ""                       // the parser's message when syntaxOk is false
    }
  ]
}
```

Notes
- Ordering: classes, functions, variables and enums sorted by name (case-insensitive), so diffs between
  exports stay small.
- A class lists only the members it declares itself; inherited ones are found through `parent`.
- Strings are UTF-8 with JSON escapes; no trailing commas.
