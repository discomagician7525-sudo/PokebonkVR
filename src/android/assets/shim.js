// Injected into every PokeBonk page by the app. It makes the page believe a standard gamepad is connected
// (the app feeds it the Touch controllers through window.__qpad) and gives it a pixel ratio that matches the
// real screen, so the game draws at the size the headset actually shows.
// Every part is guarded on its own: this runs very early in the page's life (the document may not exist yet),
// and one part failing must never stop the controller part from being installed.
(function () {
  if (window.__qvrPad) return;

  // layout width in CSS pixels, device pixel ratio and theme: the app puts its settings in window.__qvrCfg before this runs,
  // and changes them later through window.__qvrSet
  var cfg = window.__qvrCfg || {};
  var state = {
    cssW: typeof cfg.cssW === 'number' ? cfg.cssW : 1280,
    dpr: typeof cfg.dpr === 'number' ? cfg.dpr : 1.25,
    theme: cfg.theme === 'light' ? 'light' : 'dark'
  };

  // ---- gamepad (first, and it needs nothing from the page) ----
  var real = function () { return []; };
  try { if (navigator.getGamepads) real = navigator.getGamepads.bind(navigator); } catch (e) {}
  var pad = null, polls = 0, qpadCalls = 0;
  try {
    navigator.getGamepads = function () {
      polls++;
      var r = [];
      try { r = real() || []; } catch (e) {}
      if (!pad) return r;
      var out = [pad];
      for (var i = 1; i < 4; i++) out.push(r[i] || null);
      return out;
    };
  } catch (e) {}
  window.__qpad = function (b, a) {
    qpadCalls++;
    // Right grip (the pad's right bumper, button 5) holds the game's "peek map": the map you can walk with open
    // (the game's Tab key, which a pad's Back button holds). In the game's menus the bumper stays a bumper,
    // because the level-up screen uses it for "banish".
    var inMenu = false;
    try { inMenu = document.documentElement.classList.contains('pad-menu'); } catch (e) {}
    if (!inMenu && (b[5] || 0) > 0) {
      b = b.slice();
      b[8] = Math.max(b[8] || 0, b[5]);
      b[5] = 0;
    }
    var buttons = [];
    for (var i = 0; i < 17; i++) {
      var v = b[i] || 0;
      buttons.push({ pressed: v > 0.5, touched: v > 0.05, value: v });
    }
    var first = !pad;
    pad = {
      id: 'Xbox 360 Controller (STANDARD GAMEPAD Vendor: 045e Product: 028e)',
      index: 0,
      connected: true,
      mapping: 'standard',
      timestamp: performance.now(),
      axes: [a[0] || 0, a[1] || 0, a[2] || 0, a[3] || 0],
      buttons: buttons,
      vibrationActuator: null,
      hapticActuators: []
    };
    if (first) {
      var e = new Event('gamepadconnected');
      e.gamepad = pad;
      window.dispatchEvent(e);
    }
  };
  window.__qvrPad = 1;  // only now: the controller part is in place

  // ---- the game's own switch for its on-screen touch controls: off (a gamepad and a pointer are used instead) ----
  try {
    if (location.hostname === 'pokebonk.com') localStorage.setItem('pokebonk.touch', 'off');
  } catch (e) {}

  // ---- layout 1280 CSS px wide, shown on a 1600 px wide texture: 1.25 device pixels per CSS pixel ----
  try {
    Object.defineProperty(window, 'devicePixelRatio', { get: function () { return state.dpr; }, configurable: true });
  } catch (e) {}
  function fixMeta() {
    try {
      var parent = document.head || document.documentElement;
      if (!parent) return;  // too early; the timer below tries again
      var m = document.querySelector('meta[name=viewport]');
      if (!m) {
        m = document.createElement('meta');
        m.name = 'viewport';
        parent.appendChild(m);
      }
      var want = 'width=' + state.cssW;
      if (m.content !== want) m.content = want;
    } catch (e) {}
  }
  fixMeta();
  try { document.addEventListener('DOMContentLoaded', fixMeta); } catch (e) {}
  setInterval(fixMeta, 1500);

  // The right stick scrolls whatever list or panel is under the pointer: the app gives the pointer's place on the screen
  // (u, v from 0 to 1) and how far to move, in CSS pixels. Returns true if something scrolled (or could not go further),
  // false if nothing there scrolls, so the app can send an ordinary mouse wheel instead (the game's own camera/zoom).
  window.__qscroll = function (u, v, dy) {
    try {
      var el = document.elementFromPoint(u * window.innerWidth, v * window.innerHeight);
      while (el && el !== document.body && el !== document.documentElement) {
        var cs = getComputedStyle(el);
        var oy = cs.overflowY;
        if ((oy === 'auto' || oy === 'scroll' || oy === 'overlay') && el.scrollHeight > el.clientHeight + 1) {
          el.scrollTop += dy;
          return true;
        }
        el = el.parentElement;
      }
      var root = document.scrollingElement || document.documentElement;
      if (root && root.scrollHeight > root.clientHeight + 1) {
        root.scrollTop += dy;
        return true;
      }
    } catch (e) {}
    return false;
  };

  // the app changes the layout size, sharpness or theme from its settings panel
  window.__qvrSet = function (o) {
    try {
      if (typeof o.cssW === 'number') state.cssW = o.cssW;
      if (typeof o.dpr === 'number') state.dpr = o.dpr;
      fixMeta();
      if (o.theme === 'dark' || o.theme === 'light') {
        state.theme = o.theme;
        try { localStorage.setItem('pokebonk.theme', o.theme); } catch (e) {}
        var h = document.documentElement;
        if (h) {
          h.dataset.theme = o.theme;
          var cs = document.querySelector('meta[name=color-scheme]');
          if (cs) cs.setAttribute('content', o.theme === 'dark' ? 'dark' : 'only light');
        }
      }
      window.dispatchEvent(new Event('resize'));
    } catch (e) {}
  };

  // ---- this is a headset with a gamepad and a pointer, not a phone: keep the game out of its touch mode ----
  try {
    Object.defineProperty(navigator, 'maxTouchPoints', { get: function () { return 0; }, configurable: true });
  } catch (e) {}
  try {
    var realMatch = window.matchMedia.bind(window);
    window.matchMedia = function (q) {
      var s = String(q);
      var coarse = /(^|[^-])pointer\s*:\s*coarse/.test(s), fine = /any-pointer\s*:\s*fine/.test(s);
      var dark = /prefers-color-scheme\s*:\s*dark/.test(s), light = /prefers-color-scheme\s*:\s*light/.test(s);
      if (!coarse && !fine && !dark && !light) return realMatch(q);
      var noop = function () {};
      // the game follows "prefers-color-scheme" unless its settings say otherwise: report dark, so the default is dark
      return { matches: coarse ? false : light ? state.theme === 'light' : dark ? state.theme === 'dark' : true, media: s, onchange: null, addListener: noop, removeListener: noop,
               addEventListener: noop, removeEventListener: noop, dispatchEvent: function () { return false; } };
    };
  } catch (e) {}

  // ---- measurements for the status line: how fast the page really runs, and what its scrolling does ----
  var frames = 0, worstGap = 0, lastFrame = 0, lastReport = performance.now();
  var wheels = 0, scrolls = 0, wheelOn = '', scrollOn = '', ptr = {};
  function label(t) {
    try { return ((t && (t.tagName || 'doc')) + '.' + (t && typeof t.className === 'string' ? t.className : '')).slice(0, 50); }
    catch (e) { return '?'; }
  }
  try {
    (function loop(now) {
      frames++;
      if (lastFrame && now - lastFrame > worstGap) worstGap = now - lastFrame;
      lastFrame = now;
      requestAnimationFrame(loop);
    })(performance.now());
    addEventListener('wheel', function (e) { wheels++; wheelOn = label(e.target); }, { capture: true, passive: true });
    addEventListener('scroll', function (e) {
      scrolls++;
      var t = e.target;
      scrollOn = label(t) + ' top=' + Math.round((t && t.scrollTop) || window.scrollY || 0);
    }, true);
    addEventListener('pointerdown', function (e) { ptr[e.pointerType] = (ptr[e.pointerType] || 0) + 1; }, true);
  } catch (e) {}

  // ---- is a run being played? The game marks "not playing" (a menu) with the pad-menu class while a pad is in use ----
  try {
    var lastPlay = null;
    setInterval(function () {
      try {
        var c = ' ' + (document.documentElement.className || '') + ' ';
        var pl = c.indexOf(' pad ') < 0 ? -1 : (c.indexOf(' pad-menu ') < 0 ? 1 : 0);  // -1 unknown (no gamepad in use)
        if (pl !== lastPlay) {
          lastPlay = pl;
          console.log('QVRPLAY ' + pl);
        }
      } catch (e) {}
    }, 300);
  } catch (e) {}

  // ---- sound: the game wakes its audio only on a real click or key press, so with no click there is no music. Once the
  // loading screen is gone, look for a spot where a tap does nothing and tell the app (QVRAUDIO tap u v); the app taps there
  // once, which counts as that click. Audio contexts are noted as they are made, and resumed whenever they are suspended. ----
  try {
    var audioCtxs = [];
    ['AudioContext', 'webkitAudioContext'].forEach(function (name) {
      var Real = window[name];
      if (!Real || Real.__qvr) return;
      var Wrapped = function (a, b) {
        var c = new Real(a, b);
        audioCtxs.push(c);
        return c;
      };
      Wrapped.prototype = Real.prototype;
      Wrapped.__qvr = 1;
      try { window[name] = Wrapped; } catch (e) {}
    });
    var emptySpot = function () {
      var W = window.innerWidth, H = window.innerHeight;
      var blocked = 'a,button,input,select,textarea,label,summary,canvas,[role=button],[role=tab],[role=link],[onclick],[tabindex]';
      for (var pass = 0; pass < 2; pass++) {  // first choice: a spot on something that holds nothing clickable at all
        for (var gy = 1; gy < 14; gy++) {
          for (var gx = 1; gx < 23; gx++) {
            var x = W * gx / 23, y = H * gy / 14;
            var el = document.elementFromPoint(x, y);
            if (!el) continue;
            if (el.closest && el.closest(blocked)) continue;
            if (getComputedStyle(el).cursor === 'pointer') continue;
            if (pass === 0 && el.querySelector && el.querySelector(blocked)) continue;
            return [x / W, y / H];
          }
        }
      }
      return null;
    };
    var audioTries = 0, audioTapAt = 0, audioQuiet = false;
    setInterval(function () {
      try {
        var suspended = false, running = false;
        audioCtxs.forEach(function (c) {
          if (c.state === 'suspended') {
            suspended = true;
            try { c.resume().catch(function () {}); } catch (e) {}
          } else if (c.state === 'running') running = true;
        });
        if (running && !suspended) {
          if (!audioQuiet) { audioQuiet = true; console.log('QVRAUDIO running'); }
          return;
        }
        audioQuiet = false;
        var t = (document.body && document.body.innerText) || '';
        var ready = document.readyState === 'complete' && t.length > 80 && !/loading|cargando/i.test(t.slice(0, 300));
        if (!ready) return;
        var now = performance.now();
        if (audioTries === 0 || (audioTries < 4 && suspended && now - audioTapAt > 3000)) {
          var spot = emptySpot();
          if (spot) {
            audioTries++;
            audioTapAt = now;
            console.log('QVRAUDIO tap ' + spot[0].toFixed(4) + ' ' + spot[1].toFixed(4) + ' contexts=' + audioCtxs.length +
                        ' suspended=' + suspended);
          }
        }
      } catch (e) {}
    }, 700);
  } catch (e) {}

  // ---- drop-down lists: the browser's own list opens in a separate window that this headset view never shows, so a
  // tapped <select> looked dead. Draw the list in the page instead (same options, same change events) ----
  try {
    var dd = null, ddFor = null, ddAt = 0;
    var closeDd = function () {
      if (dd && dd.parentNode) dd.parentNode.removeChild(dd);
      dd = null; ddFor = null;
    };
    var openDd = function (sel) {
      closeDd();
      ddAt = Date.now();
      var r = sel.getBoundingClientRect();
      var vw = window.innerWidth, vh = window.innerHeight;
      dd = document.createElement('div');
      dd.setAttribute('data-qvr-dd', '1');
      var below = vh - r.bottom, above = r.top;
      var maxH = Math.max(120, Math.min(vh * 0.55, Math.max(below, above) - 12));
      var st = dd.style;
      st.cssText = 'position:fixed;z-index:2147483647;box-sizing:border-box;overflow-y:auto;overscroll-behavior:contain;' +
        'background:#1b1830;color:#fff;border:2px solid #a89cf0;border-radius:10px;box-shadow:0 8px 30px rgba(0,0,0,.6);' +
        'font:600 ' + Math.max(15, Math.min(22, r.height * 0.7)) + 'px system-ui,sans-serif;padding:4px;';
      st.left = Math.max(4, Math.min(r.left, vw - Math.max(r.width, 160) - 4)) + 'px';
      st.minWidth = Math.max(r.width, 160) + 'px';
      st.maxHeight = maxH + 'px';
      if (below >= Math.min(maxH, 220) || below >= above) st.top = Math.min(r.bottom + 2, vh - 40) + 'px';
      else st.bottom = (vh - r.top + 2) + 'px';
      var opts = sel.options, cur = sel.selectedIndex, curEl = null;
      for (var i = 0; i < opts.length; i++) {
        (function (i) {
          var o = opts[i];
          var row = document.createElement('div');
          row.textContent = o.label || o.text || o.value;
          row.style.cssText = 'padding:10px 14px;border-radius:7px;cursor:pointer;white-space:nowrap;' +
            (o.disabled ? 'opacity:.4;' : '') + (i === cur ? 'background:#3c8a5c;' : '');
          if (i === cur) curEl = row;
          row.addEventListener('mouseenter', function () { if (i !== sel.selectedIndex) row.style.background = '#4a4380'; });
          row.addEventListener('mouseleave', function () { row.style.background = i === sel.selectedIndex ? '#3c8a5c' : ''; });
          var pick = function (e) {
            e.preventDefault(); e.stopPropagation();
            if (o.disabled) return;
            sel.selectedIndex = i;
            try { sel.dispatchEvent(new Event('input', { bubbles: true })); } catch (x) {}
            try { sel.dispatchEvent(new Event('change', { bubbles: true })); } catch (x) {}
            closeDd();
          };
          row.addEventListener('click', pick);
          row.addEventListener('touchend', pick);
          dd.appendChild(row);
        })(i);
      }
      (document.body || document.documentElement).appendChild(dd);
      ddFor = sel;
      if (curEl) { try { dd.scrollTop = Math.max(0, curEl.offsetTop - dd.clientHeight / 2); } catch (x) {} }
    };
    var selOf = function (e) {
      var t = e.target;
      if (!t || !t.closest) return null;
      var s = t.closest('select');
      if (!s || s.multiple || s.disabled || (s.size && s.size > 1)) return null;
      return s;
    };
    var swallow = function (e) { if (selOf(e)) { try { e.preventDefault(); } catch (x) {} } };
    ['mousedown', 'pointerdown', 'touchstart'].forEach(function (n) {
      document.addEventListener(n, function (e) {
        if (dd && !(e.target && e.target.closest && e.target.closest('[data-qvr-dd]'))) { if (!selOf(e)) closeDd(); }
        swallow(e);
      }, { capture: true, passive: false });
    });
    var activate = function (e) {
      var s = selOf(e);
      if (!s) return;
      try { e.preventDefault(); e.stopPropagation(); } catch (x) {}
      if (Date.now() - ddAt < 350) return;   // the touch and its click arrive as one tap
      if (dd && ddFor === s) { closeDd(); return; }
      openDd(s);
    };
    document.addEventListener('touchend', activate, { capture: true, passive: false });
    document.addEventListener('click', activate, { capture: true, passive: false });
    window.addEventListener('keydown', function (e) { if (e.key === 'Escape') closeDd(); }, true);
    window.addEventListener('resize', closeDd);
  } catch (e) {}

  // ---- a short status line every few seconds, picked up by the app (and sent to the PC) ----
  setInterval(function () {
    try {
      var ls = null;
      try { ls = localStorage.getItem('pokebonk.touch'); } catch (e) {}
      var pressed = [];
      if (pad) for (var i = 0; i < pad.buttons.length; i++) if (pad.buttons[i].pressed) pressed.push(i);
      console.log('QVR ' + JSON.stringify({
        ua: navigator.userAgent.slice(0, 140), url: location.href.slice(0, 80), touchSetting: ls,
        htmlClass: document.documentElement ? document.documentElement.className : null,
        focus: document.hasFocus(), visible: document.visibilityState,
        gamePolledPad: polls, appSentPad: qpadCalls, padPressed: pressed, w: window.innerWidth, h: window.innerHeight,
        dpr: state.dpr, cssW: state.cssW, theme: state.theme,
        fps: Math.round(frames * 1000 / Math.max(1, performance.now() - lastReport)), worstFrameMs: Math.round(worstGap),
        wheels: wheels, scrolls: scrolls, wheelOn: wheelOn, scrollOn: scrollOn, pointerDowns: ptr
      }));
      polls = 0;
      qpadCalls = 0;
      frames = 0;
      worstGap = 0;
      wheels = 0;
      scrolls = 0;
      ptr = {};
      lastReport = performance.now();
    } catch (e) {}
  }, 3000);
})();

