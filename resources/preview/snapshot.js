// The preview page's outline for the chat's preview_snapshot: roles and accessible names, read from the DOM the way an
// accessibility tree names things, as indented text. Elements the model can act on get a ref ("e12") that
// preview_click / preview_type take instead of a CSS selector. Runs in QODE's isolated world (same DOM, its own
// globals), where the ref table outlives the call; the page's DOM is never changed. QODE calls it as (this)(options).
(function (opts) {
  const st = window.__qodeSnap || (window.__qodeSnap = { refs: new Map(), ids: new WeakMap(), next: 1 });
  const root = opts.selector ? document.querySelector(opts.selector) : document.body;
  if (!root) return JSON.stringify({ error: 'no element matches ' + opts.selector });
  const maxChars = opts.maxChars || 12000;
  const brief = !!opts.interactiveOnly;
  const lines = [];
  const labels = {};
  let size = 0, elements = 0, refs = 0, truncated = false, lastText = null, muted = 0;

  const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'HEAD', 'META', 'LINK', 'BASE', 'TITLE']);
  const INTERACTIVE = new Set(['link', 'button', 'textbox', 'searchbox', 'checkbox', 'radio', 'combobox', 'listbox', 'slider',
    'spinbutton', 'switch', 'tab', 'menuitem', 'menuitemcheckbox', 'menuitemradio', 'option', 'treeitem', 'clickable']);
  // Named from their content; their children are not listed.
  const LEAF = new Set(['link', 'button', 'heading', 'tab', 'menuitem', 'menuitemcheckbox', 'menuitemradio', 'option', 'treeitem',
    'textbox', 'searchbox', 'checkbox', 'radio', 'combobox', 'slider', 'spinbutton', 'switch', 'img', 'clickable', 'separator',
    'progressbar', 'meter', 'iframe']);
  // Shown as "role: text" when they hold only text.
  const TEXTY = new Set(['paragraph', 'listitem', 'cell', 'columnheader', 'rowheader', 'label', 'caption', 'term', 'definition',
    'blockquote', 'code', 'status', 'alert', 'note']);
  const STRUCTURE = new Set(['navigation', 'main', 'banner', 'contentinfo', 'complementary', 'form', 'region', 'search', 'dialog',
    'alertdialog', 'menu', 'menubar', 'tablist', 'tabpanel', 'toolbar', 'tree', 'grid', 'table', 'row', 'list', 'group', 'article']);
  const SEMANTIC = 'a[href],button,input,select,textarea,summary,h1,h2,h3,h4,h5,h6,img,ul,ol,table,nav,form,[role],[contenteditable=""],[contenteditable=true],[tabindex]';

  const clip = (s, n) => { s = (s || '').replace(/\s+/g, ' ').trim(); return s.length > n ? s.slice(0, n - 1) + '…' : s; };
  const quote = (s) => '"' + s.replace(/"/g, '\\"') + '"';

  function emit(line) {
    if (truncated) return false;
    if (size + line.length + 1 > maxChars) { truncated = true; return false; }
    lines.push(line);
    size += line.length + 1;
    return true;
  }

  function hidden(el) {
    if (el.hidden || el.inert || el.getAttribute('aria-hidden') === 'true') return true;
    const cs = getComputedStyle(el);
    return cs.display === 'none' || cs.visibility === 'hidden' || cs.visibility === 'collapse';
  }

  function landmarkInside(el) {
    for (let p = el.parentElement; p; p = p.parentElement)
      if (/^(ARTICLE|ASIDE|MAIN|NAV|SECTION)$/.test(p.tagName)) return true;
    return false;
  }

  function roleOf(el) {
    const explicit = (el.getAttribute('role') || '').trim().split(/\s+/)[0];
    if (explicit && explicit !== 'presentation' && explicit !== 'none' && explicit !== 'generic') return explicit;
    if (explicit) return null;
    const t = el.tagName;
    switch (t) {
      case 'A': return el.hasAttribute('href') ? 'link' : null;
      case 'BUTTON': case 'SUMMARY': return 'button';
      case 'INPUT': {
        const ty = (el.getAttribute('type') || 'text').toLowerCase();
        if (ty === 'hidden') return 'hidden';
        if (ty === 'checkbox') return el.getAttribute('role') === 'switch' ? 'switch' : 'checkbox';
        if (ty === 'radio') return 'radio';
        if (/^(button|submit|reset|image|file)$/.test(ty)) return 'button';
        if (ty === 'range') return 'slider';
        if (ty === 'number') return 'spinbutton';
        if (ty === 'search') return 'searchbox';
        return el.hasAttribute('list') ? 'combobox' : 'textbox';
      }
      case 'TEXTAREA': return 'textbox';
      case 'SELECT': return el.multiple || el.size > 1 ? 'listbox' : 'combobox';
      case 'OPTION': return 'option';
      case 'IMG': return el.getAttribute('alt') === '' ? null : 'img';
      case 'SVG': case 'svg': return el.getAttribute('aria-label') || el.querySelector('title') ? 'img' : 'ignore';
      case 'H1': case 'H2': case 'H3': case 'H4': case 'H5': case 'H6': return 'heading';
      case 'NAV': return 'navigation';
      case 'MAIN': return 'main';
      case 'HEADER': return landmarkInside(el) ? null : 'banner';
      case 'FOOTER': return landmarkInside(el) ? null : 'contentinfo';
      case 'ASIDE': return 'complementary';
      case 'FORM': return 'form';
      case 'SEARCH': return 'search';
      case 'SECTION': return el.hasAttribute('aria-label') || el.hasAttribute('aria-labelledby') ? 'region' : null;
      case 'ARTICLE': return 'article';
      case 'DIALOG': return el.open ? 'dialog' : 'ignore';
      case 'UL': case 'OL': case 'MENU': return 'list';
      case 'LI': return 'listitem';
      case 'DL': return 'list';
      case 'DT': return 'term';
      case 'DD': return 'definition';
      case 'TABLE': return 'table';
      case 'TR': return 'row';
      case 'TD': return 'cell';
      case 'TH': return el.getAttribute('scope') === 'row' ? 'rowheader' : 'columnheader';
      case 'CAPTION': return 'caption';
      case 'P': return 'paragraph';
      case 'BLOCKQUOTE': return 'blockquote';
      case 'PRE': return 'code';
      case 'FIELDSET': case 'DETAILS': case 'OPTGROUP': return 'group';
      case 'LABEL': return 'label';
      case 'HR': return 'separator';
      case 'PROGRESS': return 'progressbar';
      case 'METER': return 'meter';
      case 'IFRAME': return 'iframe';
      case 'VIDEO': return 'video';
      case 'AUDIO': return 'audio';
      case 'CANVAS': return 'canvas';
    }
    if (el.isContentEditable && (el.getAttribute('contenteditable') === '' || el.getAttribute('contenteditable') === 'true')) return 'textbox';
    // A <div> with a click handler cannot be seen from here; the pointer cursor it sets can (not inherited from its parent).
    const cs = getComputedStyle(el);
    if (cs.cursor === 'pointer' && (!el.parentElement || getComputedStyle(el.parentElement).cursor !== 'pointer')) return 'clickable';
    if (el.tabIndex >= 0 && el.hasAttribute('tabindex')) return 'clickable';
    return null;
  }

  function textOf(el) {
    return clip(el.innerText !== undefined && el.offsetParent !== null ? el.innerText : el.textContent, 120);
  }

  function nameOf(el, role) {
    const by = el.getAttribute('aria-labelledby');
    if (by) {
      const s = by.split(/\s+/).map((id) => document.getElementById(id)).filter(Boolean).map((e) => e.textContent).join(' ');
      if (clip(s, 120)) return clip(s, 120);
    }
    const aria = el.getAttribute('aria-label');
    if (aria && aria.trim()) return clip(aria, 120);
    const t = el.tagName;
    if (t === 'INPUT' || t === 'TEXTAREA' || t === 'SELECT') {
      const ty = (el.getAttribute('type') || '').toLowerCase();
      if (/^(button|submit|reset)$/.test(ty)) return clip(el.value || (ty === 'submit' ? 'Submit' : ty === 'reset' ? 'Reset' : ''), 120);
      if (ty === 'image') return clip(el.alt || 'Submit', 120);
      if (el.labels && el.labels.length) {
        // The label's text without the field's own text (a label that wraps its input).
        const s = Array.from(el.labels).map((l) => {
          const c = l.cloneNode(true);
          c.querySelectorAll('input,select,textarea').forEach((x) => x.remove());
          return c.textContent;
        }).join(' ');
        if (clip(s, 120)) return clip(s, 120);
      }
      return clip(el.getAttribute('placeholder') || el.getAttribute('title') || el.getAttribute('name') || '', 120);
    }
    if (t === 'IMG') return clip(el.getAttribute('alt') || el.getAttribute('title') || '', 120);
    if (t === 'svg' || t === 'SVG') { const tt = el.querySelector('title'); return clip(tt ? tt.textContent : '', 120); }
    if (t === 'FIELDSET') { const l = el.querySelector('legend'); return l ? clip(l.textContent, 120) : ''; }
    if (t === 'TABLE') { const c = el.querySelector('caption'); return c ? clip(c.textContent, 120) : ''; }
    if (LEAF.has(role)) {
      let s = textOf(el);
      if (!s) { const img = el.querySelector('img[alt],svg[aria-label],[aria-label]'); if (img) s = clip(img.getAttribute('alt') || img.getAttribute('aria-label'), 120); }
      return s || clip(el.getAttribute('title') || '', 120);
    }
    return clip(el.getAttribute('title') || '', 120);
  }

  function urlOf(el) {
    const href = el.getAttribute('href');
    if (!href) return '';
    try {
      const u = new URL(href, location.href);
      return u.origin === location.origin ? u.pathname + u.search + u.hash : clip(u.href, 80);
    } catch (e) { return clip(href, 80); }
  }

  function attrs(el, role) {
    const a = [];
    if (role === 'heading') a.push('level=' + (el.getAttribute('aria-level') || el.tagName.slice(1)));
    if (role === 'checkbox' || role === 'radio' || role === 'switch' || role === 'menuitemcheckbox' || role === 'menuitemradio') {
      const c = el.tagName === 'INPUT' ? (el.indeterminate ? 'mixed' : el.checked) : el.getAttribute('aria-checked');
      a.push(c === true || c === 'true' ? 'checked' : c === 'mixed' ? 'mixed' : 'unchecked');
    }
    if (role === 'textbox' || role === 'searchbox' || role === 'spinbutton' || role === 'slider' || (role === 'combobox' && el.tagName === 'INPUT')) {
      const v = el.isContentEditable ? el.textContent : el.value;
      if (v) a.push('value=' + quote(el.type === 'password' ? '••••' : clip(v, 60)));
    }
    if (el.tagName === 'SELECT') {
      const sel = Array.from(el.selectedOptions || []).map((o) => clip(o.textContent, 40));
      if (sel.length) a.push('value=' + quote(sel.join(', ')));
      a.push('options=' + quote(Array.from(el.options).slice(0, 8).map((o) => clip(o.textContent, 30)).join(' | ') + (el.options.length > 8 ? ' | …' : '')));
    }
    if (role === 'link') { const u = urlOf(el); if (u) a.push('→ ' + u); }
    if (el.tagName === 'IMG' && el.complete && el.naturalWidth === 0 && el.getAttribute('src')) a.push('not loaded');
    if (el.disabled || el.getAttribute('aria-disabled') === 'true') a.push('disabled');
    if (el.required || el.getAttribute('aria-required') === 'true') a.push('required');
    if (el.getAttribute('aria-invalid') === 'true') a.push('invalid');
    const ex = el.getAttribute('aria-expanded');
    if (ex === 'true') a.push('expanded'); else if (ex === 'false') a.push('collapsed');
    if (el.tagName === 'DETAILS') a.push(el.open ? 'expanded' : 'collapsed');
    if (el.getAttribute('aria-selected') === 'true') a.push('selected');
    const cur = el.getAttribute('aria-current');
    if (cur && cur !== 'false') a.push('current=' + cur);
    if (el.getAttribute('aria-pressed') === 'true') a.push('pressed');
    return a.length ? ' ' + a.join(' ') : '';
  }

  function refFor(el, role, name) {
    let id = st.ids.get(el);
    if (!id) { id = 'e' + st.next++; st.ids.set(el, id); }
    st.refs.set(id, new WeakRef(el));
    labels[id] = role + (name ? ' ' + quote(clip(name, 60)) : '');
    refs++;
    return id;
  }

  function childNodes(el) {
    if (el.shadowRoot) return Array.from(el.shadowRoot.childNodes);
    if (el.tagName === 'SLOT') return el.assignedNodes({ flatten: true });
    if (el.tagName === 'IFRAME') return [];
    return Array.from(el.childNodes);
  }

  function hasSemanticInside(el) {
    if (el.shadowRoot) return true;
    return !!el.querySelector(SEMANTIC);
  }

  function text(node, depth) {
    if (brief || muted) return;
    const t = clip(node.textContent, 200);
    if (!t || !/[\p{L}\p{N}]/u.test(t)) return; // separators ("|", "·") say nothing
    const pad = '  '.repeat(depth);
    if (lastText !== null && lastText.depth === depth && lastText.index === lines.length - 1) {
      // Inline pieces of one sentence (<b>, <a> text around it) become one line.
      const merged = clip(lastText.text + ' ' + t, 200);
      size += merged.length - lastText.text.length;
      lines[lines.length - 1] = pad + '- text: ' + merged;
      lastText.text = merged;
      return;
    }
    if (emit(pad + '- text: ' + t)) lastText = { depth, index: lines.length - 1, text: t };
  }

  function walk(el, depth) {
    for (const node of childNodes(el)) {
      if (truncated || elements > 6000) { truncated = true; return; }
      if (node.nodeType === 3) { text(node, depth); continue; }
      if (node.nodeType !== 1 || SKIP.has(node.tagName)) continue;
      elements++;
      if (hidden(node)) continue;
      const role = roleOf(node);
      if (role === 'ignore' || role === 'hidden') continue;
      // A label names its field (the field's line shows it): list what it wraps, without the label itself.
      if (role === 'label' && node.control) {
        if (node.contains(node.control)) { muted++; walk(node, depth); muted--; }
        continue;
      }
      if (!role || role === 'label' && brief) { walk(node, depth); continue; }
      if (brief && !INTERACTIVE.has(role) && role !== 'heading' && !STRUCTURE.has(role)) { walk(node, depth); continue; }
      if (role === 'clickable' && !textOf(node) && !node.querySelector('img,svg')) { walk(node, depth); continue; }
      const name = nameOf(node, role);
      const pad = '  '.repeat(depth);
      if (TEXTY.has(role) && !hasSemanticInside(node)) {
        const t = clip(node.innerText !== undefined ? node.innerText : node.textContent, 200);
        if (t) emit(pad + '- ' + role + ': ' + t);
        lastText = null;
        continue;
      }
      if (role === 'img' && !name && !brief) { continue; }
      let line = pad + '- ' + role + (name ? ' ' + quote(name) : '') + attrs(node, role);
      if (INTERACTIVE.has(role) && !node.disabled) line += ' [ref=' + refFor(node, role, name) + ']';
      emit(line);
      lastText = null;
      if (LEAF.has(role)) continue;
      walk(node, depth + 1);
      lastText = null;
    }
  }

  walk(root, 0);
  return JSON.stringify({ snapshot: lines.join('\n'), labels, elements, refs, truncated, scroll: Math.round(window.scrollY), height: document.documentElement.scrollHeight });
})
