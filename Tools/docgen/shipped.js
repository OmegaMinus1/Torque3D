// Shipped shaders and effects: the ShaderData, PostEffect, CustomMaterial and Material objects the template's
// scripts declare, read straight from the .tscript files (no engine needed).
//
// parseShipped(root) returns { objects, byName, missing, files, ms }:
//   objects  every declaration: { cls, name, parent, file, line, fields: Map(field -> { raw, value }), children, owner }
//            (value is the evaluated string, or null when the expression isn't a plain string)
//   byName   lower-case name -> object (first declaration wins)
//   problems [{ obj, field, path, actual, status }] shader files that don't exist ('missing') or exist only under
//            another capitalisation ('case': fine on Windows and in Torque, which matches case-insensitively)
//
// A declaration is `singleton|new|datablock Class(Name [: Parent]) { field = expr; ... };`, possibly nested (a
// PostEffect's child effects). Expressions are evaluated when they are string literals joined with @, SPC, TAB or
// NL and global variables that the scripts set to a literal ($Core::CommonShaderPath). Shader paths starting with
// "./" are relative to the declaring script's folder, others to the game folder, as the engine resolves them.

'use strict';
const fs = require('fs');
const path = require('path');

const CLASSES = ['ShaderData', 'PostEffect', 'CustomMaterial', 'Material'];
const CLASS_BY_L = new Map(CLASSES.map(c => [c.toLowerCase(), c]));
const SHADER_FIELDS = ['DXVertexShaderFile', 'DXPixelShaderFile', 'DXComputeShaderFile', 'OGLVertexShaderFile', 'OGLPixelShaderFile', 'OGLComputeShaderFile'];

// Blank out comments, keeping strings, line breaks and offsets.
function stripComments(text) {
  let out = '', i = 0;
  const n = text.length;
  while (i < n) {
    const c = text[i], d = text[i + 1];
    if (c === '"' || c === "'") {
      let j = i + 1;
      while (j < n && text[j] !== c && text[j] !== '\n') j += text[j] === '\\' ? 2 : 1;
      out += text.slice(i, j + 1); i = j + 1;
    } else if (c === '/' && d === '/') {
      while (i < n && text[i] !== '\n') { out += ' '; i++; }
    } else if (c === '/' && d === '*') {
      const j = text.indexOf('*/', i + 2), end = j < 0 ? n : j + 2;
      out += text.slice(i, end).replace(/[^\n]/g, ' '); i = end;
    } else { out += c; i++; }
  }
  return out;
}

// The real spelling of a path, matched case-insensitively one folder at a time (as Torque's file system does on
// Linux), or null.
function resolveCase(root, rel) {
  let dir = root;
  const out = [];
  for (const part of rel.split('/')) {
    if (!part) continue;
    let names;
    try { names = fs.readdirSync(dir); } catch (e) { return null; }
    const hit = names.includes(part) ? part : names.find(n => n.toLowerCase() === part.toLowerCase());
    if (!hit) return null;
    out.push(hit); dir = path.join(dir, hit);
  }
  return out.join('/');
}

// The index just past the brace that closes the one at `open`, skipping strings.
function matchBrace(text, open) {
  let depth = 0;
  for (let i = open; i < text.length; i++) {
    const c = text[i];
    if (c === '"' || c === "'") { let j = i + 1; while (j < text.length && text[j] !== c && text[j] !== '\n') j += text[j] === '\\' ? 2 : 1; i = j; continue; }
    if (c === '{') depth++;
    else if (c === '}' && --depth === 0) return i + 1;
  }
  return -1;
}

function unescape(s) { return s.replace(/\\(.)/g, (m, c) => ({ n: '\n', t: '\t', r: '\r' }[c] ?? c)); }

// Evaluate a TorqueScript string expression, or null if it has anything but literals, known globals and @/SPC/TAB/NL.
function evaluate(expr, globals) {
  // A bare word is a string too (shader = SSAOShader;), except the operators.
  const re = /\s*(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'|(\$[A-Za-z_][\w:]*)|(@|SPC|TAB|NL)(?![\w])|(-?\d+(?:\.\d+)?)|([A-Za-z_][\w:]*))\s*/y;
  let out = '', want = 'value', pos = 0, joiner = '';
  while (pos < expr.length) {
    re.lastIndex = pos;
    const m = re.exec(expr);
    if (!m || m[0] === '') return null;
    pos = re.lastIndex;
    if (m[4]) { if (want !== 'op') return null; joiner = { '@': '', SPC: ' ', TAB: '\t', NL: '\n' }[m[4]]; want = 'value'; continue; }
    if (want !== 'value') return null;
    let v;
    if (m[1] !== undefined) v = unescape(m[1]);
    else if (m[2] !== undefined) v = unescape(m[2]);
    else if (m[3]) { const g = globals.get(m[3].toLowerCase()); if (g === undefined) return null; v = g; }
    else v = m[5] !== undefined ? m[5] : m[6];
    out += joiner + v; joiner = ''; want = 'op';
  }
  return want === 'op' ? out : null;
}

// Fields of one block body (depth 1 only; nested declarations are parsed separately).
function parseFields(body, globals) {
  const fields = new Map();
  let depth = 0, start = 0;
  for (let i = 0; i <= body.length; i++) {
    const c = body[i];
    if (c === '"' || c === "'") { let j = i + 1; while (j < body.length && body[j] !== c && body[j] !== '\n') j += body[j] === '\\' ? 2 : 1; i = j; continue; }
    if (c === '{') depth++;
    else if (c === '}') { depth--; if (depth === 0) start = i + 1; }
    else if ((c === ';' || i === body.length) && depth === 0) {
      const stmt = body.slice(start, i).trim();
      start = i + 1;
      const m = /^([A-Za-z_]\w*)\s*(\[\s*([^\]]*)\])?\s*=\s*([\s\S]+)$/.exec(stmt);
      if (!m) continue;
      const key = m[3] !== undefined ? `${m[1]}[${m[3].trim()}]` : m[1];
      const raw = m[4].trim();
      fields.set(key, { raw, value: evaluate(raw, globals) });
    }
  }
  return fields;
}

function walkScripts(root) {
  const files = [];
  (function walk(d) {
    for (const ent of fs.readdirSync(d, { withFileTypes: true })) {
      const p = path.join(d, ent.name);
      if (ent.isDirectory()) { if (ent.name !== '.git' && ent.name !== 'node_modules') walk(p); }
      else if (/\.(tscript|gui)$/i.test(ent.name)) files.push(p);
    }
  })(root);
  return files.sort();
}

function parseShipped(root) {
  const t = Date.now();
  const res = { objects: [], byName: new Map(), problems: [], files: 0, ms: 0 };
  if (!root || !fs.existsSync(root)) return res;
  const files = walkScripts(root).map(f => ({ f, rel: path.relative(root, f).split(path.sep).join('/'), text: stripComments(fs.readFileSync(f, 'utf8')) }));
  res.files = files.length;

  // Globals set to a literal anywhere: $Core::CommonShaderPath = "core/rendering/shaders";
  const globals = new Map();
  for (const { text } of files)
    for (const m of text.matchAll(/^\s*(\$[A-Za-z_][\w:]*)\s*=\s*"((?:[^"\\]|\\.)*)"\s*;/gm))
      if (!globals.has(m[1].toLowerCase())) globals.set(m[1].toLowerCase(), unescape(m[2]));

  const DECL = /\b(singleton|new|datablock)\s+([A-Za-z_]\w*)\s*\(\s*([A-Za-z_]\w*)?\s*(?::\s*([A-Za-z_]\w*))?\s*\)\s*\{/g;
  for (const file of files) {
    const { text } = file;
    const lineAt = (() => { const starts = [0]; for (let i = 0; i < text.length; i++) if (text[i] === '\n') starts.push(i + 1);
      return off => { let lo = 0, hi = starts.length - 1; while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (starts[mid] <= off) lo = mid; else hi = mid - 1; } return lo + 1; }; })();
    const spans = [];                                   // [start, end, obj] of every declaration, to find owners
    for (const m of text.matchAll(DECL)) {
      const cls = CLASS_BY_L.get(m[2].toLowerCase());
      const open = m.index + m[0].length - 1;
      const close = matchBrace(text, open);
      if (close < 0) continue;
      const decl = { start: m.index, end: close, cls };
      spans.push(decl);
      if (!cls) continue;
      const body = text.slice(open + 1, close - 1);       // parseFields skips nested blocks
      const obj = { cls, keyword: m[1], name: m[3] || '', parent: m[4] || '', file: file.rel, dir: path.posix.dirname(file.rel), line: lineAt(m.index),
                    fields: parseFields(body, globals), children: [], owner: null };
      decl.obj = obj;
      res.objects.push(obj);
    }
    // Owners: the innermost enclosing declaration of a known class.
    for (const s of spans) {
      if (!s.obj) continue;
      let best = null;
      for (const o of spans) if (o !== s && o.obj && o.start < s.start && o.end >= s.end && (!best || o.start > best.start)) best = o;
      if (best) { s.obj.owner = best.obj; best.obj.children.push(s.obj); }
    }
  }
  for (const o of res.objects) if (o.name && !res.byName.has(o.name.toLowerCase())) res.byName.set(o.name.toLowerCase(), o);

  // Inherit fields from a parent declaration ( Name : Parent ).
  const done = new Set();
  const inherit = o => {
    if (done.has(o)) return; done.add(o);
    const p = o.parent && res.byName.get(o.parent.toLowerCase());
    if (!p || p === o) return;
    inherit(p);
    for (const [k, v] of p.fields) if (!o.fields.has(k)) o.fields.set(k, { ...v, inherited: p.name });
  };
  res.objects.forEach(inherit);

  // Shader files: resolve and check.
  for (const o of res.objects) {
    o.shaders = [];
    for (const f of SHADER_FIELDS) {
      const v = o.fields.get(f);
      if (!v) continue;
      // status: 'ok', 'case' (exists under another capitalisation; actual is the real path), 'missing'
      const entry = { field: f, raw: v.raw, path: null, actual: null, status: 'missing', inherited: v.inherited };
      if (v.value != null && v.value !== '') {
        const p = v.value.startsWith('./') ? path.posix.normalize(path.posix.join(o.dir, v.value.slice(2))) : path.posix.normalize(v.value);
        entry.path = p;
        entry.actual = resolveCase(root, p);
        entry.status = entry.actual === p ? 'ok' : entry.actual ? 'case' : 'missing';
        if (entry.status !== 'ok' && !v.inherited) res.problems.push({ obj: o, field: f, path: p, actual: entry.actual, status: entry.status });
      }
      o.shaders.push(entry);
    }
  }
  res.ms = Date.now() - t;
  return res;
}

module.exports = { parseShipped, evaluate, stripComments, SHADER_FIELDS, CLASSES };
