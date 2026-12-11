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
