// Torque3D script reference: the search box, its keyboard shortcut (/), and ?embed / ?theme=dark for use inside an editor panel.
// Adapted from the BASV docs script (same author).
(function () {
  'use strict';
  var params = new URLSearchParams(location.search);
  var keep = '';
  if (params.has('embed')) { document.documentElement.classList.add('embed'); keep += (keep ? '&' : '?') + 'embed'; }
  if (params.get('theme')) { document.documentElement.setAttribute('data-theme', params.get('theme')); keep += (keep ? '&' : '?') + 'theme=' + params.get('theme'); }
  // carry those settings along every link inside the docs
  if (keep) document.addEventListener('click', function (e) {
    var a = e.target.closest && e.target.closest('a[href]');
    if (!a || /^(https?:|mailto:|#)/.test(a.getAttribute('href')) || /\?/.test(a.getAttribute('href'))) return;
    a.setAttribute('href', a.getAttribute('href').replace(/(#.*)?$/, keep + '$1'));
  }, true);

  var input = document.querySelector('.search'), box = document.querySelector('.results');
  var data = window.T3D_DOCS_INDEX || [], rel = input ? input.getAttribute('data-rel') || '' : '';
  // lower score = better: exact name, then a prefix, then a substring, then a match in the summary.
  // "Class::member" entries also match on the member part alone.
  function score(item, q) {
    var n = item.n.toLowerCase(), m = n.lastIndexOf('::'), tail = m >= 0 ? n.slice(m + 2) : n;
    if (n === q) return 0;
    if (tail === q) return 0.5;
    if (n.indexOf(q) === 0) return 1 + n.length / 100;
    if (tail.indexOf(q) === 0) return 1.5 + n.length / 100;
    if (n.indexOf(q) > 0) return 3 + n.length / 100;
    if ((item.s || '').toLowerCase().indexOf(q) >= 0) return 6;
    return -1;
  }
  function search(q) {
    q = q.trim().toLowerCase();
    if (!q) return [];
    var out = [];
    for (var i = 0; i < data.length; i++) { var s = score(data[i], q); if (s >= 0) out.push([s, data[i]]); }
    return out.sort(function (a, b) { return a[0] - b[0]; }).slice(0, 40).map(function (x) { return x[1]; });
  }
  function esc(s) { return String(s).replace(/[&<>"]/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]; }); }
  var sel = -1;
  function render() {
    var list = search(input.value);
    sel = list.length ? 0 : -1;
    box.innerHTML = list.map(function (it, i) {
      return '<a href="' + rel + it.u + keep + '"' + (i === 0 ? ' class="sel"' : '') + '><b>' + esc(it.n) + '</b><small>' + esc(it.k) + (it.c ? ' · ' + esc(it.c) : '') + '</small>' +
        (it.s ? '<span>' + esc(it.s) + '</span>' : '') + '</a>';
    }).join('') || (input.value.trim() ? '<a>No matches</a>' : '');
    box.hidden = !box.innerHTML;
  }
  if (input) {
    input.addEventListener('input', render);
    input.addEventListener('keydown', function (e) {
      var items = box.querySelectorAll('a[href]');
      if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
        e.preventDefault();
        if (!items.length) return;
        if (items[sel]) items[sel].classList.remove('sel');
        sel = (sel + (e.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length;
        items[sel].classList.add('sel');
        items[sel].scrollIntoView({ block: 'nearest' });
      } else if (e.key === 'Enter' && items[sel]) { location.href = items[sel].getAttribute('href'); }
      else if (e.key === 'Escape') { box.hidden = true; input.blur(); }
    });
    document.addEventListener('click', function (e) { if (!e.target.closest('.top')) box.hidden = true; });
    document.addEventListener('keydown', function (e) {
      if (e.key === '/' && document.activeElement !== input) { e.preventDefault(); input.focus(); input.select(); }
    });
    var q = params.get('q');                         // ?q=word opens the search with that word
    if (q) { input.value = q; render(); input.focus(); }
  }
})();
