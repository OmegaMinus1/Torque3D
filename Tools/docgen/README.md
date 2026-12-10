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
| `--descriptions` | `Tools/docgen/descriptions/` | the hand-written descriptions (`*.json`); `none` skips them |
| `--source-url` | the `origin` remote, as `https://` | the repository that shipped-file links point to; `none` writes paths without links |
| `--source-ref` | `git rev-parse HEAD` | the commit those links are pinned to (a warning says so if no remote branch has it yet) |

To try it without an engine build: `node Tools/docgen/build-docs.js --in Tools/docgen/test/fixture.json --out /tmp/docgen-test --descriptions none`.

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
| `claude/SHIPPED.md` | the shipped objects as Markdown, each under `### Name (Class)` |
| `claude/*.md`, `claude/INDEX.md` | the same reference as plain Markdown for Claude: one file per category, each item under `### Name`, members under `#### Class::member` |
| `shipped.html` | every `ShaderData`, `PostEffect`, `CustomMaterial` and `Material` the template's scripts declare (`shipped.js` reads them): where each is declared, its shader files and fields, child effects, what uses it; links go to the repository at the pinned commit. Shader files that don't exist, or exist only under another capitalisation, are flagged at the top. The four class pages get a "Shipped examples" section pointing here |
| `checks.json`, `internal/checks.html` | the example checks, description keys that match nothing, and coverage (below) |
| `internal/thin.json` | every item still without prose (key, kind, category, current text), for planning descriptions |

Every run also checks that each link on each page points to a page and `#id` that exist, and prints the result.

## Where each page's content comes from

- **Names, types, signatures, argument counts, field groups, kinds, parents:** the export.
- **Text:** a hand-written description from `descriptions/*.json` when the item has one (see below); otherwise the
  doc strings in the export, parsed here. Understood: `@brief` (the lede; without it, the first paragraph),
  `@param`, `@return(s)`, `@see`, `@ingroup` (the category), `@internal` and `@deprecated` (a badge), `@note` / `@warning`,
  `@li`, `@section` / `@name` (a small heading), `@code` ... `@endcode`, `@verbatim`, `@tsexample` ... `@endtsexample`,
  and inline `@a`, `@b`, `@c`, `@p`, `@ref`, `@link`. A block tag run on from the sentence before (`... position.@param
  pos ...`, common in the engine) starts a new line. `@hide` is ignored; any other tag is shown as plain text.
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

## Descriptions

`descriptions/*.json` hold hand-written text for items whose engine doc string is empty or a fragment; format, key
forms and style are in [descriptions/README.md](descriptions/README.md). Keys: `Class`, `Class.field`, `Class::method`
(callbacks too), `function` or `Ns::function`, `$variable`, `Enum`; matched without regard to case.

- A description replaces the engine doc's prose: its first paragraph becomes the lede (and the summary in lists and
  search), the rest follow. Everything structured in the engine doc stays: parameters, returns, examples, `@see`,
  notes, code blocks and lists. Described items look the same as the others.
- Text in backticks that names an item (by its key, or `Class::member`) becomes a link; other backticked text is code.
  In the Markdown copy the description is used as it is.
- Keys that match no item (typos), duplicates across files and files that aren't valid JSON are printed as a warning and
  listed in `checks.json` (`descriptions`) and on `internal/checks.html`.

**Coverage:** an item has prose when it has a description, or when its engine doc has at least 40 characters of prose
(lede, paragraphs, list items; not parameters or examples). The run prints the count; `internal/checks.html` and
`checks.json` (`coverage`) break it down by kind, and `internal/thin.json` lists every thin item with its current text.

## Adding content

- **Better text for an item:** edit its doc string in the engine source (`ConsoleDocClass`, `DefineEngineMethod`,
  `addField` ...), re-export, and rerun; or add a description (above), which needs no engine change. Pick items from
  `internal/thin.json`.
- **A category:** add `@ingroup Name` to the item's doc string.
- **An example:** add a `@tsexample` ... `@endtsexample` block to the doc string; the exporter parses it and this
  generator checks its calls.
- **The look:** `docs.css` and `docs.js` here are copied into every output.
- **The test fixture:** `test/fixture.json` follows `schema.md` with doc strings modelled on the engine's own; it holds
  one example that doesn't parse, one unknown call and two wrong argument counts, so the checks have something to find.
