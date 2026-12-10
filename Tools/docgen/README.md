# Torque3D script reference generator

```
node Tools/docgen/build-docs.js --in path/to/scriptapi.json
```

Node 22, no npm packages. It reads the engine's script API export (`scriptapi.json`, format in [schema.md](schema.md),
written by `exportScriptAPI()`) and writes a static HTML reference. A full export (~460 classes, ~2,600 methods and
functions) takes a second or two.

| Option | Default | What it is |
|---|---|---|
| `--in` | `Tools/docgen/scriptapi.json` | the API export |
| `--out` | `Tools/docgen/out/` | the output folder; replaced on every run (it refuses to clear a non-empty folder it didn't write) |
| `--scripts` | `Templates/BaseGame/game` | the script folder scanned for "Used in" and the example checks; `none` skips it |

To try it without an engine build: `node Tools/docgen/build-docs.js --in Tools/docgen/test/fixture.json --out /tmp/docgen-test`.

## What it writes

| Path | What it has |
|---|---|
| `index.html` | overview, counts, the categories |
| `class/<name>.html` | one page per class: kind, lede, inheritance chain, description, derived classes, then Fields (by group), Methods and Callbacks, each with the parent classes' members in collapsed "Inherited from X" lists |
| `fn/<name>.html` | one page per global function (namespaced ones are `fn/ns--name.html`) |
| `enum/<name>.html` | one page per enum or bitfield: values, and the fields of that type |
| `variables.html` | every global variable, grouped by prefix (`$pref::Video::` ...) |
| `cat/<group>.html`, `categories.html` | one page per `@ingroup` category; items without one are in "Other" |
| `classes.html`, `functions.html`, `enums.html` | the class tree and the full lists |
| `search-index.js`, `docs.js`, `docs.css` | the search box (classes, `Class::member`, functions, variables, enums; press `/`) and the look |
| `claude/*.md`, `claude/INDEX.md` | the same reference as plain Markdown for Claude: one file per category, each item under `### Name`, members under `#### Class::member` |
| `checks.json`, `internal/checks.html` | the example checks (below) |

Every run also checks that each link on each page points to a page and `#id` that exist, and prints the result.

## Where each page's content comes from

- **Names, types, signatures, argument counts, field groups, kinds, parents:** the export.
- **Text:** the doc strings in the export, parsed here. Understood: `@brief` (the lede; without it, the first paragraph),
  `@param`, `@return(s)`, `@see`, `@ingroup` (the category), `@internal` and `@deprecated` (a badge), `@note` / `@warning`,
  `@li`, `@section` / `@name` (a small heading), `@code` ... `@endcode`, `@verbatim`, `@tsexample` ... `@endtsexample`,
  and inline `@a`, `@b`, `@c`, `@p`, `@ref`, `@link`. Any other tag is shown as plain text.
- **Links in text:** `@see`, `@ref` and any CamelCase word or `Class::member` that names a class, member, function, enum,
  enum value or variable in the export.
- **Examples:** the `@tsexample` blocks of each doc string. The export's `examples` list adds whether each one parses;
  one that doesn't is shown with the compiler's message.
- **Used in:** call sites in the script folder (`*.tscript`, `*.gui`), found by one pass over every file: `name(` for a
  global function, `.name(` (and `Class::name(`) for a method, `function X::name(` for a callback. Up to 8 are shown as
  `file:line` and the line; the count gives the rest. Method sites are by name only: the receiver's class isn't known.
  Calls inside a string that is itself a call (`command = "Canvas.popDialog(X);"` in a `.gui`) count too.

## The example checks

`checks.json` and `internal/checks.html` list, for every example:

- **Doesn't parse:** the export's `syntaxOk: false`, with its error.
- **Unknown function:** a call `name(` that is not an engine function, not defined in the scripts and not defined in the
  example itself. `Ns::name(` is checked the same way when `Ns` is a function namespace in the export.
- **Argument count:** a call whose argument count is outside `minArgs`..`maxArgs`. Only when the name matches exactly
  one function, and no script defines one of the same name. `%x.name(` is checked only when exactly one class has a
  method of that name and no script defines a method of that name; `Class::name( %obj, ... )` counts the object
  (except for a static method). A function with `maxArgs` below 0, `maxArgs` 0 with `minArgs` above 0 (the old
  engine's "no limit"), or `...` in its prototype takes any number above its minimum.

The run prints one summary line. The checks are static: nothing is run, and no engine is needed.

## Adding content

- **Better text for an item:** edit its doc string in the engine source (`ConsoleDocClass`, `DefineEngineMethod`,
  `addField` ...), re-export, and rerun. The doc strings are the only source of text.
- **A category:** add `@ingroup Name` to the item's doc string.
- **An example:** add a `@tsexample` ... `@endtsexample` block to the doc string; the exporter parses it and this
  generator checks its calls.
- **The look:** `docs.css` and `docs.js` here are copied into every output.
- **The test fixture:** `test/fixture.json` follows `schema.md` with doc strings modelled on the engine's own; it holds
  one example that doesn't parse, one unknown call and two wrong argument counts, so the checks have something to find.
