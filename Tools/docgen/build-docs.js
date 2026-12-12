#!/usr/bin/env node
// Torque3D TorqueScript API documentation generator.
//
//   node Tools/docgen/build-docs.js [--in scriptapi.json] [--out Tools/docgen/out] [--scripts Templates/BaseGame/game]
//
// Reads the engine's script API export (see schema.md; written by exportScriptAPI) and writes a static HTML reference:
//   index.html, categories.html, classes.html (the class tree), functions.html, enums.html, variables.html,
//   class/<name>.html, fn/<name>.html, enum/<name>.html, cat/<group>.html, search-index.js, docs.css, docs.js,
//   claude/*.md (the same reference as plain Markdown), checks.json and internal/checks.html (example checks).
//
// Node 22, no npm packages. Everything is one pass over the input plus one pass over the scripts, so the run time
// grows linearly with the size of the API.
'use strict';
const fs = require('fs');
const path = require('path');

const T0 = Date.now();
const HERE = __dirname;
const REPO = path.resolve(HERE, '..', '..');

// ------------------------------------------------------------------------------------------------
// command line
// ------------------------------------------------------------------------------------------------
function parseArgs(argv) {
  const o = { in: path.join(HERE, 'scriptapi.json'), out: path.join(HERE, 'out'), scripts: path.join(REPO, 'Templates', 'BaseGame', 'game'),
              descriptions: path.join(HERE, 'descriptions'), 'source-url': '', 'source-ref': '' };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const m = /^--(in|out|scripts|descriptions|source-url|source-ref)(?:=(.*))?$/.exec(a);
    if (m) { o[m[1]] = m[2] !== undefined ? m[2] : argv[++i]; continue; }
    if (a === '-h' || a === '--help') {
      console.log('usage: node build-docs.js [--in scriptapi.json] [--out dir] [--scripts dir|none] [--descriptions dir|none] [--source-url url|none] [--source-ref commit]');
      process.exit(0);
    }
    console.error('unknown argument: ' + a); process.exit(2);
  }
  o.in = path.resolve(o.in); o.out = path.resolve(o.out);
  o.scripts = !o.scripts || o.scripts === 'none' ? '' : path.resolve(o.scripts);
  o.descriptions = !o.descriptions || o.descriptions === 'none' ? '' : path.resolve(o.descriptions);
  return o;
}
const OPT = parseArgs(process.argv.slice(2));
if (!fs.existsSync(OPT.in)) { console.error('No API export at ' + OPT.in + ' (pass --in path/to/scriptapi.json)'); process.exit(1); }

// ------------------------------------------------------------------------------------------------
// small helpers
// ------------------------------------------------------------------------------------------------
const esc = s => String(s == null ? '' : s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const str = v => (v == null ? '' : String(v));
const arr = v => (Array.isArray(v) ? v : []);
const num = (v, d) => (typeof v === 'number' && isFinite(v) ? v : d);
const lc = s => s.toLowerCase();
const byName = (a, b) => lc(a.name) < lc(b.name) ? -1 : lc(a.name) > lc(b.name) ? 1 : 0;
// file names: lower case (TorqueScript names are case-insensitive, and so are some file systems), one slug per name
function slugger() {
  const used = new Set(), byKey = new Map();
  return name => {
    const key = lc(name);
    if (byKey.has(key)) return byKey.get(key);
    let s = key.replace(/::/g, '--').replace(/[^a-z0-9_-]+/g, '-').replace(/^-+|-+$/g, '') || 'x';
    if (s === 'index') s = 'x-index';
    let u = s, n = 2;
    while (used.has(u)) u = s + '-' + n++;
    used.add(u); byKey.set(key, u);
    return u;
  };
}
const anchor = (prefix, name) => prefix + '-' + lc(name).replace(/[^a-z0-9_]+/g, '-');
const catSlug = slugger();                 // category name -> file name under cat/
function plural(n, one, many) { return n + ' ' + (n === 1 ? one : many || one + 's'); }
function shorten(s, max) { s = s.replace(/\s+/g, ' ').trim(); return s.length > max ? s.slice(0, max - 3).replace(/\s\S*$/, '') + '…' : s; }
function firstSentence(s) { const m = /^(.+?[.!?])(\s|$)/.exec(s.replace(/\s+/g, ' ').trim()); return m ? m[1] : s.trim(); }

// ------------------------------------------------------------------------------------------------
// read and tidy the export (every field may be missing; nothing here throws on odd input)
// ------------------------------------------------------------------------------------------------
const RAW = JSON.parse(fs.readFileSync(OPT.in, 'utf8'));
const ENGINE = RAW.engine || {};
let skipped = 0;
const named = list => arr(list).filter(x => { const ok = x && typeof x.name === 'string' && x.name.trim(); if (!ok) skipped++; return ok; });
const CLASSES = named(RAW.classes).map(c => ({
  name: c.name.trim(), parent: str(c.parent).trim(), doc: str(c.doc), kind: str(c.kind) || 'object',
  fields: named(c.fields).map(f => ({ name: f.name, type: str(f.type), group: str(f.group), count: num(f.count, 1), doc: str(f.doc), protected: !!f.protected })),
  methods: named(c.methods).map(m => ({ name: m.name, returns: str(m.returns), args: str(m.args), minArgs: num(m.minArgs, 0), maxArgs: num(m.maxArgs, 0), static: !!m.static, doc: str(m.doc) })),
  callbacks: named(c.callbacks).map(b => ({ name: b.name, returns: str(b.returns), args: str(b.args), doc: str(b.doc) }))
})).sort(byName);
const FUNCS = named(RAW.functions).map(f => ({ name: f.name.trim(), namespace: str(f.namespace).trim(), returns: str(f.returns), args: str(f.args),
  minArgs: num(f.minArgs, 0), maxArgs: num(f.maxArgs, 0), doc: str(f.doc) }));
for (const f of FUNCS) f.full = f.namespace ? f.namespace + '::' + f.name : f.name;
FUNCS.sort((a, b) => lc(a.full) < lc(b.full) ? -1 : lc(a.full) > lc(b.full) ? 1 : 0);
const VARS = named(RAW.variables).map(v => ({ name: v.name.trim(), type: str(v.type), doc: str(v.doc) })).sort(byName);
const ENUMS = named(RAW.enums).map(e => ({ name: e.name.trim(), doc: str(e.doc), bitfield: !!e.bitfield,
  values: named(e.values).map(v => ({ name: v.name, value: v.value, doc: str(v.doc) })) })).sort(byName);
const EXAMPLES_IN = arr(RAW.examples).filter(x => x && typeof x.code === 'string');

// ------------------------------------------------------------------------------------------------
// Doxygen-style doc strings -> { brief, blocks, params, returns, see, groups, internal, examples }
//   blocks: { t: 'p', text } | { t: 'code', code, plain } | { t: 'note', label, text } | { t: 'list', items } | { t: 'h', text }
// Text keeps its inline markup (@a, @c, @ref ...); the HTML and Markdown writers turn that into their own form.
// A tag we don't know is kept as plain text.
// ------------------------------------------------------------------------------------------------
function dedent(code) {
  const lines = code.replace(/\t/g, '   ').split('\n');
  while (lines.length && !lines[0].trim()) lines.shift();
  while (lines.length && !lines[lines.length - 1].trim()) lines.pop();
  const ind = Math.min(...lines.filter(l => l.trim()).map(l => /^ */.exec(l)[0].length), 1e9);
  return lines.map(l => l.slice(ind === 1e9 ? 0 : ind).replace(/\s+$/, '')).join('\n');
}
const NOTE_TAGS = { note: 'Note', warning: 'Warning', warn: 'Warning', attention: 'Attention', remark: 'Remark', remarks: 'Remark', todo: 'To do', bug: 'Bug', pre: 'Before calling', post: 'Afterwards', since: 'Since' };
const INLINE_TAGS = new Set(['a', 'e', 'em', 'b', 'c', 'p', 'ref', 'link', 'endlink']);
function parseDoc(raw) {
  const d = { brief: '', blocks: [], params: [], returns: '', see: [], groups: [], internal: false, deprecated: false, examples: [] };
  if (!raw || !String(raw).trim()) return d;
  const held = [];
  let text = String(raw).replace(/\r\n?/g, '\n').replace(/\u0001/g, '');
  // code blocks first, so their contents are never read as markup: each becomes a placeholder line
  text = text.replace(/@(tsexample|code|verbatim)\b([\s\S]*?)(?:@end\1\b|$)/gi, (m, kind, body) => {
    kind = lc(kind);
    held.push({ kind, body: kind === 'code' ? body.replace(/^\{[^}\n]*\}/, '') : body });
    return '\n\u0001' + (held.length - 1) + '\u0001\n';
  });
  // many engine doc strings run a block tag on from the sentence before ("... position.@param pos ..."): start a line there
  text = text.replace(/([^\s@])[ \t]*@(brief|param|params|tparam|return|returns|retval|see|sa|ingroup|note|warning|internal|deprecated|hide)\b/g, '$1\n@$2');
  let para = null, cur = null, brief = null;
  const flush = () => { para = null; cur = null; };
  const addText = line => {
    if (cur) { cur.obj[cur.key] += (cur.obj[cur.key] ? ' ' : '') + line; return; }
    if (!para) { para = { t: 'p', text: '' }; d.blocks.push(para); }
    para.text += (para.text ? ' ' : '') + line;
  };
  for (const rawLine of text.split('\n')) {
    const line = rawLine.trim();
    if (!line) { flush(); continue; }
    let m = /^\u0001(\d+)\u0001$/.exec(line);
    if (m) {
      const h = held[+m[1]];
      flush();
      if (h.kind === 'tsexample') d.examples.push(dedent(h.body));
      else if (h.body.trim()) d.blocks.push({ t: 'code', code: dedent(h.body), plain: h.kind === 'verbatim' });
      continue;
    }
    if (/^@[{}]\s*$/.test(line)) continue;                    // Doxygen member-group brackets
    m = /^@(\w+)\b\s*([\s\S]*)$/.exec(line);
    const tag = m ? lc(m[1]) : '';
    if (!m || INLINE_TAGS.has(tag)) { addText(line); continue; }
    const rest = m[2].trim();
    if (tag === 'brief' || tag === 'short') { flush(); para = { t: 'p', text: rest }; d.blocks.push(para); if (!brief) brief = para; }
    else if (tag === 'param' || tag === 'params' || tag === 'tparam') {
      flush();
      const pm = /^(?:\[[\w, ]*\]\s*)?(\S+)\s*([\s\S]*)$/.exec(rest) || [0, '', ''];
      const p = { name: pm[1].replace(/,$/, ''), text: pm[2] };
      d.params.push(p); cur = { obj: p, key: 'text' };
    }
    else if (tag === 'return' || tag === 'returns' || tag === 'retval' || tag === 'result') { flush(); d.returns += (d.returns ? ' ' : '') + rest; cur = { obj: d, key: 'returns' }; }
    else if (tag === 'see' || tag === 'sa') {
      flush();
      // "@see A, B" is two links; "@see A for more information" is one link followed by text
      if (/^[\w:$.()]+(\s*,\s*[\w:$.()]+)+$/.test(rest)) d.see.push(...rest.split(/\s*,\s*/));
      else if (rest) d.see.push(rest);
    }
    else if (tag === 'ingroup' || tag === 'addtogroup') { flush(); const g = rest.split(/\s+/)[0]; if (g) d.groups.push(g); }
    else if (tag === 'internal') { flush(); d.internal = true; if (rest) addText(rest); }
    else if (tag === 'deprecated') { flush(); d.deprecated = true; const n = { t: 'note', label: 'Deprecated', text: rest }; d.blocks.push(n); cur = { obj: n, key: 'text' }; }
    else if (NOTE_TAGS[tag]) { flush(); const n = { t: 'note', label: NOTE_TAGS[tag], text: rest }; d.blocks.push(n); cur = { obj: n, key: 'text' }; }
    else if (tag === 'li' || tag === 'item') {
      para = null;
      let list = d.blocks[d.blocks.length - 1];
      if (!list || list.t !== 'list') { list = { t: 'list', items: [] }; d.blocks.push(list); }
      const it = { text: rest }; list.items.push(it); cur = { obj: it, key: 'text' };
    }
    else if (tag === 'name' || tag === 'section' || tag === 'subsection' || tag === 'subsubsection' || tag === 'par' || tag === 'heading') {
      flush();
      const t = tag.endsWith('section') ? rest.replace(/^\S+\s*/, '') : rest;   // @section id Title
      if (t) d.blocks.push({ t: 'h', text: t });
    }
    else if (tag === 'class' || tag === 'struct' || tag === 'fn' || tag === 'defgroup' || tag === 'file' || tag === 'hide' || tag === 'hideinitializer') { flush(); }
    else addText(line);                                     // unknown tag: plain text
  }
  // the lede: @brief, else the first paragraph
  const lead = brief || d.blocks.find(b => b.t === 'p');
  if (lead) { d.brief = lead.text; d.blocks.splice(d.blocks.indexOf(lead), 1); }
  d.blocks = d.blocks.filter(b => b.t !== 'p' || b.text.trim());
  return d;
}
// plain-text form of inline markup (for summaries and the search index)
// Hand-written descriptions (descriptions/*.json) are plain text with `code`, not Doxygen markup. Their text starts
// with DESC, so every writer below (HTML, Markdown, summaries) can tell the two apart.
const DESC = '\u0002';
const isDesc = s => typeof s === 'string' && s.charCodeAt(0) === 2;
const plainInline = s => isDesc(s) ? s.slice(1).replace(/`([^`]*)`/g, '$1').replace(/\s+/g, ' ').trim() : String(s).replace(/@(?:a|e|em|b|c|p|ref|link)\b\s*/g, '').replace(/@endlink\b/g, '').replace(/@[{}]/g, '').replace(/\s+/g, ' ').trim();
const summaryOf = d => shorten(firstSentence(plainInline(d.brief || '')), 140);

// ------------------------------------------------------------------------------------------------
// the model: classes with parents and children, members, functions, enums, variables, categories
// ------------------------------------------------------------------------------------------------
const classSlug = slugger(), fnSlug = slugger(), enumSlug = slugger();
const classByL = new Map();
for (const c of CLASSES) {
  if (classByL.has(lc(c.name))) { skipped++; continue; }
  classByL.set(lc(c.name), c);
  c.slug = classSlug(c.name); c.url = 'class/' + c.slug + '.html';
  c.d = parseDoc(c.doc); c.children = [];
  for (const f of c.fields) { f.d = parseDoc(f.doc); f.id = anchor('f', f.name); }
  for (const m of c.methods) { m.d = parseDoc(m.doc); m.id = anchor('m', m.name); }
  for (const b of c.callbacks) { b.d = parseDoc(b.doc); b.id = anchor('cb', b.name); }
}
const CLS = [...classByL.values()];
for (const c of CLS) {
  c.parentCls = c.parent ? classByL.get(lc(c.parent)) || null : null;
  if (c.parentCls) c.parentCls.children.push(c);
}
// the chain from the class up to its root; stops on a loop or a parent the export doesn't have
function chainOf(c) {
  const out = [], seen = new Set();
  for (let x = c; x && !seen.has(x); x = x.parentCls) { out.push(x); seen.add(x); }
  return out;
}
for (const c of CLS) { c.chain = chainOf(c); c.children.sort(byName); }
// a member of a class, its own or inherited (nearest first)
function findMember(c, list, name) {
  const l = lc(name);
  for (const x of c.chain) { const m = x[list].find(y => lc(y.name) === l); if (m) return { cls: x, m }; }
  return null;
}
for (const f of FUNCS) { f.slug = fnSlug(f.full); f.url = 'fn/' + f.slug + '.html'; f.d = parseDoc(f.doc); }
for (const e of ENUMS) {
  e.slug = enumSlug(e.name); e.url = 'enum/' + e.slug + '.html'; e.d = parseDoc(e.doc);
  for (const v of e.values) { v.id = anchor('v', v.name); v.d = parseDoc(v.doc); }
}
// variables are grouped by their prefix: $pref::Video::mode -> $pref::Video::
const varPrefix = n => { const i = n.lastIndexOf('::'); return i > 0 ? n.slice(0, i + 2) : '(no prefix)'; };
for (const v of VARS) { v.id = anchor('v', v.name.replace(/^\$/, '').replace(/::/g, '-')); v.url = 'variables.html#' + v.id; v.d = parseDoc(v.doc); v.prefix = varPrefix(v.name); }

// lookups used by links and checks (all keys lower case)
const fnByFull = new Map();               // 'name' or 'ns::name' -> [functions]
for (const f of FUNCS) { const k = lc(f.full); if (!fnByFull.has(k)) fnByFull.set(k, []); fnByFull.get(k).push(f); }
const fnNamespaces = new Set(FUNCS.filter(f => f.namespace).map(f => lc(f.namespace)));
const methodOwners = new Map();           // method name -> [{ cls, m }] (classes that declare it)
for (const c of CLS) for (const m of c.methods) { const k = lc(m.name); if (!methodOwners.has(k)) methodOwners.set(k, []); methodOwners.get(k).push({ cls: c, m }); }
const enumByL = new Map(ENUMS.map(e => [lc(e.name), e]));
const fieldsByType = new Map();           // enum name -> [{ cls, f }] (fields of that type)
for (const c of CLS) for (const f of c.fields) { const k = lc(f.type); if (enumByL.has(k)) { if (!fieldsByType.has(k)) fieldsByType.set(k, []); fieldsByType.get(k).push({ cls: c, f }); } }

// link targets: a name in a doc string (@see, @ref, a CamelCase word) -> a page (root-relative URL)
const TARGET = new Map();
const addTarget = (k, u) => { k = lc(k); if (!TARGET.has(k)) TARGET.set(k, u); };
for (const c of CLS) addTarget(c.name, c.url);
for (const f of FUNCS) addTarget(f.full, f.url);
for (const e of ENUMS) { addTarget(e.name, e.url); for (const v of e.values) addTarget(v.name, e.url + '#' + v.id); }
for (const v of VARS) { addTarget(v.name, v.url); }
function resolve(ref) {
  const r = String(ref).replace(/\(\)$/, '').replace(/[.,;:]+$/, '');
  const k = lc(r);
  if (TARGET.has(k)) return TARGET.get(k);
  const dot = /^([A-Za-z_]\w*)\.([A-Za-z_]\w*)$/.exec(r);
  if (dot) {                                // Class.field (the descriptions' form)
    const c = classByL.get(lc(dot[1])), hit = c && findMember(c, 'fields', dot[2]);
    return hit ? hit.cls.url + '#' + hit.m.id : null;
  }
  const i = r.lastIndexOf('::');
  if (i > 0) {                              // Class::member, inherited members too
    const c = classByL.get(lc(r.slice(0, i)));
    if (c) {
      const name = r.slice(i + 2);
      for (const list of ['methods', 'fields', 'callbacks']) {
        const hit = findMember(c, list, name);
        if (hit) return hit.cls.url + '#' + hit.m.id;
      }
    }
  }
  return null;
}

// ------------------------------------------------------------------------------------------------
// every documented item, with the key the descriptions use for it:
//   Class, Class.field, Class::method, Class::callback, function or Ns::function, $variable, Enum
// ------------------------------------------------------------------------------------------------
const ITEMS = [];                         // { key, kind, item, cls }
for (const c of CLS) {
  ITEMS.push({ key: c.name, kind: 'class', item: c, cls: c });
  for (const f of c.fields) ITEMS.push({ key: c.name + '.' + f.name, kind: 'field', item: f, cls: c });
  for (const m of c.methods) ITEMS.push({ key: c.name + '::' + m.name, kind: 'method', item: m, cls: c });
  for (const b of c.callbacks) ITEMS.push({ key: c.name + '::' + b.name, kind: 'callback', item: b, cls: c });
}
for (const f of FUNCS) ITEMS.push({ key: f.full, kind: 'function', item: f });
for (const v of VARS) ITEMS.push({ key: v.name, kind: 'variable', item: v });
for (const e of ENUMS) ITEMS.push({ key: e.name, kind: 'enum', item: e });
// a class's key wins over a function or enum of the same name; a method over a callback
const ITEM_BY_KEY = new Map();
for (const it of ITEMS) if (!ITEM_BY_KEY.has(lc(it.key))) ITEM_BY_KEY.set(lc(it.key), it);
// the engine doc's own prose: lede, paragraphs and list items, as plain text
const proseOf = d => [d.brief, ...d.blocks.filter(b => b.t === 'p').map(b => b.text), ...d.blocks.filter(b => b.t === 'list').flatMap(b => b.items.map(x => x.text))]
  .filter(Boolean).map(plainInline).join(' ').trim();
const PROSE_MIN = 40;                     // engine prose shorter than this counts as thin

// descriptions/*.json: { "key": "text" }, one file per category
const DESCS = { dir: OPT.descriptions, files: [], keys: 0, applied: 0, unmatched: [], duplicates: [], errors: [] };
function loadDescriptions(dir) {
  if (!dir || !fs.existsSync(dir)) return;
  for (const name of fs.readdirSync(dir).filter(f => /\.json$/i.test(f)).sort()) {
    let obj;
    try { obj = JSON.parse(fs.readFileSync(path.join(dir, name), 'utf8')); }
    catch (e) { DESCS.errors.push({ file: name, error: e.message }); continue; }
    if (!obj || typeof obj !== 'object' || Array.isArray(obj)) { DESCS.errors.push({ file: name, error: 'not a JSON object' }); continue; }
    DESCS.files.push(name);
    for (const [key, text] of Object.entries(obj)) {
      DESCS.keys++;
      const it = ITEM_BY_KEY.get(lc(key.trim()));
      if (!it || typeof text !== 'string' || !text.trim()) { DESCS.unmatched.push({ file: name, key, why: it ? 'empty text' : 'no such item' }); continue; }
      if (it.desc) { DESCS.duplicates.push({ file: name, key, first: it.descFile }); continue; }
      it.desc = text.trim(); it.descFile = name;
    }
  }
}
// an item with a description: the description replaces the engine doc's prose (lede, paragraphs, headings);
// parameters, returns, examples, @see, notes, code and lists stay
function applyDescription(it) {
  const d = it.item.d;
  const paras = it.desc.replace(/\r\n?/g, '\n').split(/\n\s*\n/).map(x => x.replace(/\s+/g, ' ').trim()).filter(Boolean);
  d.brief = DESC + paras[0];
  d.blocks = paras.slice(1).map(x => ({ t: 'p', text: DESC + x })).concat(d.blocks.filter(b => b.t !== 'p' && b.t !== 'h'));
  d.described = true;
  DESCS.applied++;
}
for (const it of ITEMS) it.engineProse = proseOf(it.item.d).length >= PROSE_MIN;
loadDescriptions(OPT.descriptions);
// a field the engine registers twice (SubScene.tickPeriodMS, VehicleData.controlMap) is two items with one key:
// the description goes to both
for (const it of ITEMS) {
  const first = ITEM_BY_KEY.get(lc(it.key));
  if (!it.desc && first !== it && first.desc && first.kind === it.kind) { it.desc = first.desc; it.descFile = first.descFile; }
}
for (const it of ITEMS) if (it.desc) applyDescription(it);

// categories, from each item's first @ingroup (none, or "UNDOCUMENTED": "Other")
const CATS = new Map();
function catOf(d) { const g = d.groups.find(x => x && lc(x) !== 'undocumented'); return g || 'Other'; }
// categories are matched without regard to case ("GFX" and "gfx" are one); the first spelling seen names it
function addToCat(name, kind, item) {
  const key = lc(name);
  if (!CATS.has(key)) CATS.set(key, { name, slug: catSlug(name), classes: [], functions: [], enums: [], variables: [] });
  const cat = CATS.get(key);
  cat[kind].push(item);
  return cat.name;
}
for (const c of CLS) c.cat = addToCat(catOf(c.d), 'classes', c);
for (const f of FUNCS) f.cat = addToCat(catOf(f.d), 'functions', f);
for (const e of ENUMS) e.cat = addToCat(catOf(e.d), 'enums', e);
for (const v of VARS) v.cat = addToCat(catOf(v.d), 'variables', v);
const CAT_LIST = [...CATS.values()].sort((a, b) => (a.name === 'Other') - (b.name === 'Other') || (lc(a.name) < lc(b.name) ? -1 : 1));
const catCount = c => c.classes.length + c.functions.length + c.enums.length + c.variables.length;

// ------------------------------------------------------------------------------------------------
// TorqueScript: a colouring tokenizer (HTML) and a call scanner (for the checks and "Used in")
// ------------------------------------------------------------------------------------------------
const KEYWORDS = new Set(['function', 'if', 'else', 'for', 'foreach', 'while', 'do', 'return', 'new', 'datablock', 'singleton', 'package',
  'switch', 'case', 'or', 'default', 'break', 'continue', 'true', 'false', 'parent', 'namespace']);
const WORD_OPS = new Set(['SPC', 'TAB', 'NL']);
const BASIC_TYPES = ['void', 'bool', 'int', 'float', 'double', 'string', 'char', 'const', 'unsigned', 'F32', 'F64', 'S8', 'S16', 'S32', 'U8', 'U16', 'U32',
  'Point2I', 'Point2F', 'Point3I', 'Point3F', 'Point4F', 'MatrixF', 'ColorI', 'ColorF', 'LinearColorF', 'RectI', 'RectF', 'Box3F', 'EulerF', 'AngAxisF',
  'TransformF', 'VectorF', 'QuatF', 'SimObjectId', 'StringTableEntry', 'filename', 'Vector'];
const TYPES = new Set(BASIC_TYPES.map(lc).concat(CLS.map(c => lc(c.name)), ENUMS.map(e => lc(e.name))));
const TOKEN = new RegExp([
  /(\/\/[^\n]*|\/\*[\s\S]*?(?:\*\/|$))/.source,                     // 1 comment
  /("(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?)/.source,             // 2 string or 'tagged string'
  /(%[A-Za-z_]\w*(?:::\w+)*)/.source,                               // 3 %local
  /(\$[A-Za-z_]\w*(?:::\w+)*)/.source,                              // 4 $global
  /(!\$=|\$=|@|==|!=|<=|>=|&&|\|\||\+\+|--|<<|>>)/.source,          // 5 operators worth colouring
  /(0[xX][0-9a-fA-F]+|(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?f?)/.source,   // 6 number
  /([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*\$?)(\s*\()?/.source            // 7 word, 8 followed by "("
].join('|'), 'g');
function highlight(code) {
  let out = '', last = 0, m;
  TOKEN.lastIndex = 0;
  while ((m = TOKEN.exec(code))) {
    if (m[0] === '') { TOKEN.lastIndex++; continue; }
    out += esc(code.slice(last, m.index));
    last = TOKEN.lastIndex;
    const span = (cls, t) => '<span class="' + cls + '">' + esc(t) + '</span>';
    if (m[1]) out += span('c', m[1]);
    else if (m[2]) out += span('s', m[2]);
    else if (m[3]) out += span('v', m[3]);
    else if (m[4]) out += span('g', m[4]);
    else if (m[5]) out += m[5] === '@' || m[5].includes('$') ? span('o', m[5]) : esc(m[5]);
    else if (m[6]) out += span('n', m[6]);
    else {
      const w = m[7], word = w.replace(/\$$/, '');
      out += KEYWORDS.has(lc(word)) ? span('k', w) : WORD_OPS.has(w) ? span('o', w) : TYPES.has(lc(w)) ? span('t', w) : m[8] ? span('f', w) : esc(w);
      if (m[8]) out += esc(m[8]);
    }
  }
  return out + esc(code.slice(last));
}
const codeBlock = (code, extra) => '<pre class="code' + (extra ? ' ' + extra : '') + '">' + highlight(code) + '</pre>';

// The call scanner. Walks TorqueScript text once, skipping comments, strings and numbers, and reports
//   { kind: 'call' | 'nscall' | 'method' | 'def' | 'nsdef', ns, name, line, open }
// for every "name(", "Ns::name(", ".name(" and "function name(" ("open" is the index of the "(").
// "new X(", "datablock X(", "singleton X(" and keywords (if, while ...) are not calls.
// With strings: true, a double-quoted string that is itself a call statement ("Canvas.popDialog(X);", common in
// .gui files) is scanned too.
const CALL_STRING = /^\s*[%$]?[A-Za-z_][\w:]*(?:\.[A-Za-z_]\w*)*\(.*\)\s*;/;
const isIdStart = c => (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c === '_';
const isId = c => isIdStart(c) || (c >= '0' && c <= '9');
function scanCalls(text, emit, strings, lineBase) {
  const n = text.length;
  let i = 0, line = lineBase || 1, prevSig = '', lastWord = '';
  while (i < n) {
    const ch = text[i];
    if (ch === '\n') { line++; i++; continue; }
    if (ch === ' ' || ch === '\t' || ch === '\r') { i++; continue; }
    if (ch === '/' && text[i + 1] === '/') { while (i < n && text[i] !== '\n') i++; continue; }
    if (ch === '/' && text[i + 1] === '*') {
      i += 2;
      while (i < n && !(text[i] === '*' && text[i + 1] === '/')) { if (text[i] === '\n') line++; i++; }
      i += 2; continue;
    }
    if (ch === '"' || ch === '\'') {
      let j = i + 1;
      while (j < n && text[j] !== ch && text[j] !== '\n') j += text[j] === '\\' ? 2 : 1;
      if (strings && ch === '"') { const body = text.slice(i + 1, j); if (CALL_STRING.test(body)) scanCalls(body, emit, false, line); }
      i = j < n && text[j] === ch ? j + 1 : j; prevSig = '"'; lastWord = ''; continue;
    }
    if ((ch === '%' || ch === '$') && isIdStart(text[i + 1] || '')) {
      i++;
      while (i < n && (isId(text[i]) || (text[i] === ':' && text[i + 1] === ':' && isIdStart(text[i + 2] || '')))) i += text[i] === ':' ? 2 : 1;
      prevSig = 'v'; lastWord = ''; continue;
    }
    if (ch >= '0' && ch <= '9') { while (i < n && (isId(text[i]) || text[i] === '.')) i++; prevSig = '0'; lastWord = ''; continue; }
    if (isIdStart(ch)) {
      const start = i;
      while (i < n && (isId(text[i]) || (text[i] === ':' && text[i + 1] === ':' && isIdStart(text[i + 2] || '')))) i += text[i] === ':' ? 2 : 1;
      const word = text.slice(start, i);
      let j = i;
      while (j < n && (text[j] === ' ' || text[j] === '\t')) j++;
      if (text[j] === '(') {
        const parts = word.split('::'), name = parts.pop(), ns = parts.join('::');
        if (lastWord === 'function') emit({ kind: ns ? 'nsdef' : 'def', ns, name, line, open: j });
        else if (lastWord === 'new' || lastWord === 'datablock' || lastWord === 'singleton' || lastWord === 'package') { /* object creation */ }
        else if (!ns && KEYWORDS.has(lc(word))) { /* if ( ... ), while ( ... ) */ }
        else if (prevSig === '.') emit({ kind: 'method', ns: '', name, line, open: j });
        else emit({ kind: ns ? 'nscall' : 'call', ns, name, line, open: j });
      }
      lastWord = lc(word); prevSig = 'a'; continue;
    }
    prevSig = ch; lastWord = ''; i++;
  }
}
// the number of arguments of the call whose "(" is at text[open]; -1 when the call isn't closed
function countArgs(text, open) {
  let depth = 0, commas = 0, any = false;
  for (let i = open + 1; i < text.length; i++) {
    const ch = text[i];
    if (ch === '"' || ch === '\'') { i++; while (i < text.length && text[i] !== ch && text[i] !== '\n') i += text[i] === '\\' ? 2 : 1; any = true; continue; }
    if (ch === '/' && text[i + 1] === '/') { while (i < text.length && text[i] !== '\n') i++; continue; }
    if (ch === '(' || ch === '[' || ch === '{') depth++;
    else if (ch === ')' || ch === ']' || ch === '}') { if (depth === 0) return ch === ')' ? (any ? commas + 1 : 0) : -1; depth--; }
    else if (ch === ',' && depth === 0) commas++;
    if (!/\s/.test(ch)) any = true;
  }
  return -1;
}
// "takes any number of arguments": a negative maximum, the old engine's "0 = no limit", or "..." in the prototype
const isVariadic = f => f.maxArgs < 0 || (f.maxArgs === 0 && f.minArgs > 0) || /\.\.\./.test(f.args);
function argRange(f) {
  if (isVariadic(f)) return f.minArgs + ' or more';
  return f.minArgs === f.maxArgs ? String(f.minArgs) : f.minArgs + ' to ' + f.maxArgs;
}

// ------------------------------------------------------------------------------------------------
// "Used in": one pass over the scripts (*.tscript, *.gui), recording every call site and script definition
// ------------------------------------------------------------------------------------------------
const SITE_MAX = 8;
function indexScripts(root) {
  const idx = { calls: new Map(), defs: new Map(), files: 0, lines: 0, globalDefs: new Set(), nsDefs: new Set(), methodDefs: new Set(), ms: 0 };
  if (!root) return null;
  if (!fs.existsSync(root)) { console.warn('No script folder at ' + root + '; pages will have no "Used in" lists'); return null; }
  const t = Date.now();
  const files = [];
  (function walk(d) {
    for (const ent of fs.readdirSync(d, { withFileTypes: true })) {
      const p = path.join(d, ent.name);
      if (ent.isDirectory()) { if (ent.name !== '.git' && ent.name !== 'node_modules') walk(p); }
      else if (/\.(tscript|gui)$/i.test(ent.name)) files.push(p);
    }
  })(root);
  files.sort();
  const add = (map, key, site) => {
    let e = map.get(key);
    if (!e) { e = { n: 0, sites: [] }; map.set(key, e); }
    e.n++;
    if (e.sites.length < SITE_MAX) e.sites.push(site);
  };
  for (const f of files) {
    const text = fs.readFileSync(f, 'utf8');
    const rel = path.relative(root, f).split(path.sep).join('/');
    let lines = null;                                  // split only when the file has a site to show
    const site = ln => { if (!lines) lines = text.split('\n'); return { file: rel, line: ln, code: shorten(lines[ln - 1] || '', 160) }; };
    idx.files++;
    scanCalls(text, ev => {
      const name = lc(ev.name), ns = lc(ev.ns);
      if (ev.kind === 'call') add(idx.calls, 'f:' + name, site(ev.line));
      else if (ev.kind === 'method') add(idx.calls, 'm:' + name, site(ev.line));
      else if (ev.kind === 'nscall') {
        add(idx.calls, 'n:' + ns + '::' + name, site(ev.line));
        if (classByL.has(ns) || ns === 'parent') add(idx.calls, 'm:' + name, site(ev.line));   // Class::method( %obj, ... )
      }
      else if (ev.kind === 'def') { idx.globalDefs.add(name); add(idx.defs, 'f:' + name, site(ev.line)); }
      else if (ev.kind === 'nsdef') { idx.nsDefs.add(ns + '::' + name); idx.methodDefs.add(name); add(idx.defs, 'm:' + name, site(ev.line)); }
    }, true);
    idx.lines += (text.match(/\n/g) || []).length + 1;
  }
  idx.ms = Date.now() - t;
  return idx;
}
const SCRIPTS = indexScripts(OPT.scripts);

// ------------------------------------------------------------------------------------------------
// examples: the @tsexample blocks of every doc string, with the exporter's parse status where it gave one
// ------------------------------------------------------------------------------------------------
const exStatus = new Map();             // 'owner#index' (lower case) -> { syntaxOk, error }
for (const x of EXAMPLES_IN) exStatus.set(lc(str(x.owner)) + '#' + num(x.index, 0), { syntaxOk: x.syntaxOk, error: str(x.error), code: x.code, owner: str(x.owner), index: num(x.index, 0) });
const ALL_EXAMPLES = [];                // { owner, index, code, syntaxOk, error, url }
function collectExamples(owner, d, url) {
  d.examples.forEach((code, i) => {
    const st = exStatus.get(lc(owner) + '#' + i);
    if (st) st.used = true;
    ALL_EXAMPLES.push({ owner, index: i, code, syntaxOk: st ? st.syntaxOk : undefined, error: st ? st.error : '', url });
  });
}
for (const c of CLS) {
  collectExamples(c.name, c.d, c.url);
  for (const list of ['fields', 'methods', 'callbacks']) for (const m of c[list]) collectExamples(c.name + '::' + m.name, m.d, c.url + '#' + m.id);
}
for (const f of FUNCS) collectExamples(f.full, f.d, f.url);
for (const e of ENUMS) collectExamples(e.name, e.d, e.url);
for (const v of VARS) collectExamples(v.name, v.d, v.url);
for (const st of exStatus.values()) if (!st.used) {      // in the export's list but not in any doc string we have
  ALL_EXAMPLES.push({ owner: st.owner, index: st.index, code: st.code, syntaxOk: st.syntaxOk, error: st.error, url: resolve(st.owner) });
}
const exByOwner = new Map();
for (const x of ALL_EXAMPLES) exByOwner.set(lc(x.owner) + '#' + x.index, x);

// ------------------------------------------------------------------------------------------------
// Stage 3: static check of every example's calls
// ------------------------------------------------------------------------------------------------
function checkExamples() {
  const issues = [], counts = { examples: ALL_EXAMPLES.length, parseErrors: 0, unknownCalls: 0, argCount: 0, callsSeen: 0, callsChecked: 0 };
  const scriptDefs = SCRIPTS ? SCRIPTS.globalDefs : new Set(), scriptNsDefs = SCRIPTS ? SCRIPTS.nsDefs : new Set(), scriptMethods = SCRIPTS ? SCRIPTS.methodDefs : new Set();
  for (const x of ALL_EXAMPLES) {
    const base = { owner: x.owner, index: x.index, url: x.url };
    if (x.syntaxOk === false) { counts.parseErrors++; issues.push({ ...base, kind: 'parse', message: 'Doesn\'t parse: ' + (x.error || 'no message'), line: 0, code: '' }); continue; }
    const events = [], ownDefs = new Set(), ownNsDefs = new Set();
    scanCalls(x.code, ev => events.push(ev), false);
    for (const ev of events) { if (ev.kind === 'def') ownDefs.add(lc(ev.name)); if (ev.kind === 'nsdef') ownNsDefs.add(lc(ev.ns + '::' + ev.name)); }
    const lines = x.code.split('\n');
    const report = (ev, kind, message) => {
      counts[kind === 'unknown' ? 'unknownCalls' : 'argCount']++;
      issues.push({ ...base, kind, message, line: ev.line, code: (lines[ev.line - 1] || '').trim() });
    };
    const checkArgs = (ev, f, extra, label) => {
      counts.callsChecked++;
      const n = countArgs(x.code, ev.open);
      if (n < 0) return;
      const min = f.minArgs + extra, max = isVariadic(f) ? Infinity : f.maxArgs + extra;
      if (n < min || n > max) report(ev, 'args', `${label} takes ${isVariadic(f) ? min + ' or more' : min === max ? min : min + ' to ' + max} argument${max === 1 ? '' : 's'}; this call passes ${n}`);
    };
    for (const ev of events) {
      const name = lc(ev.name), ns = lc(ev.ns);
      if (ev.kind === 'def' || ev.kind === 'nsdef') continue;
      counts.callsSeen++;
      if (ev.kind === 'call') {
        const fs_ = fnByFull.get(name);
        if (!fs_ && !scriptDefs.has(name) && !ownDefs.has(name)) report(ev, 'unknown', `${ev.name}() is not an engine function and isn't defined in the scripts`);
        else if (fs_ && fs_.length === 1 && !scriptDefs.has(name) && !ownDefs.has(name)) checkArgs(ev, fs_[0], 0, fs_[0].full + '()');
      } else if (ev.kind === 'nscall') {
        if (ns === 'parent' || ownNsDefs.has(ns + '::' + name) || scriptNsDefs.has(ns + '::' + name)) continue;
        const c = classByL.get(ns);
        if (c) {
          const hit = findMember(c, 'methods', ev.name);
          // Class::method( %obj, ... ) passes the object first; a static method doesn't take one
          if (hit) checkArgs(ev, hit.m, hit.m.static ? 0 : 1, hit.cls.name + '::' + hit.m.name + '()');
        } else if (fnNamespaces.has(ns)) {
          const fs_ = fnByFull.get(ns + '::' + name);
          if (!fs_) report(ev, 'unknown', `${ev.ns}::${ev.name}() is not an engine function and isn't defined in the scripts`);
          else if (fs_.length === 1) checkArgs(ev, fs_[0], 0, fs_[0].full + '()');
        }
      } else if (ev.kind === 'method') {
        // the receiver's class is unknown: check only a method name that exactly one class declares,
        // and that no script namespace defines too
        const owners = methodOwners.get(name);
        const ownMethod = [...ownNsDefs].some(k => k.endsWith('::' + name));
        if (owners && owners.length === 1 && !scriptMethods.has(name) && !ownMethod) checkArgs(ev, owners[0].m, 0, owners[0].cls.name + '::' + owners[0].m.name + '()');
      }
    }
  }
  return { counts, issues };
}
const CHECKS = checkExamples();
const issuesByEx = new Map();
for (const is of CHECKS.issues) { const k = lc(is.owner) + '#' + is.index; if (!issuesByEx.has(k)) issuesByEx.set(k, []); issuesByEx.get(k).push(is); }

// ------------------------------------------------------------------------------------------------
// doc HTML: inline markup, blocks, parameters, examples, "See also", "Used in"
// ------------------------------------------------------------------------------------------------
const INLINE_RE = /@(a|e|em|b|c|p|ref|link)\b[ \t]*([\w$%:.\-]*[\w$%)])?|@endlink\b|@[{}]/g;
const AUTOLINK_RE = /\b([A-Za-z_]\w*::[A-Za-z_]\w*|[A-Z][a-z0-9]*[A-Z]\w*)\b/g;
function autolink(escaped, ctx) {
  return escaped.replace(AUTOLINK_RE, w => {
    const u = resolve(w);
    return u && u !== ctx.self ? `<a href="${ctx.rel}${u}">${w}</a>` : w;
  });
}
function refLink(name, ctx, codeWrap) {
  const u = resolve(name);
  const label = codeWrap ? `<code>${esc(name)}</code>` : esc(name);
  return u && u !== ctx.self ? `<a href="${ctx.rel}${u}">${label}</a>` : label;
}
// a description: plain text, `code` linked when it names an API item
function descInline(s, ctx) {
  return s.slice(1).split('`').map((part, i) => i % 2 ? refLink(part, ctx, true) : esc(part)).join('');
}
function inline(raw, ctx) {
  if (isDesc(raw)) return descInline(raw, ctx);
  let out = '', last = 0, m;
  const s = String(raw);
  INLINE_RE.lastIndex = 0;
  while ((m = INLINE_RE.exec(s))) {
    out += autolink(esc(s.slice(last, m.index)), ctx);
    last = INLINE_RE.lastIndex;
    const tag = m[1], w = m[2] || '';
    if (!tag) continue;                                  // @endlink, @{, @}
    if (!w) { out += esc(m[0]); continue; }
    if (tag === 'a' || tag === 'e' || tag === 'em') out += `<i>${esc(w)}</i>`;
    else if (tag === 'b') out += `<b>${esc(w)}</b>`;
    else if (tag === 'c' || tag === 'p') out += `<code>${esc(w)}</code>`;
    else out += refLink(w, ctx, true);                    // @ref, @link
  }
  return out + autolink(esc(s.slice(last)), ctx);
}
function blocksHtml(blocks, ctx) {
  return blocks.map(b => {
    if (b.t === 'p') return `<p>${inline(b.text, ctx)}</p>`;
    if (b.t === 'code') return b.plain ? `<pre class="plain">${esc(b.code)}</pre>` : codeBlock(b.code);
    if (b.t === 'note') return `<p class="note${b.label === 'Deprecated' ? ' deprecated' : ''}"><b>${esc(b.label)}:</b> ${inline(b.text, ctx)}</p>`;
    if (b.t === 'list') return '<ul>' + b.items.map(it => `<li>${inline(it.text, ctx)}</li>`).join('') + '</ul>';
    if (b.t === 'h') return `<h4>${inline(b.text, ctx)}</h4>`;
    return '';
  }).join('');
}
function seeHtml(see, ctx) {
  if (!see.length) return '';
  return '<p class="also"><b>See also:</b> ' + see.map(s => {
    const m = /^([\w:$.]+(?:\(\))?)\s*(.*)$/.exec(s);
    return m ? refLink(m[1], ctx, true) + (m[2] ? ' ' + inline(m[2], ctx) : '') : inline(s, ctx);
  }).join(' · ') + '</p>';
}
function examplesHtml(owner, d, ctx, h) {
  if (!d.examples.length) return '';
  return `<${h}>Example${d.examples.length > 1 ? 's' : ''}</${h}>` + d.examples.map((code, i) => {
    const x = exByOwner.get(lc(owner) + '#' + i);
    const head = d.examples.length > 1 ? `<p class="ex-head">Example ${i + 1}</p>` : '';
    const bad = x && x.syntaxOk === false ? `<p class="ex-bad">Doesn't parse: ${esc(x.error || 'the TorqueScript compiler rejected it')}</p>` : '';
    return head + codeBlock(code) + bad;
  }).join('');
}
function paramsHtml(d, ctx, h) {
  if (!d.params.length) return '';
  return `<${h}>Parameters</${h}><div class="table-box"><table><thead><tr><th>Name</th><th>Description</th></tr></thead><tbody>` +
    d.params.map(p => `<tr><td class="n">${esc(p.name)}</td><td>${inline(p.text, ctx)}</td></tr>`).join('') + '</tbody></table></div>';
}
function returnsHtml(d, type, ctx, h) {
  if (!d.returns && (!type || type === 'void')) return '';
  return `<${h}>Returns</${h}><p>${type && type !== 'void' ? refLink(type, ctx, true) + (d.returns ? ': ' : '') : ''}${inline(d.returns, ctx)}</p>`;
}
// "Used in": up to SITE_MAX call sites, file:line and the line itself
function sitesHtml(entry, label, h, none) {
  if (!SCRIPTS) return '';
  if (!entry || !entry.n) return none ? `<p class="muted">${esc(none)}</p>` : '';
  const more = entry.n - entry.sites.length;
  return `<${h}>${esc(label)} <span class="badge">${entry.n}</span></${h}><ul class="sites">` +
    entry.sites.map(s => `<li><span class="loc">${esc(s.file)}:${s.line}</span><pre class="code">${highlight(s.code)}</pre></li>`).join('') + '</ul>' +
    (more > 0 ? `<p class="muted">and ${more} more</p>` : '');
}
function sigOf(returns, name, args) {
  let a = args.trim() || '()';
  if (!a.startsWith('(')) a = '( ' + a + ' )';
  return (returns ? returns + ' ' : '') + name + a;
}

// ------------------------------------------------------------------------------------------------
// page shell
// ------------------------------------------------------------------------------------------------
const TITLE = 'Torque3D script reference';
function page({ title, rel, body, side, crumbs, internal }) {
  return `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>${esc(title)} · Torque3D${internal ? ' internal' : ''}</title>
<link rel="stylesheet" href="${rel}docs.css">
<script src="${rel}search-index.js"></script><script src="${rel}docs.js" defer></script>
</head><body${internal ? ' class="internal"' : ''}>
<header class="top"><a class="brand" href="${rel}index.html">Torque3D<span>${internal ? 'internal' : 'script reference'}</span></a>
<nav class="topnav"><a href="${rel}categories.html">Categories</a><a href="${rel}classes.html">Classes</a><a href="${rel}functions.html">Functions</a><a href="${rel}enums.html">Enums</a><a href="${rel}variables.html">Variables</a>${SHIPPED ? `<a href="${rel}shipped.html">Shipped</a>` : ''}</nav>
<input class="search" type="search" placeholder="Search (/)" aria-label="Search the reference" data-rel="${rel}"><div class="results" hidden></div></header>
<div class="layout">${side ? `<aside class="side">${side}</aside>` : ''}<main class="content">${crumbs ? `<p class="crumbs">${crumbs}</p>` : ''}${body}<p class="forknote">${forkLine()}</p></main></div>
</body></html>
`;
}
// the sidebar of an item page: everything in its category
function catSideFor(catName, currentUrl, rel) {
  const cat = CATS.get(lc(catName));
  if (!cat) return '';
  const list = (items, label) => items.length ? `<p class="side-sub">${label}</p><ul>` + items.map(x =>
    `<li><a href="${rel}${x.url}"${x.url === currentUrl ? ' aria-current="page"' : ''}>${esc(x.full || x.name)}</a></li>`).join('') + '</ul>' : '';
  return `<p class="side-title"><a href="${rel}cat/${cat.slug}.html">${esc(cat.name)}</a></p>` +
    list(cat.classes, 'Classes') + list(cat.functions, 'Functions') + list(cat.enums, 'Enums') + list(cat.variables, 'Variables');
}
function catListSide(rel, current) {
  return `<p class="side-title"><a href="${rel}categories.html">Categories</a></p><ul>` +
    CAT_LIST.map(c => `<li><a href="${rel}cat/${c.slug}.html"${c === current ? ' aria-current="page"' : ''}>${esc(c.name)}</a></li>`).join('') + '</ul>';
}
const KIND_LABEL = { object: 'Object', netobject: 'Networked object', datablock: 'Datablock', event: 'Network event' };
const kindLabel = k => KIND_LABEL[k] || (k ? k.charAt(0).toUpperCase() + k.slice(1) : 'Object');
const catHref = name => 'cat/' + CATS.get(lc(name)).slug + '.html';
const catNote = (cat, rel) => `<p class="cat-note">In <a href="${rel}${catHref(cat)}">${esc(cat)}</a>.</p>`;

// ------------------------------------------------------------------------------------------------
// output folder, and a record of every page's ids and links for the link check at the end
// ------------------------------------------------------------------------------------------------
const OUT = OPT.out;
const MARK = '.docgen-output';
if (fs.existsSync(OUT)) {
  const has = fs.readdirSync(OUT);
  if (has.length && !has.includes(MARK)) { console.error(`${OUT} is not empty and wasn't written by this generator; refusing to clear it`); process.exit(1); }
  fs.rmSync(OUT, { recursive: true, force: true });
}
fs.mkdirSync(OUT, { recursive: true });
fs.writeFileSync(path.join(OUT, MARK), 'Written by Tools/docgen/build-docs.js; the whole folder is replaced on every run.\n');
const PAGES = new Map();                  // out-relative path -> { ids, links }
let nPages = 0;
function write(rel, text) {
  const file = path.join(OUT, rel);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, text);
  if (rel.endsWith('.html')) {
    nPages++;
    const ids = new Set(), links = [];
    for (const m of text.matchAll(/\sid="([^"]+)"/g)) ids.add(m[1]);
    for (const m of text.matchAll(/\shref="([^"]+)"/g)) links.push(m[1]);
    PAGES.set(rel.split(path.sep).join('/'), { ids, links });
  } else PAGES.set(rel.split(path.sep).join('/'), { ids: new Set(), links: [] });
}
write('docs.css', fs.readFileSync(path.join(HERE, 'docs.css'), 'utf8'));
write('docs.js', fs.readFileSync(path.join(HERE, 'docs.js'), 'utf8'));

// ------------------------------------------------------------------------------------------------
// source links: shipped files link to the repository at a fixed commit, so the links don't move
// ------------------------------------------------------------------------------------------------
const SOURCE = (() => {
  const run = args => { try { return require('child_process').execFileSync('git', ['-C', REPO, ...args], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim(); } catch (e) { return ''; } };
  let url = OPT['source-url'];
  if (url === 'none') return null;
  if (!url) {
    url = run(['remote', 'get-url', 'origin']).replace(/^git@github\.com:/, 'https://github.com/').replace(/\.git$/, '');
    if (!/^https:\/\//.test(url)) return null;
  }
  const ref = OPT['source-ref'] || run(['rev-parse', 'HEAD']);
  if (!ref) return null;
  const pushed = !!run(['branch', '-r', '--contains', ref]);
  if (!pushed) console.warn(`source links point at ${ref.slice(0, 10)}, which no remote branch contains yet; push it before publishing`);
  const scriptsInRepo = OPT.scripts && !path.relative(REPO, OPT.scripts).startsWith('..') ? path.relative(REPO, OPT.scripts).split(path.sep).join('/') : null;
  return { url: url.replace(/\/$/, ''), ref, pushed, scriptsInRepo };
})();
// Whose engine these pages describe: the repository they were built from, when there is one.
const forkRepo = () => SOURCE ? `<a href="${esc(SOURCE.url)}">${esc(SOURCE.url.replace(/^https:\/\/(www\.)?github\.com\//, ''))}</a>` : 'a Torque3D fork';
const forkLine = () => `Unofficial reference for ${forkRepo()}, not the official Torque3D documentation.`;
// A link to a file under the script folder (and a line), or '' when there is no repository to link to.
const srcUrl = (rel, line) => SOURCE && SOURCE.scriptsInRepo != null ?
  `${SOURCE.url}/blob/${SOURCE.ref}/${(SOURCE.scriptsInRepo ? SOURCE.scriptsInRepo + '/' : '') + rel.split('/').map(encodeURIComponent).join('/')}${line ? '#L' + line : ''}` : '';
const srcLink = (rel, line, text) => { const u = srcUrl(rel, line); return u ? `<a href="${esc(u)}"><code>${esc(text || rel + (line ? ':' + line : ''))}</code></a>` : `<code>${esc(text || rel + (line ? ':' + line : ''))}</code>`; };

// ------------------------------------------------------------------------------------------------
// shipped shaders and effects (shipped.js reads the declarations)
// ------------------------------------------------------------------------------------------------
const SHIPPED = OPT.scripts ? require('./shipped.js').parseShipped(OPT.scripts) : null;
const SHIP_ORDER = ['PostEffect', 'ShaderData', 'CustomMaterial', 'Material'];
const SHIP_INTRO = {
  PostEffect: 'Full-screen passes: each draws with a ShaderData into a target, at a render time or bin. Child effects run after their parent.',
  ShaderData: 'Shader programs: the HLSL files D3D11 and Vulkan compile and the GLSL files OpenGL compiles.',
  CustomMaterial: 'Materials with their own shaders, for surfaces the standard Material can\'t describe (water, sky, editor overlays).',
  Material: 'Standard materials declared in script (most come from asset files instead).'
};
const shipByClass = new Map(SHIP_ORDER.map(c => [c, []]));
if (SHIPPED) {
  const ids = new Set();
  for (const o of SHIPPED.objects) {
    let id = anchor('sh-' + lc(o.cls), o.name || (o.owner && o.owner.name ? o.owner.name + '-child' : path.posix.basename(o.file)) + (o.name ? '' : '-' + o.line));
    while (ids.has(id)) id += '-2';
    ids.add(id); o.id = id;
    o.label = o.name || `(unnamed${o.owner && o.owner.name ? ' child of ' + o.owner.name : ''})`;
    shipByClass.get(o.cls).push(o);
  }
  for (const list of shipByClass.values()) list.sort((a, b) => (!a.name - !b.name) || (lc(a.label) < lc(b.label) ? -1 : lc(a.label) > lc(b.label) ? 1 : 0));
  // who uses each object by name (shader = X; parents)
  for (const o of SHIPPED.objects) o.usedBy = [];
  for (const o of SHIPPED.objects)
    for (const [k, v] of o.fields) {
      if (v.inherited || v.value == null) continue;
      const t = SHIPPED.byName.get(lc(v.value));
      if (t && t !== o) t.usedBy.push({ o, field: k });
    }
}
const shipHref = (o, rel) => `${rel}shipped.html#${o.id}`;
// a field value, linked when it names a shipped object or a class
function shipValue(v, rel) {
  if (v.value == null) return `<code>${esc(v.raw)}</code>`;
  const t = SHIPPED.byName.get(lc(v.value));
  if (t) return `<a href="${shipHref(t, rel)}"><code>${esc(v.value)}</code></a>`;
  return `<code>${esc(v.value)}</code>`;
}

// ------------------------------------------------------------------------------------------------
// class pages
// ------------------------------------------------------------------------------------------------
function chainHtml(c, rel) {
  const parts = c.chain.slice().reverse().map(x => x === c ? `<b>${esc(x.name)}</b>` : `<a href="${rel}${x.url}">${esc(x.name)}</a>`);
  const root = c.chain[c.chain.length - 1];
  if (root.parent && !root.parentCls) parts.unshift(esc(root.parent) + ' <span class="badge">not exported</span>');
  return parts.join(' › ');
}
// "Inherited from X": each ancestor's members that nothing nearer redeclares, as links to the ancestor's page
function inheritedHtml(c, list, rel, noun) {
  const seen = new Set(c[list].map(m => lc(m.name)));
  let h = '';
  for (const a of c.chain.slice(1)) {
    const items = a[list].filter(m => !seen.has(lc(m.name)));
    items.forEach(m => seen.add(lc(m.name)));
    if (!items.length) continue;
    h += `<details class="inherited"><summary>Inherited from <b>${esc(a.name)}</b> (${plural(items.length, noun)})</summary><p class="also">` +
      items.map(m => `<a href="${rel}${a.url}#${m.id}">${esc(m.name)}</a>`).join(' ') + '</p></details>';
  }
  return h;
}
function memberHtml(c, m, kind, rel) {
  const ctx = { rel, self: c.url + '#' + m.id };
  const badges = (m.static ? '<span class="badge">static</span>' : '') + (m.d.internal ? '<span class="badge warn">internal</span>' : '') +
    (m.d.deprecated ? '<span class="badge warn">deprecated</span>' : '');
  const name = m.static ? c.name + '::' + m.name : m.name;
  let h = `<div class="member" id="${m.id}"><h3><a class="self" href="#${m.id}">${esc(name)}</a>${badges}</h3>` + codeBlock(sigOf(m.returns, name, m.args), 'sig');
  if (kind === 'method' && (m.minArgs !== m.maxArgs || isVariadic(m))) h += `<p class="muted">Takes ${argRange(m)} arguments.</p>`;
  if (m.d.brief) h += `<p>${inline(m.d.brief, ctx)}</p>`;
  h += blocksHtml(m.d.blocks, ctx) + paramsHtml(m.d, ctx, 'h4') + returnsHtml(m.d, m.returns, ctx, 'h4') + examplesHtml(c.name + '::' + m.name, m.d, ctx, 'h4') + seeHtml(m.d.see, ctx);
  if (kind === 'method') {
    const e = SCRIPTS && SCRIPTS.calls.get('m:' + lc(m.name));
    h += sitesHtml(e, 'Used in the scripts (any object with a method of this name)', 'h4', 'No calls to a method of this name in the scripts.');
  } else if (kind === 'callback') {
    const e = SCRIPTS && SCRIPTS.defs.get('m:' + lc(m.name));
    h += sitesHtml(e, 'Defined in the scripts (any namespace)', 'h4', 'No script defines a function of this name.');
  }
  return h + '</div>';
}
// a class's fields by group, groups in the order the class declares them
function fieldGroups(c) {
  const groups = new Map();
  for (const f of c.fields) { const g = f.group || 'Ungrouped'; if (!groups.has(g)) groups.set(g, []); groups.get(g).push(f); }
  return groups;
}
function fieldsHtml(c, rel) {
  let h = '';
  for (const [g, list] of fieldGroups(c)) {
    h += `<h3>${esc(g)}</h3><div class="table-box"><table><thead><tr><th>Name</th><th>Type</th><th>Description</th></tr></thead><tbody>` +
      list.map(f => {
        const ctx = { rel, self: c.url + '#' + f.id };
        const name = esc(f.name) + (f.count > 1 ? `[${f.count}]` : '');
        const badge = (f.protected ? '<span class="badge" title="Setting it runs engine code that may check or change the value">protected</span>' : '') +
          (f.d.internal ? '<span class="badge warn">internal</span>' : '') + (f.d.deprecated ? '<span class="badge warn">deprecated</span>' : '');
        const doc = (f.d.brief ? `<p>${inline(f.d.brief, ctx)}</p>` : '') + blocksHtml(f.d.blocks, ctx) + examplesHtml(c.name + '::' + f.name, f.d, ctx, 'h4') + seeHtml(f.d.see, ctx);
        return `<tr id="${f.id}"><td class="n">${name}${badge}</td><td class="t">${refLink(f.type, ctx, false)}</td><td>${doc}</td></tr>`;
      }).join('') + '</tbody></table></div>';
  }
  return h;
}
function classPage(c) {
  const rel = '../', ctx = { rel, self: c.url };
  let body = `<p class="kinds"><span class="kind">${esc(kindLabel(c.kind))}</span>${c.d.internal ? '<span class="badge warn">internal</span>' : ''}${c.d.deprecated ? '<span class="badge warn">deprecated</span>' : ''}</p><h1>${esc(c.name)}</h1>`;
  if (c.d.brief) body += `<p class="lede">${inline(c.d.brief, ctx)}</p>`;
  body += `<p class="chain">${chainHtml(c, rel)}</p>`;
  body += blocksHtml(c.d.blocks, ctx) + examplesHtml(c.name, c.d, ctx, 'h3') + seeHtml(c.d.see, ctx);
  if (c.children.length) body += `<p class="also"><b>Derived classes:</b> ${c.children.map(x => `<a href="${rel}${x.url}">${esc(x.name)}</a>`).join(' ')}</p>`;
  const inhCount = list => c.chain.slice(1).reduce((n, a) => n + a[list].length, 0);
  body += '<p class="toc">' + [['fields', 'Fields', c.fields.length], ['methods', 'Methods', c.methods.length], ['callbacks', 'Callbacks', c.callbacks.length]]
    .filter(x => x[2] || inhCount(x[0])).map(x => `<a href="#${x[0]}">${x[1]} (${x[2]})</a>`).join('') +
    ((shipByClass.get(c.name) || []).length ? `<a href="#shipped">Shipped examples (${shipByClass.get(c.name).length})</a>` : '') + '</p>';
  if (c.fields.length || inhCount('fields')) body += '<h2 id="fields">Fields</h2>' + fieldsHtml(c, rel) + inheritedHtml(c, 'fields', rel, 'field');
  if (c.methods.length || inhCount('methods')) body += '<h2 id="methods">Methods</h2>' + c.methods.map(m => memberHtml(c, m, 'method', rel)).join('') + inheritedHtml(c, 'methods', rel, 'method');
  if (c.callbacks.length || inhCount('callbacks')) body += '<h2 id="callbacks">Callbacks</h2>' +
    (c.callbacks.length ? '<p class="muted">The engine calls these on the object; define them in script (<code>function ' + esc(c.name) + '::' + esc(c.callbacks[0].name) + '(%this, ...)</code>).</p>' : '') +
    c.callbacks.map(m => memberHtml(c, m, 'callback', rel)).join('') + inheritedHtml(c, 'callbacks', rel, 'callback');
  const shipped = shipByClass.get(c.name);
  if (shipped && shipped.length) {
    const named = shipped.filter(o => o.name);
    body += `<h2 id="shipped">Shipped examples</h2><p>The template declares ${plural(shipped.length, c.name + ' object')} in script` +
      `; <a href="${rel}shipped.html#sh-${lc(c.name)}">all of them, with their files, are listed on Shipped shaders and effects</a>.</p>` +
      `<p class="also">${named.slice(0, 40).map(o => `<a href="${shipHref(o, rel)}"><code>${esc(o.name)}</code></a>`).join(' ')}${named.length > 40 ? ` and ${named.length - 40} more` : ''}</p>`;
  }
  body += catNote(c.cat, rel);
  return page({ title: c.name, rel, body, side: catSideFor(c.cat, c.url, rel),
    crumbs: `<a href="${rel}classes.html">Classes</a> › <a href="${rel}${catHref(c.cat)}">${esc(c.cat)}</a>` });
}
for (const c of CLS) write(c.url, classPage(c));

// ------------------------------------------------------------------------------------------------
// function, enum and variable pages
// ------------------------------------------------------------------------------------------------
function functionPage(f) {
  const rel = '../', ctx = { rel, self: f.url };
  let body = `<p class="kinds"><span class="kind">Function</span>${f.namespace ? `<span class="badge">namespace ${esc(f.namespace)}</span>` : ''}${f.d.internal ? '<span class="badge warn">internal</span>' : ''}${f.d.deprecated ? '<span class="badge warn">deprecated</span>' : ''}</p><h1>${esc(f.full)}</h1>`;
  if (f.d.brief) body += `<p class="lede">${inline(f.d.brief, ctx)}</p>`;
  body += codeBlock(sigOf(f.returns, f.full, f.args), 'sig');
  if (f.minArgs !== f.maxArgs || isVariadic(f)) body += `<p class="muted">Takes ${argRange(f)} arguments.</p>`;
  body += blocksHtml(f.d.blocks, ctx) + paramsHtml(f.d, ctx, 'h2') + returnsHtml(f.d, f.returns, ctx, 'h2') + examplesHtml(f.full, f.d, ctx, 'h2') + seeHtml(f.d.see, ctx);
  const e = SCRIPTS && SCRIPTS.calls.get(f.namespace ? 'n:' + lc(f.full) : 'f:' + lc(f.name));
  body += sitesHtml(e, 'Used in the scripts', 'h2', 'Not called from the scripts.');
  const over = SCRIPTS && !f.namespace && SCRIPTS.defs.get('f:' + lc(f.name));
  if (over) body += sitesHtml(over, 'Also defined in the scripts (replaces or wraps the engine function)', 'h2');
  body += catNote(f.cat, rel);
  return page({ title: f.full, rel, body, side: catSideFor(f.cat, f.url, rel),
    crumbs: `<a href="${rel}functions.html">Functions</a> › <a href="${rel}${catHref(f.cat)}">${esc(f.cat)}</a>` });
}
for (const f of FUNCS) write(f.url, functionPage(f));

function enumValue(e, v) {
  if (!e.bitfield || typeof v.value !== 'number') return esc(str(v.value));
  return esc(String(v.value)) + ` <span class="muted">0x${(v.value >>> 0).toString(16)}</span>`;
}
function enumPage(e) {
  const rel = '../', ctx = { rel, self: e.url };
  let body = `<p class="kinds"><span class="kind">${e.bitfield ? 'Bitfield' : 'Enum'}</span></p><h1>${esc(e.name)}</h1>`;
  if (e.d.brief) body += `<p class="lede">${inline(e.d.brief, ctx)}</p>`;
  body += blocksHtml(e.d.blocks, ctx);
  if (e.bitfield) body += '<p class="muted">A bitfield: its values are flags that can be combined.</p>';
  body += `<h2>Values</h2><div class="table-box"><table><thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead><tbody>` +
    e.values.map(v => `<tr id="${v.id}"><td class="n">${esc(v.name)}</td><td class="t">${enumValue(e, v)}</td><td>${v.d.brief ? inline(v.d.brief, ctx) : ''}${blocksHtml(v.d.blocks, ctx)}</td></tr>`).join('') +
    '</tbody></table></div>';
  body += examplesHtml(e.name, e.d, ctx, 'h2') + seeHtml(e.d.see, ctx);
  const users = fieldsByType.get(lc(e.name)) || [];
  if (users.length) body += '<h2>Fields of this type</h2><p class="also">' + users.map(u => `<a href="${rel}${u.cls.url}#${u.f.id}">${esc(u.cls.name + '::' + u.f.name)}</a>`).join(' ') + '</p>';
  body += catNote(e.cat, rel);
  return page({ title: e.name, rel, body, side: catSideFor(e.cat, e.url, rel),
    crumbs: `<a href="${rel}enums.html">Enums</a> › <a href="${rel}${catHref(e.cat)}">${esc(e.cat)}</a>` });
}
for (const e of ENUMS) write(e.url, enumPage(e));

// variables: one page, grouped by prefix
const VAR_GROUPS = new Map();
for (const v of VARS) { if (!VAR_GROUPS.has(v.prefix)) VAR_GROUPS.set(v.prefix, []); VAR_GROUPS.get(v.prefix).push(v); }
const varGroupList = [...VAR_GROUPS.keys()].sort((a, b) => (a === '(no prefix)') - (b === '(no prefix)') || (lc(a) < lc(b) ? -1 : 1));
const varGroupId = p => 'g-' + (lc(p).replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || 'none');
{
  const rel = '', ctx = { rel, self: 'variables.html' };
  let body = `<h1>Global variables</h1><p class="lede">${plural(VARS.length, 'engine variable')} that scripts can read or set (<code>$name</code>), grouped by prefix.</p>`;
  for (const p of varGroupList) {
    body += `<h2 id="${varGroupId(p)}">${esc(p)}</h2><div class="table-box"><table><thead><tr><th>Name</th><th>Type</th><th>Description</th></tr></thead><tbody>` +
      VAR_GROUPS.get(p).map(v => `<tr id="${v.id}"><td class="n">${esc(v.name)}</td><td class="t">${refLink(v.type, ctx, false)}</td><td>${v.d.brief ? `<p>${inline(v.d.brief, ctx)}</p>` : ''}${blocksHtml(v.d.blocks, ctx)}${examplesHtml(v.name, v.d, ctx, 'h4')}${seeHtml(v.d.see, ctx)}${v.cat !== 'Other' ? `<p class="muted">In <a href="${catHref(v.cat)}">${esc(v.cat)}</a>.</p>` : ''}</td></tr>`).join('') +
      '</tbody></table></div>';
  }
  const side = '<p class="side-title"><a href="variables.html">Variables</a></p><ul>' + varGroupList.map(p => `<li><a href="#${varGroupId(p)}">${esc(p)}</a></li>`).join('') + '</ul>';
  write('variables.html', page({ title: 'Global variables', rel, body, side }));
}

// ------------------------------------------------------------------------------------------------
// category pages, lists, the class tree, home
// ------------------------------------------------------------------------------------------------
function itemsTable(items, rel, nameOf, extra) {
  return `<div class="table-box"><table class="items"><thead><tr><th>Name</th><th>Summary</th></tr></thead><tbody>` +
    items.map(x => `<tr><td><a href="${rel}${x.url}"><code>${esc(nameOf(x))}</code></a>${extra ? extra(x) : ''}</td><td>${esc(summaryOf(x.d))}</td></tr>`).join('') + '</tbody></table></div>';
}
const kindBadge = c => c.kind && c.kind !== 'object' ? `<span class="badge">${esc(c.kind)}</span>` : '';
for (const cat of CAT_LIST) {
  const rel = '../';
  let body = `<h1>${esc(cat.name)}</h1><p class="lede">${[[cat.classes, 'class', 'classes'], [cat.functions, 'function'], [cat.enums, 'enum'], [cat.variables, 'variable']]
    .filter(x => x[0].length).map(x => plural(x[0].length, x[1], x[2])).join(', ')}.${cat.name === 'Other' ? ' These items have no <code>@ingroup</code> in their documentation.' : ''}</p>`;
  if (cat.classes.length) body += '<h2>Classes</h2>' + itemsTable(cat.classes, rel, x => x.name, kindBadge);
  if (cat.functions.length) body += '<h2>Functions</h2>' + itemsTable(cat.functions, rel, x => x.full);
  if (cat.enums.length) body += '<h2>Enums</h2>' + itemsTable(cat.enums, rel, x => x.name, x => x.bitfield ? '<span class="badge">bitfield</span>' : '');
  if (cat.variables.length) body += '<h2>Variables</h2>' + itemsTable(cat.variables, rel, x => x.name);
  write('cat/' + cat.slug + '.html', page({ title: cat.name, rel, body, side: catListSide(rel, cat), crumbs: `<a href="${rel}categories.html">Categories</a>` }));
}
write('categories.html', page({ title: 'Categories', rel: '', side: catListSide('', null),
  body: '<h1>Categories</h1><p class="lede">Every class, function, enum and variable, grouped by the <code>@ingroup</code> of its documentation.</p><div class="cards">' +
    CAT_LIST.map(c => `<a class="card" href="cat/${c.slug}.html"><b>${esc(c.name)}</b><span>${plural(catCount(c), 'item')}</span></a>`).join('') + '</div>' }));

function treeHtml(list, rel, top) {
  return `<ul class="tree${top ? ' top' : ''}">` + list.map(c => `<li><a href="${rel}${c.url}">${esc(c.name)}</a>${kindBadge(c)} <span class="muted">${esc(summaryOf(c.d))}</span>` +
    (c.children.length ? treeHtml(c.children, rel, false) : '') + '</li>').join('') + '</ul>';
}
const ROOTS = CLS.filter(c => !c.parentCls);
// classes whose parent chain loops back on itself have no root; list them apart so they still appear
const LOOPED = CLS.filter(c => c.chain[c.chain.length - 1].parentCls);
write('classes.html', page({ title: 'Class tree', rel: '', side: catListSide('', null),
  body: `<h1>Class tree</h1><p class="lede">All ${plural(CLS.length, 'class', 'classes')}, each under the class it derives from.</p>` + treeHtml(ROOTS, '', true) +
    (LOOPED.length ? '<h2>Classes in a parent loop</h2><p class="also">' + LOOPED.map(c => `<a href="${c.url}">${esc(c.name)}</a>`).join(' ') + '</p>' : '') }));
write('functions.html', page({ title: 'Functions', rel: '', side: catListSide('', null),
  body: `<h1>Functions</h1><p class="lede">${plural(FUNCS.length, 'global function')} (including functions in a namespace, such as <code>Ns::name</code>).</p>` + itemsTable(FUNCS, '', x => x.full) }));
write('enums.html', page({ title: 'Enums', rel: '', side: catListSide('', null),
  body: `<h1>Enums and bitfields</h1><p class="lede">${plural(ENUMS.length, 'enum')}; the values a field or argument of that type can take.</p>` +
    itemsTable(ENUMS, '', x => x.name, x => x.bitfield ? '<span class="badge">bitfield</span>' : '') }));

const N = {
  classes: CLS.length, methods: CLS.reduce((n, c) => n + c.methods.length, 0), fields: CLS.reduce((n, c) => n + c.fields.length, 0),
  callbacks: CLS.reduce((n, c) => n + c.callbacks.length, 0), functions: FUNCS.length, enums: ENUMS.length, variables: VARS.length, examples: ALL_EXAMPLES.length
};
{
  const ver = [ENGINE.appName, ENGINE.version].filter(Boolean).join(' ');
  const card = (n, label, href) => `<a class="card" href="${href}"><b class="big">${n}</b><span>${label}</span></a>`;
  const body = `<h1>${TITLE}</h1><p class="lede">Every class, function, variable and enum that the engine gives TorqueScript, from the engine's own export${ver ? ` (${esc(ver)}` + (ENGINE.exportedAt ? `, exported ${esc(ENGINE.exportedAt)}` : '') + ')' : ''}. Press <kbd>/</kbd> to search.</p>
<div class="note"><strong>Unofficial.</strong> These pages describe ${forkRepo()}${SOURCE ? `, built from commit <a href="${esc(SOURCE.url + '/tree/' + SOURCE.ref)}"><code>${esc(SOURCE.ref.slice(0, 10))}</code></a>` : ''}: upstream Torque3D plus this fork's additions (the Vulkan renderer, ray and path tracing, and more), which upstream does not have. They are not the official Torque3D documentation, which is at <a href="https://docs.torque3d.org/">docs.torque3d.org</a> and <a href="https://reference.torque3d.org/">reference.torque3d.org</a>.</div>
<div class="cards">${card(N.classes, 'classes', 'classes.html')}${card(N.methods, 'methods', 'classes.html')}${card(N.fields, 'fields', 'classes.html')}${card(N.callbacks, 'callbacks', 'classes.html')}${card(N.functions, 'functions', 'functions.html')}${card(N.enums, 'enums', 'enums.html')}${card(N.variables, 'variables', 'variables.html')}</div>
<h2>Categories</h2><div class="cards">${CAT_LIST.map(c => `<a class="card" href="cat/${c.slug}.html"><b>${esc(c.name)}</b><span>${plural(catCount(c), 'item')}</span></a>`).join('')}</div>
<h2>Where to start</h2><p>The <a href="classes.html">class tree</a> shows how the classes derive from each other${ROOTS.length ? ` (the roots include ${ROOTS.slice(0, 3).map(c => `<a href="${c.url}"><code>${esc(c.name)}</code></a>`).join(', ')})` : ''}. A class page lists its own fields, methods and callbacks, and links to what it inherits.</p>${SHIPPED ? `<p>To write a post effect, shader or custom material, start from a working one: <a href="shipped.html">Shipped shaders and effects</a> lists the ${SHIPPED.objects.length} the template declares, with links to their scripts and shader files.</p>` : ''}
<p class="muted">Examples come from the doc strings; ${N.examples} in all. Their checks: <a href="internal/checks.html">internal/checks.html</a>. A Markdown copy of this reference is in <code>claude/</code>.</p>`;
  write('index.html', page({ title: TITLE, rel: '', body }));
}

// ------------------------------------------------------------------------------------------------
// shipped.html: every shipped ShaderData, PostEffect, CustomMaterial and Material, with links to its files
// ------------------------------------------------------------------------------------------------
if (SHIPPED) {
  const rel = '';
  const STATUS = { ok: '', case: '<span class="badge warn">case differs</span>', missing: '<span class="badge warn">missing</span>' };
  const shaderRows = o => o.shaders.map(s => {
    const file = s.path ? (s.status === 'missing' ? `<code>${esc(s.path)}</code>` : srcLink(s.actual, 0, s.path)) : `<code>${esc(s.raw)}</code>`;
    const note = s.status === 'case' ? ` <span class="muted">(the file is <code>${esc(s.actual)}</code>; Torque matches either)</span>` : '';
    return `<tr><td><code>${esc(s.field)}</code></td><td>${file} ${STATUS[s.status] || ''}${note}${s.inherited ? ` <span class="muted">from ${esc(s.inherited)}</span>` : ''}</td></tr>`;
  }).join('');
  const SKIP = new Set(require('./shipped.js').SHADER_FIELDS.map(lc));
  const fieldRows = o => [...o.fields].filter(([k]) => !SKIP.has(lc(k))).map(([k, v]) =>
    `<tr><td><code>${esc(k)}</code></td><td>${shipValue(v, rel)}${v.inherited ? ` <span class="muted">from ${esc(v.inherited)}</span>` : ''}</td></tr>`).join('');
  const objHtml = o => {
    const cls = classByL.get(lc(o.cls));
    let h = `<div class="member" id="${o.id}"><h3><a class="self" href="#${o.id}">${esc(o.label)}</a> <span class="badge">${cls ? `<a href="${cls.url}">${esc(o.cls)}</a>` : esc(o.cls)}</span></h3>`;
    const facts = [`Declared in ${srcLink(o.file, o.line)}`];
    if (o.parent) { const p = SHIPPED.byName.get(lc(o.parent)); facts.push(`copies ${p ? `<a href="${shipHref(p, rel)}"><code>${esc(o.parent)}</code></a>` : `<code>${esc(o.parent)}</code>`}`); }
    if (o.owner) facts.push(`runs after <a href="${shipHref(o.owner, rel)}"><code>${esc(o.owner.label)}</code></a>`);
    h += `<p>${facts.join('; ')}.</p>`;
    const rows = shaderRows(o) + fieldRows(o);
    if (rows) h += `<div class="table-box"><table><tbody>${rows}</tbody></table></div>`;
    if (o.children.length) h += `<p class="also"><b>Child effects:</b> ${o.children.map(x => `<a href="${shipHref(x, rel)}"><code>${esc(x.label)}</code></a>`).join(' ')}</p>`;
    const users = [...new Map(o.usedBy.map(u => [u.o, u])).values()];
    if (users.length) h += `<p class="also"><b>Used by:</b> ${users.map(u => `<a href="${shipHref(u.o, rel)}"><code>${esc(u.o.label)}</code></a>`).join(' ')}</p>`;
    return h + '</div>';
  };
  const problems = SHIPPED.problems;
  const nCase = problems.filter(x => x.status === 'case').length, nMissing = problems.length - nCase;
  const counts = SHIP_ORDER.map(c => [c, shipByClass.get(c).length]).filter(x => x[1]);
  let body = `<h1>Shipped shaders and effects</h1><p class="lede">The ${counts.map(([c, n]) => plural(n, c + ' object')).join(', ')} that the template's scripts declare, with the shader files each one names${SOURCE ? '' : ' (no repository to link to was found, so files are listed without links)'}. Read from ${plural(SHIPPED.files, 'script')} under <code>${esc(SOURCE && SOURCE.scriptsInRepo != null ? SOURCE.scriptsInRepo : path.basename(OPT.scripts))}</code>.</p>`;
  if (SOURCE) body += `<p class="muted">Links go to <a href="${esc(SOURCE.url)}">${esc(SOURCE.url.replace(/^https:\/\//, ''))}</a> at commit <a href="${esc(SOURCE.url + '/tree/' + SOURCE.ref)}"><code>${esc(SOURCE.ref.slice(0, 10))}</code></a>, the commit these pages were built from. This is the unofficial fork with the Vulkan backend: its shaders also build for Vulkan, and the <code>RT*</code> effects exist only here.</p>`;
  if (problems.length) body += `<div class="note"><p><b>File checks:</b> ${nMissing ? plural(nMissing, 'shader file') + ' named by shipped objects ' + (nMissing === 1 ? 'doesn\'t' : 'don\'t') + ' exist' : 'every named shader file exists'}${nCase ? `; ${plural(nCase, 'path')} ${nCase === 1 ? 'differs' : 'differ'} from the file only in capitalisation (Torque finds them anyway, on every platform)` : ''}.</p><ul>` +
    problems.map(x => `<li><a href="#${x.obj.id}"><code>${esc(x.obj.label)}</code></a> <code>${esc(x.field)}</code>: <code>${esc(x.path)}</code> ${x.status === 'missing' ? 'is missing' : `is <code>${esc(x.actual)}</code>`}</li>`).join('') + '</ul></div>';
  body += '<p class="toc">' + counts.map(([c, n]) => `<a href="#sh-${lc(c)}">${c} (${n})</a>`).join('') + '</p>';
  for (const [c] of counts) body += `<h2 id="sh-${lc(c)}">${esc(c)}</h2><p class="muted">${esc(SHIP_INTRO[c])}</p>` + shipByClass.get(c).map(objHtml).join('');
  const side = '<p class="side-title"><a href="shipped.html">Shipped</a></p>' + counts.map(([c]) =>
    `<p class="side-sub"><a href="#sh-${lc(c)}">${esc(c)}</a></p><ul>` + shipByClass.get(c).filter(o => o.name).map(o => `<li><a href="#${o.id}">${esc(o.name)}</a></li>`).join('') + '</ul>').join('');
  write('shipped.html', page({ title: 'Shipped shaders and effects', rel, body, side }));
}

// ------------------------------------------------------------------------------------------------
// search index
// ------------------------------------------------------------------------------------------------
{
  const idx = [];
  const s = d => shorten(firstSentence(plainInline(d.brief || '')), 110);
  for (const c of CLS) {
    idx.push({ n: c.name, k: 'class', c: c.cat, u: c.url, s: s(c.d) });
    for (const f of c.fields) idx.push({ n: c.name + '::' + f.name, k: 'field', c: '', u: c.url + '#' + f.id, s: s(f.d) });
    for (const m of c.methods) idx.push({ n: c.name + '::' + m.name, k: 'method', c: '', u: c.url + '#' + m.id, s: s(m.d) });
    for (const b of c.callbacks) idx.push({ n: c.name + '::' + b.name, k: 'callback', c: '', u: c.url + '#' + b.id, s: s(b.d) });
  }
  for (const f of FUNCS) idx.push({ n: f.full, k: 'function', c: f.cat, u: f.url, s: s(f.d) });
  for (const e of ENUMS) idx.push({ n: e.name, k: e.bitfield ? 'bitfield' : 'enum', c: e.cat, u: e.url, s: s(e.d) });
  for (const v of VARS) idx.push({ n: v.name, k: 'variable', c: v.cat, u: v.url, s: s(v.d) });
  if (SHIPPED) for (const o of SHIPPED.objects) if (o.name) idx.push({ n: o.name, k: 'shipped ' + o.cls, u: 'shipped.html#' + o.id, s: o.file });
  for (const x of idx) { if (!x.c) delete x.c; if (!x.s) delete x.s; }
  write('search-index.js', '// generated by Tools/docgen/build-docs.js\nwindow.T3D_DOCS_INDEX = ' + JSON.stringify(idx) + ';\n');
}

// ------------------------------------------------------------------------------------------------
// checks.json and internal/checks.html
// ------------------------------------------------------------------------------------------------
// coverage: an item "has prose" when it has a description, or engine prose of at least PROSE_MIN characters
const COVER = { total: ITEMS.length, described: 0, engine: 0, prose: 0, thin: 0, byKind: {} };
const THIN = [];
for (const it of ITEMS) {
  const k = COVER.byKind[it.kind] || (COVER.byKind[it.kind] = { total: 0, prose: 0, thin: 0 });
  k.total++;
  const has = !!it.desc || it.engineProse;
  if (it.desc) COVER.described++; else if (it.engineProse) COVER.engine++;
  if (has) { COVER.prose++; k.prose++; continue; }
  COVER.thin++; k.thin++;
  THIN.push({ key: it.key, kind: it.kind, category: (it.cls || it.item).cat, text: proseOf(it.item.d) });
}
write('internal/thin.json', JSON.stringify({ generated: new Date().toISOString(), proseMin: PROSE_MIN, count: THIN.length, items: THIN }, null, 1) + '\n');
// The descriptions folder relative to the repository, so no local path reaches the published pages.
const descDirShown = DESCS.dir ? path.relative(path.resolve(__dirname, '..', '..'), path.resolve(DESCS.dir)).split(path.sep).join('/') : DESCS.dir;
const descReport = { dir: descDirShown, files: DESCS.files, keys: DESCS.keys, applied: DESCS.applied, unmatched: DESCS.unmatched, duplicates: DESCS.duplicates, errors: DESCS.errors };
write('checks.json', JSON.stringify({
  generated: new Date().toISOString(), input: path.basename(OPT.in), scripts: SCRIPTS ? { files: SCRIPTS.files, lines: SCRIPTS.lines } : null,
  summary: CHECKS.counts, issues: CHECKS.issues.map(({ url, ...rest }) => rest),
  descriptions: descReport, coverage: COVER,
  shipped: SHIPPED ? { objects: SHIPPED.objects.length, problems: SHIPPED.problems.map(x => ({ object: x.obj.label, class: x.obj.cls, file: x.obj.file, line: x.obj.line, field: x.field, path: x.path, actual: x.actual, status: x.status })) } : null
}, null, 1) + '\n');
{
  const rel = '../', k = CHECKS.counts;
  const KIND = { parse: 'Doesn\'t parse', unknown: 'Unknown function', args: 'Argument count' };
  let body = `<h1>Checks</h1><p class="toc"><a href="#examples">Examples</a><a href="#descriptions">Descriptions</a><a href="#coverage">Coverage</a></p><h2 id="examples">Examples</h2><p class="lede">${plural(k.examples, 'example')} from the doc strings. ${k.parseErrors} don't parse; ${plural(k.unknownCalls, 'call')} to unknown functions; ${plural(k.argCount, 'call')} with the wrong number of arguments (${k.callsChecked} of ${k.callsSeen} calls could be checked).</p>
<p class="muted">How it checks: "doesn't parse" comes from the exporter (the TorqueScript compiler parsed each example). The rest is static: a call <code>name(</code> must be an engine function or a function defined in the scripts${SCRIPTS ? ` (${SCRIPTS.files} files under the script folder)` : ' (no script folder was read)'} or in the example itself, and its argument count must fit the function's. A method call <code>%x.name(</code> is checked only when exactly one class has a method of that name and no script defines one, since the object's class isn't known.</p>`;
  if (CHECKS.issues.length) {
    body += `<div class="table-box"><table><thead><tr><th>Example</th><th>Problem</th><th>Line</th></tr></thead><tbody>` +
      CHECKS.issues.map(is => `<tr><td class="n">${is.url ? `<a href="${rel}${is.url}">${esc(is.owner)}</a>` : esc(is.owner)} #${is.index + 1}</td><td><span class="badge ${is.kind === 'parse' ? 'bad' : 'warn'}">${KIND[is.kind]}</span> ${esc(is.message)}</td><td>${is.code ? `<code>${esc(is.code)}</code>` : ''}</td></tr>`).join('') +
      '</tbody></table></div>';
  } else body += '<p>No problems found.</p>';
  // descriptions and coverage
  const pct = (a, b) => b ? Math.round(a / b * 100) + '%' : '-';
  body += `<h2 id="descriptions">Descriptions</h2><p>${plural(DESCS.keys, 'key')} in ${plural(DESCS.files.length, 'file')}${descDirShown ? ` (<code>${esc(descDirShown)}</code>)` : ''}; ${DESCS.applied} applied.</p>`;
  const probs = DESCS.unmatched.map(u => [u.file, u.key, u.why === 'no such item' ? 'Names no item in the export (a typo?)' : 'Empty text'])
    .concat(DESCS.duplicates.map(u => [u.file, u.key, 'Also in ' + u.first + '; that one is used'])).concat(DESCS.errors.map(e => [e.file, '', 'Not read: ' + e.error]));
  if (probs.length) body += '<div class="table-box"><table><thead><tr><th>File</th><th>Key</th><th>Problem</th></tr></thead><tbody>' +
    probs.map(r => `<tr><td class="n">${esc(r[0])}</td><td class="n">${esc(r[1])}</td><td><span class="badge warn">key</span> ${esc(r[2])}</td></tr>`).join('') + '</tbody></table></div>';
  body += `<h2 id="coverage">Coverage</h2><p>${COVER.prose} of ${COVER.total} items (${pct(COVER.prose, COVER.total)}) have prose: ${COVER.described} from a description, ${COVER.engine} from the engine doc (at least ${PROSE_MIN} characters). ${COVER.thin} are thin; they are listed in <a href="thin.json">thin.json</a>.</p>` +
    '<div class="table-box"><table><thead><tr><th>Kind</th><th>Items</th><th>With prose</th><th>Thin</th></tr></thead><tbody>' +
    Object.entries(COVER.byKind).map(([kd, v]) => `<tr><td>${esc(kd)}</td><td>${v.total}</td><td>${v.prose} (${pct(v.prose, v.total)})</td><td>${v.thin}</td></tr>`).join('') + '</tbody></table></div>';
  write('internal/checks.html', page({ title: 'Checks', rel, body, internal: true, crumbs: `<a href="${rel}index.html">Reference</a>` }));
}

// ------------------------------------------------------------------------------------------------
// Markdown copy for Claude: claude/<category>.md, each item under "### Name"; claude/INDEX.md
// ------------------------------------------------------------------------------------------------
const mdInline = s => isDesc(s) ? s.slice(1) : String(s).replace(/@(a|e|em)\b[ \t]*([\w$%:.\-]*[\w$%)])/g, '*$2*').replace(/@b\b[ \t]*([\w$%:.\-]*[\w$%)])/g, '**$1**')
  .replace(/@(c|p|ref|link)\b[ \t]*([\w$%:.\-]*[\w$%)])/g, '`$2`').replace(/@endlink\b/g, '').replace(/@[{}]/g, '').replace(/[ \t]+/g, ' ').trim();
function mdDoc(d, owner) {
  let t = d.brief ? mdInline(d.brief) + '\n\n' : '';
  for (const b of d.blocks) {
    if (b.t === 'p') t += mdInline(b.text) + '\n\n';
    else if (b.t === 'code') t += '```' + (b.plain ? '' : 'torquescript') + '\n' + b.code + '\n```\n\n';
    else if (b.t === 'note') t += `> **${b.label}:** ${mdInline(b.text)}\n\n`;
    else if (b.t === 'list') t += b.items.map(it => '- ' + mdInline(it.text)).join('\n') + '\n\n';
    else if (b.t === 'h') t += `**${mdInline(b.text)}**\n\n`;
  }
  if (d.params.length) t += 'Parameters:\n' + d.params.map(p => `- \`${p.name}\`: ${mdInline(p.text)}`).join('\n') + '\n\n';
  if (d.returns) t += 'Returns: ' + mdInline(d.returns) + '\n\n';
  d.examples.forEach((code, i) => {
    const x = exByOwner.get(lc(owner) + '#' + i);
    t += (x && x.syntaxOk === false ? `Example (doesn't parse: ${x.error || 'rejected by the compiler'}):` : 'Example:') + '\n\n```torquescript\n' + code + '\n```\n\n';
  });
  if (d.see.length) t += 'See also: ' + d.see.map(s => '`' + s + '`').join(', ') + '\n\n';
  return t;
}
function mdClass(c) {
  let t = `### ${c.name}\n\n*${kindLabel(c.kind).toLowerCase()}` + (c.chain.length > 1 ? `; inherits ${c.chain.slice(1).map(x => x.name).join(' > ')}` : '') +
    (c.d.internal ? '; internal' : '') + '*\n\n' + mdDoc(c.d, c.name);
  if (c.chain.length > 1) t += `Also has every field, method and callback of ${c.chain.slice(1).map(x => '`' + x.name + '`').join(', ')} (see those classes).\n\n`;
  if (c.fields.length) {
    t += '#### Fields\n\n';
    for (const [g, list] of fieldGroups(c)) {
      t += `**${g}**\n\n`;
      for (const f of list) {
        const doc = mdDoc(f.d, c.name + '::' + f.name).trim().replace(/\n\n+/g, ' ');
        t += `- \`${f.name}${f.count > 1 ? '[' + f.count + ']' : ''}\` (${f.type || 'unknown type'}${f.protected ? ', protected' : ''})${doc ? ': ' + doc : ''}\n`;
      }
      t += '\n';
    }
  }
  for (const m of c.methods) {
    t += `#### ${c.name}::${m.name}\n\n\`\`\`torquescript\n${sigOf(m.returns, m.static ? c.name + '::' + m.name : m.name, m.args)}\n\`\`\`\n\n` +
      (m.static ? 'Static: call it as `' + c.name + '::' + m.name + '(...)`.\n\n' : '') + mdDoc(m.d, c.name + '::' + m.name);
  }
  for (const b of c.callbacks) {
    t += `#### ${c.name}::${b.name} (callback)\n\n\`\`\`torquescript\n${sigOf(b.returns, b.name, b.args)}\n\`\`\`\n\nThe engine calls it; define \`function ${c.name}::${b.name}(%this, ...)\` in script.\n\n` + mdDoc(b.d, c.name + '::' + b.name);
  }
  return t;
}
function mdFunction(f) {
  return `### ${f.full}\n\n*function${f.namespace ? ' in namespace ' + f.namespace : ''}; ${argRange(f)} arguments*\n\n\`\`\`torquescript\n${sigOf(f.returns, f.full, f.args)}\n\`\`\`\n\n` + mdDoc(f.d, f.full);
}
function mdEnum(e) {
  return `### ${e.name}\n\n*${e.bitfield ? 'bitfield (values combine)' : 'enum'}*\n\n` + mdDoc(e.d, e.name) +
    '| Name | Value | Description |\n| --- | --- | --- |\n' + e.values.map(v => `| \`${v.name}\` | ${str(v.value)} | ${mdInline(v.d.brief).replace(/\|/g, '\\|')} |`).join('\n') + '\n\n';
}
function mdVariable(v) {
  return `### ${v.name}\n\n*global variable${v.type ? ', ' + v.type : ''}*\n\n` + mdDoc(v.d, v.name);
}
{
  const GEN = '<!-- generated by Tools/docgen/build-docs.js from the engine\'s script API export; do not edit -->\n';
  for (const cat of CAT_LIST) {
    write(`claude/${cat.slug}.md`, GEN + `# ${cat.name}\n\nTorque3D TorqueScript API: ${[[cat.classes, 'class', 'classes'], [cat.functions, 'function'], [cat.enums, 'enum'], [cat.variables, 'variable']]
      .filter(x => x[0].length).map(x => plural(x[0].length, x[1], x[2])).join(', ')}.\n\n` +
      cat.classes.map(mdClass).join('') + cat.functions.map(mdFunction).join('') + cat.enums.map(mdEnum).join('') + cat.variables.map(mdVariable).join(''));
  }
  if (SHIPPED) write('claude/SHIPPED.md', GEN + `# Shipped shaders and effects\n\nThe ShaderData, PostEffect, CustomMaterial and Material objects the template's scripts declare. ` +
    'Script paths are relative to the game folder (`Templates/BaseGame/game`). Each object is under `### Name (Class)`.\n\n' +
    SHIP_ORDER.flatMap(c => shipByClass.get(c)).map(o => `### ${o.label} (${o.cls})\n\n${o.file}:${o.line}${o.parent ? `, copies ${o.parent}` : ''}${o.owner ? `, child of ${o.owner.label}` : ''}\n\n` +
      [...o.shaders.map(x => `- ${x.field}: ${x.path || x.raw}${x.status === 'missing' ? ' (MISSING)' : x.status === 'case' ? ` (file is ${x.actual})` : ''}`),
       ...[...o.fields].filter(([k]) => !/ShaderFile$/i.test(k)).map(([k, v]) => `- ${k} = ${v.value != null ? v.value : v.raw}`)].join('\n') + '\n\n').join(''));
  write('claude/INDEX.md', GEN + `# Torque3D TorqueScript API reference\n\n` +
    `Every class, function, enum and global variable has a heading \`### Name\` in its category file, so \`grep -n "^### Name$" claude/*.md\` finds it. ` +
    'Methods and callbacks are under `#### Class::name`. A class lists only its own members; follow its "inherits" line for the rest. ' +
    'TorqueScript names are case-insensitive.\n\n' +
    `## Categories (${N.classes} classes, ${N.functions} functions, ${N.enums} enums, ${N.variables} variables)\n\n` +
    CAT_LIST.map(c => `- [${c.name}](${c.slug}.md) (${catCount(c)})`).join('\n') + '\n' +
    (SHIPPED ? `\nShipped ShaderData, PostEffect, CustomMaterial and Material objects, with their shader files: [SHIPPED.md](SHIPPED.md).\n` : ''));
}

// ------------------------------------------------------------------------------------------------
// link check: every href must name a page that was written, and an #id that page has
// ------------------------------------------------------------------------------------------------
const broken = [];
for (const [from, pg] of PAGES) {
  const dir = path.posix.dirname(from);
  for (const href of new Set(pg.links)) {
    if (/^(https?:|mailto:|data:|javascript:)/.test(href)) continue;
    const [u, hash] = href.split('#');
    const target = u ? path.posix.normalize(path.posix.join(dir, u)) : from;
    const t = PAGES.get(target);
    if (!t) broken.push(`${from} -> ${href} (no such page)`);
    else if (hash && target.endsWith('.html') && !t.ids.has(decodeURIComponent(hash))) broken.push(`${from} -> ${href} (no such #id)`);
  }
}
if (broken.length) { console.warn(`Broken links (${broken.length}):\n  ` + broken.slice(0, 40).join('\n  ') + (broken.length > 40 ? '\n  ...' : '')); process.exitCode = 1; }

// ------------------------------------------------------------------------------------------------
// summary
// ------------------------------------------------------------------------------------------------
const k = CHECKS.counts;
if (DESCS.unmatched.length || DESCS.duplicates.length || DESCS.errors.length) {
  console.warn(`descriptions: ${DESCS.unmatched.length} keys match no item, ${DESCS.duplicates.length} duplicates, ${DESCS.errors.length} unreadable files:\n  ` +
    DESCS.unmatched.map(u => `${u.file}: ${u.key} (${u.why})`).concat(DESCS.duplicates.map(u => `${u.file}: ${u.key} (duplicate of ${u.first})`), DESCS.errors.map(e => `${e.file}: ${e.error}`)).join('\n  '));
}
if (skipped) console.warn(`Skipped ${skipped} entries with no name (or a duplicate class name)`);
console.log(`docgen: ${N.classes} classes (${N.fields} fields, ${N.methods} methods, ${N.callbacks} callbacks), ${N.functions} functions, ${N.enums} enums, ${N.variables} variables, ${CAT_LIST.length} categories`);
console.log(`coverage: ${COVER.prose} of ${COVER.total} items have prose (${COVER.described} described, ${COVER.engine} from the engine doc), ${COVER.thin} thin -> internal/thin.json; descriptions: ${DESCS.applied} applied from ${DESCS.files.length} files`);
if (SHIPPED) console.log(`shipped: ${SHIPPED.objects.length} objects (${SHIP_ORDER.map(c => shipByClass.get(c).length + ' ' + c).join(', ')}) in ${SHIPPED.ms} ms; shader files: ${SHIPPED.problems.filter(x => x.status === 'missing').length} missing, ${SHIPPED.problems.filter(x => x.status === 'case').length} differ only in case${SOURCE ? '; links to ' + SOURCE.url + ' @ ' + SOURCE.ref.slice(0, 10) : '; no source links'}`);
if (SCRIPTS) console.log(`scripts: ${SCRIPTS.files} files, ${SCRIPTS.lines} lines, ${SCRIPTS.globalDefs.size + SCRIPTS.nsDefs.size} script functions indexed in ${SCRIPTS.ms} ms`);
console.log(`checks: ${k.examples} examples, ${k.parseErrors} don't parse, ${k.unknownCalls} unknown calls, ${k.argCount} wrong argument counts (${k.callsChecked}/${k.callsSeen} calls checked) -> checks.json, internal/checks.html`);
console.log(`wrote ${nPages} pages to ${OUT} in ${Date.now() - T0} ms; links: ${broken.length ? broken.length + ' broken' : 'all resolve'}`);
