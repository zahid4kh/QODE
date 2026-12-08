// The preview page's requests, for the chat's preview_network and the console strip. Installed by WebPreview in the
// page's own world at document creation, before the app's scripts: it wraps fetch and XMLHttpRequest (method, url,
// status, time, the start of a failed response's body) and watches resources that fail or are slow. Each request is
// reported as one console.debug line starting with a marker, which PreviewPage takes out of the console; DevTools
// hides console.debug unless Verbose is on.
(function () {
  if (window.__qodeNet) return;
  window.__qodeNet = true;
  const debug = console.debug.bind(console);
  const MARK = '⁣qode-net ';
  const SLOW = 1000;
  const page = () => location.pathname + location.search;
  const abs = (u) => { try { return new URL(u, location.href).href; } catch (e) { return String(u); } };
  const report = (o) => { try { debug(MARK + JSON.stringify(o)); } catch (e) { } };
  const reported = new Set(); // failed resources already reported (the error event and the observer both see them)
  window.__qodeNetPending = 0; // fetch / XHR calls not answered yet: a click's check waits for them
  const settle = () => { window.__qodeNetPending = Math.max(0, window.__qodeNetPending - 1); };

  const ofetch = window.fetch;
  if (ofetch) {
    window.fetch = function (input, init) {
      const t0 = performance.now();
      const p = page();
      const isReq = typeof Request !== 'undefined' && input instanceof Request;
      const method = String((init && init.method) || (isReq && input.method) || 'GET').toUpperCase();
      const url = abs(isReq ? input.url : input);
      window.__qodeNetPending++;
      return ofetch.apply(this, arguments).then((res) => {
        settle();
        const o = { k: 'fetch', m: method, u: res.url || url, s: res.status, ms: Math.round(performance.now() - t0), p };
        if (res.status >= 400) {
          res.clone().text().then((b) => { o.b = b.slice(0, 600); report(o); }, () => report(o));
        } else {
          report(o);
        }
        return res;
      }, (err) => {
        settle();
        const aborted = err && err.name === 'AbortError';
        report({ k: 'fetch', m: method, u: url, s: 0, ms: Math.round(performance.now() - t0), p, e: aborted ? 'aborted' : String((err && err.message) || err), a: aborted });
        throw err;
      });
    };
  }

  const X = XMLHttpRequest.prototype;
  const open = X.open, send = X.send;
  X.open = function (method, url) {
    this.__qodeReq = { m: String(method).toUpperCase(), u: abs(url) };
    return open.apply(this, arguments);
  };
  X.send = function () {
    const q = this.__qodeReq;
    if (q) {
      const t0 = performance.now();
      const p = page();
      let aborted = false;
      window.__qodeNetPending++;
      this.addEventListener('abort', () => { aborted = true; });
      this.addEventListener('loadend', () => {
        settle();
        const o = { k: 'xhr', m: q.m, u: q.u, s: this.status, ms: Math.round(performance.now() - t0), p };
        if (this.status === 0) { o.e = aborted ? 'aborted' : 'network error'; o.a = aborted; }
        if (this.status >= 400 && (this.responseType === '' || this.responseType === 'text')) o.b = String(this.responseText || '').slice(0, 600);
        report(o);
      });
    }
    return send.apply(this, arguments);
  };

  // An image, script, stylesheet or media file that did not load (the status, where this Chromium reports it).
  window.addEventListener('error', (e) => {
    const t = e.target;
    if (!t || t === window || !t.tagName) return;
    const url = t.currentSrc || t.src || t.href;
    if (!url || reported.has(url)) return;
    const entries = performance.getEntriesByName(url);
    const last = entries.length ? entries[entries.length - 1] : null;
    reported.add(url);
    report({ k: 'resource', m: 'GET', u: url, s: last && last.responseStatus ? last.responseStatus : 0, ms: last ? Math.round(last.duration) : 0, p: page(),
      t: t.tagName.toLowerCase(), e: 'failed to load' });
  }, true);

  // Slow resources, and failed ones without an error event (fonts, CSS images) where the status is known.
  try {
    new PerformanceObserver((list) => {
      for (const r of list.getEntries()) {
        if (r.initiatorType === 'fetch' || r.initiatorType === 'xmlhttprequest' || reported.has(r.name) || /\/favicon\.ico(\?|$)/.test(r.name)) continue;
        const status = r.responseStatus || 0;
        if (status >= 400) reported.add(r.name);
        if (status >= 400) report({ k: 'resource', m: 'GET', u: r.name, s: status, ms: Math.round(r.duration), p: page(), t: r.initiatorType });
        else if (r.duration >= SLOW && !r.name.includes('webpack-hmr') && !r.name.includes('/@vite/')) report({ k: 'resource', m: 'GET', u: r.name, s: status, ms: Math.round(r.duration), p: page(), t: r.initiatorType, slow: true });
      }
    }).observe({ type: 'resource', buffered: true });
  } catch (e) { }

  // The page itself answered with an error status (Chromium 109+ reports it).
  addEventListener('load', () => {
    const nav = performance.getEntriesByType('navigation')[0];
    if (nav && nav.responseStatus >= 400) report({ k: 'document', m: 'GET', u: location.href, s: nav.responseStatus, ms: Math.round(nav.responseEnd - nav.startTime), p: page() });
  });
})();
