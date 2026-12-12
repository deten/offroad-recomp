// Offroad Recomp project page: the hero, a 60-second race replay drawn live in glowing text glyphs.
// It's an illustration, not footage: nothing in it comes from the game. A seeded simulation runs once at load,
// so every loop plays the same race. Optional: without script, or with reduced motion, the page is complete
// (reduced motion shows one still frame).
(function () {
  "use strict";
  var canvas = document.getElementById("replay");
  if (!canvas || !canvas.getContext) return;
  document.documentElement.classList.add("js");

  var LOOP = 60, FPS = 60, RACE_START = 3.0, LAPS = 4, SHOP_T = 50.5, COIN_T = 57.4;
  var M = 1000;                       // track samples per lap
  var FONT = 'ui-monospace, "Cascadia Mono", Consolas, "DejaVu Sans Mono", monospace';
  var BIG = '900 {px}px "Arial Black", "Segoe UI Black", Impact, sans-serif';
  // Course centreline in a 1000 x 360 design space (closed loop).
  var P = [[90, 300], [62, 190], [100, 78], [225, 46], [330, 104], [400, 188], [482, 198], [548, 120], [650, 58],
           [795, 58], [912, 104], [938, 206], [868, 292], [726, 304], [606, 252], [486, 302], [306, 318], [160, 322]];
  var TRUCKS = [
    { name: "RED", tag: "1P", col: "#ff4a5e", glow: "#ff1d3c", nitro: 3 },
    { name: "BLUE", tag: "2P", col: "#5cb6ff", glow: "#2d8cff", nitro: 3 },
    { name: "YELLOW", tag: "3P", col: "#ffe14d", glow: "#ffb000", nitro: 3 },
    { name: "CPU", tag: "CPU", col: "#c9d2e6", glow: "#8aa0c8", nitro: 0, cpu: true }
  ];
  var SPRITE = ["o-  -o", "[##=]>", "o-  -o"];
  var UPGRADES = ["NITRO", "TIRES", "SHOCKS", "ACCELERATION", "TOP SPEED"];

  function rng(seed) {
    return function () {
      seed = (seed + 0x6D2B79F5) | 0;
      var t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  function frac(s) { return s - Math.floor(s); }
  function clamp(v, a, b) { return v < a ? a : v > b ? b : v; }
  function inWin(s, w) { var f = frac(s); return f >= w[0] && f < w[1]; }

  // ---- Track: closed Catmull-Rom spline, resampled to M points evenly spaced along its length. ----
  var TX = new Float32Array(M), TY = new Float32Array(M), TK = new Float32Array(M);
  (function () {
    var dense = [], n = P.length;
    for (var i = 0; i < n; i++) {
      var p0 = P[(i - 1 + n) % n], p1 = P[i], p2 = P[(i + 1) % n], p3 = P[(i + 2) % n];
      for (var k = 0; k < 60; k++) {
        var t = k / 60, t2 = t * t, t3 = t2 * t;
        dense.push([
          0.5 * (2 * p1[0] + (-p0[0] + p2[0]) * t + (2 * p0[0] - 5 * p1[0] + 4 * p2[0] - p3[0]) * t2 + (-p0[0] + 3 * p1[0] - 3 * p2[0] + p3[0]) * t3),
          0.5 * (2 * p1[1] + (-p0[1] + p2[1]) * t + (2 * p0[1] - 5 * p1[1] + 4 * p2[1] - p3[1]) * t2 + (-p0[1] + 3 * p1[1] - 3 * p2[1] + p3[1]) * t3)
        ]);
      }
    }
    var cum = [0], L = 0;
    for (i = 1; i <= dense.length; i++) {
      var a = dense[i - 1], b = dense[i % dense.length];
      L += Math.hypot(b[0] - a[0], b[1] - a[1]);
      cum.push(L);
    }
    var j = 0, X = [], Y = [];
    for (i = 0; i < M; i++) {
      var want = (i / M) * L;
      while (cum[j + 1] < want) j++;
      var u = (want - cum[j]) / (cum[j + 1] - cum[j]);
      var A = dense[j], B = dense[(j + 1) % dense.length];
      X.push(A[0] + (B[0] - A[0]) * u);
      Y.push(A[1] + (B[1] - A[1]) * u);
    }
    // Curvature, smoothed; the start line goes on the straightest stretch.
    var raw = [];
    for (i = 0; i < M; i++) {
      var i0 = (i - 6 + M) % M, i1 = (i + 6) % M;
      var a0 = Math.atan2(Y[i] - Y[i0], X[i] - X[i0]), a1 = Math.atan2(Y[i1] - Y[i], X[i1] - X[i]);
      var d = Math.abs(a1 - a0);
      raw.push(d > Math.PI ? 2 * Math.PI - d : d);
    }
    var sm = [];
    for (i = 0; i < M; i++) {
      var s = 0;
      for (k = -20; k <= 20; k++) s += raw[(i + k + M) % M];
      sm.push(s / 41);
    }
    var best = 0;
    for (i = 0; i < M; i++) if (sm[i] < sm[best]) best = i;
    for (i = 0; i < M; i++) {
      var src = (i + best) % M;
      TX[i] = X[src]; TY[i] = Y[src]; TK[i] = sm[src];
    }
  })();

  // Jumps on the two straightest stretches away from the start line, the water splash on the next one.
  var JUMPS = [], WATER;
  (function () {
    var order = [];
    for (var i = 0; i < M; i++) order.push(i);
    order.sort(function (a, b) { return TK[a] - TK[b]; });
    var picks = [];
    for (var n = 0; n < order.length && picks.length < 3; n++) {
      var s = order[n] / M;
      if (s < 0.12 || s > 0.9) continue;
      var ok = true;
      for (var p = 0; p < picks.length; p++) if (Math.abs(picks[p] - s) < 0.16) ok = false;
      if (ok) picks.push(s);
    }
    JUMPS = [[picks[0] - 0.016, picks[0] + 0.016], [picks[1] - 0.016, picks[1] + 0.016]];
    WATER = [picks[2] - 0.028, picks[2] + 0.028];
  })();
  function jumpHeight(s) {
    var f = frac(s);
    for (var i = 0; i < JUMPS.length; i++) {
      var w = JUMPS[i];
      if (f >= w[0] && f < w[1] + 0.03) return Math.sin(Math.PI * (f - w[0]) / (w[1] + 0.03 - w[0]));
    }
    return 0;
  }

  // ---- Simulation: run the whole loop once, record every truck's position per frame and the events. ----
  var STEPS = LOOP * FPS;
  var SIM = TRUCKS.map(function () { return { s: new Float32Array(STEPS + 1), lane: new Float32Array(STEPS + 1), boost: new Uint8Array(STEPS + 1) }; });
  var EVENTS = [], PICKUPS = [], FINISH = [], WINNER = 0, CASH = [0, 0, 0, 0];
  (function () {
    var r = rng(19890101);
    var kref = Array.prototype.slice.call(TK).sort(function (a, b) { return a - b; })[Math.floor(M * 0.92)];
    function vf(s) {
      var v = 1 - 0.4 * clamp(TK[Math.floor(frac(s) * M)] / kref, 0, 1);
      if (inWin(s, WATER)) v *= 0.72;
      return v;
    }
    var inv = 0;
    for (var i = 0; i < M; i++) inv += 1 / vf(i / M);
    var base = (inv / M) / 10.9;     // about 10.9 s a lap
    var st = TRUCKS.map(function (t, n) {
      return {
        s: -0.006 - Math.floor(n / 2) * 0.014, lane0: n % 2 ? 0.42 : -0.42, skill: 1 + (r() - 0.5) * 0.05 - (t.cpu ? 0.012 : 0),
        w1: 0.5 + r() * 0.6, p1: r() * 6.28, w2: 1.3 + r() * 0.9, p2: r() * 6.28, lw: 0.25 + r() * 0.3, lp: r() * 6.28,
        nitro: t.nitro, boostUntil: -1, done: false
      };
    });
    var nextPickup = RACE_START + 2.5;
    for (var f = 0; f <= STEPS; f++) {
      var t = f / FPS, dt = 1 / FPS, leader = -1e9;
      for (var n = 0; n < st.length; n++) leader = Math.max(leader, st[n].s);
      if (t >= nextPickup && t < SHOP_T - 6) {
        PICKUPS.push({ t0: t, t1: t + 9, s: leader + 0.2 + r() * 0.12, lane: (r() - 0.5) * 1.1, kind: r() < 0.7 ? "$" : "N", taken: -1 });
        nextPickup += 2.6 + r() * 1.6;
      }
      for (n = 0; n < st.length; n++) {
        var k = st[n], tr = TRUCKS[n], prev = k.s;
        if (t >= RACE_START) {
          var m = k.skill * (1 + 0.035 * Math.sin(t * k.w1 + k.p1) + 0.02 * Math.sin(t * k.w2 + k.p2));
          if (k.done) m = 0.5;
          if (!k.done && k.nitro > 0 && t > k.boostUntil + 2 && t > RACE_START + 3 &&
              TK[Math.floor(frac(k.s) * M)] < kref * 0.25 && r() < 0.006) {
            k.nitro--; k.boostUntil = t + 1.3;
            EVENTS.push({ t: t, kind: "nitro", truck: n });
          }
          if (t < k.boostUntil) m *= 1.42;
          k.s += base * vf(k.s) * m * dt;
        }
        var blend = clamp((t - RACE_START) / 2.5, 0, 1);
        var wander = clamp(0.5 * Math.sin(t * k.lw + k.lp) + 0.18 * Math.sin(t * 1.7 + k.lp * 2), -0.68, 0.68);
        var lane = k.lane0 * (1 - blend) + wander * blend;
        if (!k.done && k.s >= LAPS) {
          k.done = true; FINISH.push(n);
          EVENTS.push({ t: t, kind: "finish", truck: n, place: FINISH.length });
        }
        for (var p = 0; p < PICKUPS.length; p++) {
          var pk = PICKUPS[p];
          if (pk.taken >= 0 || t < pk.t0 || t > pk.t1 || k.done) continue;
          if (prev < pk.s && k.s >= pk.s && Math.abs(lane - pk.lane) < 0.42) {
            pk.taken = t;
            var amt = pk.kind === "$" ? 250 + Math.floor(r() * 16) * 50 : 0;
            if (pk.kind === "N" && !tr.cpu) k.nitro++;
            if (!tr.cpu) CASH[n] += amt;
            EVENTS.push({ t: t, kind: pk.kind === "$" ? "cash" : "nitroPick", truck: n, amount: amt, s: pk.s, lane: pk.lane });
          }
        }
        SIM[n].s[f] = k.s; SIM[n].lane[f] = lane; SIM[n].boost[f] = t < k.boostUntil ? 1 : 0;
      }
    }
    WINNER = FINISH.length ? FINISH[0] : 0;
    var prize = [3000, 2000, 1000, 500];
    FINISH.forEach(function (n, i) { if (!TRUCKS[n].cpu) CASH[n] += prize[i]; });
  })();
  function cashAt(n, t) {
    var c = 0;
    for (var i = 0; i < EVENTS.length && EVENTS[i].t <= t; i++) if (EVENTS[i].truck === n && EVENTS[i].kind === "cash") c += EVENTS[i].amount;
    return c;
  }
  function nitroAt(n, t) {
    var c = TRUCKS[n].nitro;
    for (var i = 0; i < EVENTS.length && EVENTS[i].t <= t; i++) {
      if (EVENTS[i].truck !== n) continue;
      if (EVENTS[i].kind === "nitro") c--;
      if (EVENTS[i].kind === "nitroPick" && !TRUCKS[n].cpu) c++;
    }
    return c;
  }

  // ---- Layout: the glyph grid and the static layer (background, course, kerbs, ramps). ----
  var ctx = canvas.getContext("2d"), layer = document.createElement("canvas"), lctx = layer.getContext("2d");
  var W = 0, H = 0, dpr = 1, cw = 9, ch = 15, cols = 0, rows = 0, sx = 1, sy = 1, hw = 30, fs = 14, waterCells = [];
  var bigCache = {};

  function toScreen(s, lane, out) {
    var f = frac(s) * M, i = Math.floor(f), u = f - i, j = (i + 1) % M;
    var x = (TX[i] + (TX[j] - TX[i]) * u) * sx, y = (TY[i] + (TY[j] - TY[i]) * u) * sy;
    var i0 = (i - 3 + M) % M, i1 = (i + 3) % M;
    var tx = (TX[i1] - TX[i0]) * sx, ty = (TY[i1] - TY[i0]) * sy, tl = Math.hypot(tx, ty) || 1;
    tx /= tl; ty /= tl;
    out.x = x - ty * lane * hw; out.y = y + tx * lane * hw; out.a = Math.atan2(ty, tx);
    return out;
  }

  function glyph(c, g, x, y, col, glow, blur) {
    c.shadowColor = glow || col; c.shadowBlur = blur || 0; c.fillStyle = col;
    c.fillText(g, x, y);
  }
  function cell(c, g, cx, cy, col, glow, blur) { glyph(c, g, cx * cw + cw / 2, cy * ch + ch / 2, col, glow, blur); }

  function layout() {
    var rect = canvas.getBoundingClientRect();
    W = Math.max(280, Math.round(rect.width)); H = Math.max(180, Math.round(rect.height));
    dpr = Math.min(2, window.devicePixelRatio || 1);
    canvas.width = W * dpr; canvas.height = H * dpr;
    layer.width = W * dpr; layer.height = H * dpr;
    cols = Math.max(48, Math.round(W / 9)); cw = W / cols; ch = cw * 1.6; rows = Math.ceil(H / ch);
    fs = Math.round(cw * 1.45);
    sx = W / 1000; sy = H / 360; hw = Math.max(1.7 * ch, 28 * sy);
    bigCache = {};
    [ctx, lctx].forEach(function (c) {
      c.setTransform(dpr, 0, 0, dpr, 0, 0);
      c.font = fs + "px " + FONT; c.textAlign = "center"; c.textBaseline = "middle";
    });
    drawLayer();
  }

  function drawLayer() {
    var r = rng(7), p = { x: 0, y: 0, a: 0 };
    var SX = new Float32Array(M), SY = new Float32Array(M), SA = new Float32Array(M);
    for (var i = 0; i < M; i++) { toScreen(i / M, 0, p); SX[i] = p.x; SY[i] = p.y; SA[i] = p.a; }
    lctx.fillStyle = "#05050b"; lctx.fillRect(0, 0, W, H);
    waterCells = [];
    for (var cy = 0; cy < rows; cy++) {
      for (var cx = 0; cx < cols; cx++) {
        var px = cx * cw + cw / 2, py = cy * ch + ch / 2, best = 1e18, bi = 0;
        for (i = 0; i < M; i += 2) {
          var dx = SX[i] - px, dy = SY[i] - py, d2 = dx * dx + dy * dy;
          if (d2 < best) { best = d2; bi = i; }
        }
        var d = Math.sqrt(best), s = bi / M, v = r();
        if (d < hw) {
          if (s < 0.007 || s > 0.997) { cell(lctx, (cx + cy) % 2 ? "█" : " ", cx, cy, "#f2fdff", "#7fe9ff", 6); continue; }
          if (inWin(s, WATER)) { waterCells.push([cx, cy, v]); continue; }
          var onJump = false;
          for (var j = 0; j < JUMPS.length; j++) {
            if (s >= JUMPS[j][0] && s < JUMPS[j][1]) {
              onJump = true;
              var lip = s < JUMPS[j][0] + 0.007;
              cell(lctx, lip ? "^" : "=", cx, cy, lip ? "#ffb347" : "#c0722e", "#ff6a00", lip ? 8 : 3);
            }
          }
          if (onJump || v < 0.2) continue;
          var dirt = ".,:'`;"[Math.floor(r() * 6)];
          cell(lctx, dirt, cx, cy, ["#7a4a1e", "#a0612a", "#c98a46"][Math.floor(r() * 3)], "#8a4a10", 4);
        } else if (d < hw + cw * 1.15) {
          var a = SA[bi], c = Math.abs(Math.cos(a)), sn = Math.abs(Math.sin(a));
          var g = c > 0.82 ? "=" : sn > 0.82 ? "|" : (Math.cos(a) * Math.sin(a) > 0 ? "\\" : "/");
          var red = Math.floor(bi / 9) % 2 === 0;
          cell(lctx, g, cx, cy, red ? "#ff4057" : "#f2fdff", red ? "#ff1d3c" : "#7fe9ff", 6);
        } else if (d < hw + cw * 2.6 && v < 0.07) {
          cell(lctx, v < 0.035 ? "#" : "o", cx, cy, v < 0.035 ? "#c9a227" : "#6b6f86", "#6b4219", 3);
        } else if (v < 0.2) {
          var bg = "+*.-=:"[Math.floor(r() * 6)];
          cell(lctx, bg, cx, cy, ["#1d2760", "#26357a", "#34507e"][Math.floor(r() * 3)], "#2d4cff", 3);
        }
      }
    }
    lctx.shadowBlur = 0;
  }

  // Big text as glyph art: drawn once into a scratch canvas, then sampled at the grid's cells.
  function bigText(text, tallRows) {
    var key = text + "|" + tallRows;
    if (bigCache[key]) return bigCache[key];
    var c = document.createElement("canvas"), x = c.getContext("2d"), px = Math.round(tallRows * ch);
    var font = BIG.replace("{px}", px);
    x.font = font;
    var w = Math.ceil(x.measureText(text).width) + 4;
    c.width = w; c.height = px + 4;
    x.font = font; x.textBaseline = "middle"; x.fillStyle = "#fff";
    x.fillText(text, 2, c.height / 2);
    var data = x.getImageData(0, 0, c.width, c.height).data, out = [], nc = Math.round(w / cw), nr = Math.round(c.height / ch);
    function on(ix, iy) {
      if (ix < 0 || iy < 0 || ix >= nc || iy >= nr) return false;
      var X = Math.min(c.width - 1, Math.round(ix * cw + cw / 2)), Y = Math.min(c.height - 1, Math.round(iy * ch + ch / 2));
      return data[(Y * c.width + X) * 4 + 3] > 110;
    }
    for (var iy = 0; iy < nr; iy++) for (var ix = 0; ix < nc; ix++) {
      if (!on(ix, iy)) continue;
      var edge = !on(ix - 1, iy) || !on(ix + 1, iy) || !on(ix, iy - 1) || !on(ix, iy + 1);
      out.push([ix, iy, edge]);
    }
    return (bigCache[key] = { cells: out, w: nc, h: nr });
  }
  function drawBig(text, tallRows, col, glow, alpha, cyOffset) {
    var b = bigText(text, tallRows), ox = Math.round((cols - b.w) / 2), oy = Math.round((rows - b.h) / 2) + (cyOffset || 0);
    ctx.globalAlpha = alpha * 0.88; ctx.shadowBlur = 0; ctx.fillStyle = "#05050b";
    ctx.fillRect((ox - 2) * cw, (oy - 1) * ch, (b.w + 4) * cw, (b.h + 2) * ch);
    ctx.globalAlpha = alpha;
    for (var i = 0; i < b.cells.length; i++) {
      var q = b.cells[i];
      cell(ctx, q[2] ? "#" : "@", ox + q[0], oy + q[1], q[2] ? col : "#ffffff", glow, 10);
    }
    ctx.globalAlpha = 1;
  }
  function text(str, cx, cy, col, glow, blur) {
    for (var i = 0; i < str.length; i++) if (str[i] !== " ") cell(ctx, str[i], cx + i, cy, col, glow, blur || 4);
  }

  // ---- Particles: dust, nitro flames, splashes, sparks and floating text. ----
  var parts = [], prng = rng(42), lastT = -1;
  function emit(x, y, vx, vy, life, g, col, glow) { parts.push({ x: x, y: y, vx: vx, vy: vy, life: life, max: life, g: g, col: col, glow: glow }); }
  function floatText(x, y, str, col, glow) { parts.push({ x: x, y: y, vx: 0, vy: -ch * 1.4, life: 1.3, max: 1.3, str: str, col: col, glow: glow }); }

  var tmp = { x: 0, y: 0, a: 0 }, tmp2 = { x: 0, y: 0, a: 0 };
  function state(n, t) {
    var f = clamp(t * FPS, 0, STEPS - 1), i = Math.floor(f), u = f - i, S = SIM[n];
    return { s: S.s[i] + (S.s[i + 1] - S.s[i]) * u, lane: S.lane[i] + (S.lane[i + 1] - S.lane[i]) * u, boost: S.boost[i], v: (S.s[i + 1] - S.s[i]) * FPS };
  }

  function frame(t, dt) {
    if (lastT < 0 || t < lastT - 1) { parts = []; lastT = Math.max(0, t - dt); }
    // Events since the last frame.
    for (var e = 0; e < EVENTS.length; e++) {
      var ev = EVENTS[e];
      if (ev.t <= lastT || ev.t > t) continue;
      var stE = state(ev.truck, ev.t), tr = TRUCKS[ev.truck];
      toScreen(stE.s, stE.lane, tmp);
      if (ev.kind === "cash") floatText(tmp.x, tmp.y - ch, "+$" + ev.amount, "#ffe14d", "#ffb000");
      if (ev.kind === "nitroPick") floatText(tmp.x, tmp.y - ch, "+NITRO", "#8ff0ff", "#33d6ff");
      if (ev.kind === "nitro") floatText(tmp.x, tmp.y - ch, "NITRO!", tr.col, tr.glow);
    }
    lastT = t;

    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.shadowBlur = 0; ctx.globalAlpha = 1;
    ctx.drawImage(layer, 0, 0, W, H);
    ctx.font = fs + "px " + FONT;

    // Water shimmers.
    for (var w = 0; w < waterCells.length; w++) {
      var wc = waterCells[w], ph = Math.sin(t * 3 + wc[0] * 0.7 + wc[1] * 1.3 + wc[2] * 6);
      if (ph < -0.3) continue;
      cell(ctx, ph > 0.6 ? "≈" : "~", wc[0], wc[1], ph > 0.6 ? "#bfeaff" : "#3d8bff", "#2d8cff", 8);
    }

    // Pickups.
    for (var p = 0; p < PICKUPS.length; p++) {
      var pk = PICKUPS[p];
      if (t < pk.t0 || t > pk.t1 || (pk.taken >= 0 && t >= pk.taken)) continue;
      toScreen(pk.s, pk.lane, tmp);
      var bob = 0.65 + 0.35 * Math.sin(t * 6 + p);
      ctx.globalAlpha = clamp((t - pk.t0) * 3, 0, 1) * bob;
      cell(ctx, pk.kind, Math.floor(tmp.x / cw), Math.floor(tmp.y / ch), pk.kind === "$" ? "#ffe14d" : "#8ff0ff", pk.kind === "$" ? "#ffb000" : "#33d6ff", 12);
      ctx.globalAlpha = 1;
    }

    // Trucks: work out where each is, emit particles, then draw low ones first.
    var drawn = [];
    for (var n = 0; n < TRUCKS.length; n++) {
      var st = state(n, t), h = jumpHeight(st.s) * (t > RACE_START ? 1 : 0);
      toScreen(st.s, st.lane, tmp2);
      var x = tmp2.x, y = tmp2.y, a = tmp2.a, k = TK[Math.floor(frac(st.s) * M)];
      var slide = clamp(k * 9, 0, 0.35) * (st.v > 0.01 ? 1 : 0);
      var bx = x - Math.cos(a) * cw * 2.6, by = y - Math.sin(a) * cw * 2.6;
      if (st.v > 0.01 && h < 0.1) {
        var wet = inWin(st.s, WATER);
        if (prng() < dt * (wet ? 40 : 26)) {
          emit(bx + (prng() - 0.5) * cw * 2, by + (prng() - 0.5) * ch, -Math.cos(a) * 30 + (prng() - 0.5) * 30, -Math.sin(a) * 30 + (prng() - 0.5) * 30,
               wet ? 0.5 : 0.7, wet ? "~o°"[Math.floor(prng() * 3)] : ".,'`"[Math.floor(prng() * 4)],
               wet ? "#8fd8ff" : "#a8743f", wet ? "#2d8cff" : "#6b4219");
        }
      }
      if (st.boost && prng() < dt * 50) {
        emit(bx, by, -Math.cos(a) * 120 + (prng() - 0.5) * 40, -Math.sin(a) * 120 + (prng() - 0.5) * 40, 0.32,
             "*=>-"[Math.floor(prng() * 4)], ["#ffffff", "#8ff0ff", "#ff4ad8"][Math.floor(prng() * 3)], "#33d6ff");
      }
      var hPrev = jumpHeight(state(n, Math.max(0, t - 0.05)).s);
      if (hPrev > 0.15 && h < 0.08 && st.v > 0.01) {
        for (var q = 0; q < 8; q++) emit(x, y, (prng() - 0.5) * 160, (prng() - 0.5) * 120, 0.45, "*", "#ffd23f", "#ff9a00");
      }
      drawn.push({ n: n, x: x, y: y, a: a + slide * (st.lane >= 0 ? -1 : 1) * 0.6, h: h, boost: st.boost });
    }
    // Particles.
    for (var i = parts.length - 1; i >= 0; i--) {
      var pt = parts[i];
      pt.life -= dt;
      if (pt.life <= 0) { parts.splice(i, 1); continue; }
      pt.x += pt.vx * dt; pt.y += pt.vy * dt; pt.vx *= 0.96; pt.vy *= 0.96;
      ctx.globalAlpha = clamp(pt.life / pt.max * 1.4, 0, 1);
      if (pt.str) text(pt.str, Math.floor(pt.x / cw) - (pt.str.length >> 1), Math.floor(pt.y / ch), pt.col, pt.glow, 8);
      else cell(ctx, pt.g, Math.floor(pt.x / cw), Math.floor(pt.y / ch), pt.col, pt.glow, 6);
    }
    ctx.globalAlpha = 1;
    drawn.sort(function (A, B) { return A.h - B.h; });
    for (var d = 0; d < drawn.length; d++) drawTruck(drawn[d]);

    hud(t);
    overlays(t);
  }

  function drawTruck(o) {
    var tr = TRUCKS[o.n], sc = 1 + 0.55 * o.h, gw = cw * 0.92, gh = ch * 0.56;
    ctx.font = "bold " + Math.round(fs * 0.95) + "px " + FONT;
    for (var pass = 0; pass < 2; pass++) {
      ctx.save();
      if (pass === 0) {
        if (o.h < 0.05) { ctx.restore(); continue; }
        ctx.translate(o.x + o.h * cw * 1.2, o.y + o.h * ch * 0.9);
        ctx.globalAlpha = 0.45;
      } else {
        ctx.translate(o.x, o.y - o.h * ch * 1.1);
      }
      ctx.rotate(o.a); ctx.scale(sc, sc);
      for (var r = 0; r < SPRITE.length; r++) {
        for (var c = 0; c < SPRITE[r].length; c++) {
          var g = SPRITE[r][c];
          if (g === " ") continue;
          var px = (c - (SPRITE[r].length - 1) / 2) * gw, py = (r - 1) * gh * 1.25;
          if (pass === 0) glyph(ctx, g, px, py, "#000", "#000", 0);
          else {
            var wheel = r !== 1, cab = g === ">";
            glyph(ctx, g, px, py, wheel ? "#9aa0b8" : cab ? "#ffffff" : tr.col, wheel ? "#000" : tr.glow, wheel ? 0 : (o.boost ? 16 : 9));
          }
        }
      }
      ctx.restore();
    }
    ctx.font = Math.round(fs * 0.72) + "px " + FONT;
    glyph(ctx, tr.tag, o.x, o.y - o.h * ch * 1.1 - ch * 1.25, tr.col, tr.glow, 6);
    ctx.font = fs + "px " + FONT;
  }

  function band(row) {
    ctx.shadowBlur = 0; ctx.fillStyle = "rgba(5,5,11,0.82)";
    ctx.fillRect(0, row * ch, W, ch);
  }
  function money(v) { return "$" + v.toString().replace(/\B(?=(\d{3})+(?!\d))/g, ","); }

  function hud(t) {
    var order = TRUCKS.map(function (_, n) { return { n: n, s: state(n, t).s }; });
    order.sort(function (a, b) {
      var fa = FINISH.indexOf(a.n), fb = FINISH.indexOf(b.n);
      var ta = fa >= 0 && EVENTS.some(function (e) { return e.kind === "finish" && e.truck === a.n && e.t <= t; });
      var tb = fb >= 0 && EVENTS.some(function (e) { return e.kind === "finish" && e.truck === b.n && e.t <= t; });
      if (ta && tb) return fa - fb;
      if (ta !== tb) return ta ? -1 : 1;
      return b.s - a.s;
    });
    var lap = clamp(Math.floor(order[0].s) + 1, 1, LAPS);
    band(0);
    var x = 1;
    text("LAP " + lap + "/" + LAPS, x, 0, "#ffe14d", "#ffb000", 6); x += 10;
    for (var i = 0; i < order.length; i++) {
      var tr = TRUCKS[order[i].n], s = (i + 1) + " " + tr.name;
      if (x + s.length > cols - 12) break;
      text(s, x, 0, tr.col, tr.glow, 5); x += s.length + 2;
    }
    var rt = Math.max(0, Math.min(t, SHOP_T) - RACE_START), clock = Math.floor(rt / 60) + ":" + ("0" + (rt % 60).toFixed(1)).slice(-4);
    text("TIME " + clock, cols - 12, 0, "#a7acd3", "#2d4cff", 3);
    band(rows - 1);
    x = 1;
    for (var n = 0; n < TRUCKS.length; n++) {
      var T = TRUCKS[n];
      if (T.cpu) continue;
      var s2 = "[" + T.tag + " " + money(cashAt(n, t)) + " N" + Math.max(0, nitroAt(n, t)) + "]";
      if (x + s2.length > cols - 1) break;
      text(s2, x, rows - 1, T.col, T.glow, 4); x += s2.length + 2;
    }
  }

  function overlays(t) {
    // Start: 3, 2, 1, GO.
    var tall = Math.max(5, Math.min(Math.floor(rows * 0.45), 11));
    if (t >= 0.3 && t < RACE_START + 0.9) {
      var k = t < 1.2 ? "3" : t < 2.1 ? "2" : t < RACE_START ? "1" : "GO!";
      var ph = t < RACE_START ? (t - 0.3) % 0.9 / 0.9 : (t - RACE_START) / 0.9;
      drawBig(k, tall, k === "GO!" ? "#53d86a" : k === "1" ? "#ffe14d" : "#ff4a5e", k === "GO!" ? "#1f9e3a" : "#ff1d3c", clamp(1.3 - ph, 0, 1));
    }
    // Finish.
    var fin = EVENTS.filter(function (e) { return e.kind === "finish"; });
    if (fin.length && t >= fin[0].t && t < SHOP_T) {
      var blink = Math.floor((t - fin[0].t) * 3) % 2 === 0;
      if (t - fin[0].t < 3.2 && blink) drawBig("FINISH", Math.max(4, Math.floor(tall * 0.7)), "#ffe14d", "#ffb000", 1, -2);
      var w = TRUCKS[fin[0].truck];
      if (t - fin[0].t >= 0.3) {
        var msg = w.name + " WINS!";
        band(rows - 4); text(msg, Math.floor((cols - msg.length) / 2), rows - 4, w.col, w.glow, 10);
      }
    }
    // Speed Shop: the winner spends the prize money.
    if (t >= SHOP_T && t < COIN_T + 0.4) shop(t);
    // Insert coin, then a fade back to the start grid.
    if (t >= COIN_T) {
      ctx.shadowBlur = 0; ctx.fillStyle = "rgba(5,5,11," + clamp((t - COIN_T) * 2, 0, 0.9) + ")"; ctx.fillRect(0, 0, W, H);
      if (Math.floor((t - COIN_T) * 2.2) % 2 === 0) drawBig("INSERT COIN", Math.max(4, Math.floor(tall * 0.6)), "#ffe14d", "#ffb000", 1);
      if (t > LOOP - 0.7) { ctx.shadowBlur = 0; ctx.fillStyle = "rgba(5,5,11," + clamp((t - (LOOP - 0.7)) / 0.6, 0, 1) + ")"; ctx.fillRect(0, 0, W, H); }
    }
    if (t < 0.6) { ctx.shadowBlur = 0; ctx.fillStyle = "rgba(5,5,11," + (1 - t / 0.6) + ")"; ctx.fillRect(0, 0, W, H); }
  }

  function shop(t) {
    var u = t - SHOP_T, buyer = WINNER, T = TRUCKS[buyer].cpu ? TRUCKS[FINISH.filter(function (n) { return !TRUCKS[n].cpu; })[0] || 0] : TRUCKS[buyer];
    if (TRUCKS[buyer].cpu) buyer = TRUCKS.indexOf(T);
    ctx.shadowBlur = 0; ctx.fillStyle = "rgba(5,5,11," + clamp(u * 2, 0, 0.86) + ")"; ctx.fillRect(0, 0, W, H);
    if (u < 0.35) return;
    var bw = Math.min(cols - 4, 46), bh = Math.min(rows - 2, UPGRADES.length + 6), x0 = Math.floor((cols - bw) / 2), y0 = Math.floor((rows - bh) / 2);
    for (var x = x0; x < x0 + bw; x++) {
      cell(ctx, x === x0 || x === x0 + bw - 1 ? "+" : "=", x, y0, "#ff4ad8", "#ff1dc8", 6);
      cell(ctx, x === x0 || x === x0 + bw - 1 ? "+" : "=", x, y0 + bh - 1, "#ff4ad8", "#ff1dc8", 6);
    }
    for (var y = y0 + 1; y < y0 + bh - 1; y++) { cell(ctx, "|", x0, y, "#ff4ad8", "#ff1dc8", 6); cell(ctx, "|", x0 + bw - 1, y, "#ff4ad8", "#ff1dc8", 6); }
    var title = "SPEED SHOP";
    text(title, x0 + Math.floor((bw - title.length) / 2), y0 + 1, "#ffe14d", "#ffb000", 10);
    var step = 1.05, cur = clamp(Math.floor((u - 0.5) / step), 0, UPGRADES.length - 1), cash = CASH[buyer];
    var levels = [2, 1, 2, 1, 1], barW = Math.max(6, Math.min(10, bw - 26));
    for (var i = 0; i < UPGRADES.length; i++) {
      var bought = u - 0.5 > (i + 0.6) * step, row = y0 + 3 + i, lv = levels[i] + (bought ? 1 : 0);
      if (bought) cash -= 1000;
      var sel = i === cur;
      text(sel ? ">" : " ", x0 + 2, row, "#ffffff", "#7fe9ff", 8);
      text(UPGRADES[i], x0 + 4, row, sel ? "#ffffff" : "#a7acd3", sel ? "#7fe9ff" : "#2d4cff", sel ? 8 : 3);
      var bar = "";
      for (var b = 0; b < barW; b++) bar += b < lv ? "#" : ".";
      text("[" + bar + "]", x0 + bw - barW - 4, row, bought ? "#53d86a" : "#5cb6ff", bought ? "#1f9e3a" : "#2d8cff", 6);
      if (bought && u - 0.5 < (i + 1.1) * step) text("+1", x0 + bw - 3, row, "#ffe14d", "#ffb000", 10);
    }
    var who = T.name + "  " + money(Math.max(0, cash));
    text(who, x0 + 2, y0 + bh - 2, T.col, T.glow, 6);
  }

  // ---- Clock: real time, paused while off screen or in a background tab. ----
  var reduce = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  var startAt = /[?&]t=(\d+(?:\.\d+)?)/.exec(location.search);
  var visible = true, clockT = startAt ? +startAt[1] % LOOP : 0, last = 0, running = false;
  function loop(now) {
    if (!visible || document.hidden) { running = false; return; }
    var dt = last ? Math.min(0.1, (now - last) / 1000) : 1 / 60;
    last = now;
    clockT = (clockT + dt) % LOOP;
    frame(clockT, dt);
    requestAnimationFrame(loop);
  }
  function play() {
    if (reduce) { lastT = -1; parts = []; frame(startAt ? clockT : 24, 0); return; }
    if (running) return;
    running = true; last = 0;
    requestAnimationFrame(loop);
  }
  function init() {
    layout();
    if ("IntersectionObserver" in window) {
      new IntersectionObserver(function (es) { visible = es[0].isIntersecting; if (visible) play(); }).observe(canvas);
    }
    document.addEventListener("visibilitychange", function () { if (!document.hidden) play(); });
    var rz = 0;
    window.addEventListener("resize", function () {
      clearTimeout(rz);
      rz = setTimeout(function () { layout(); if (reduce) play(); }, 150);
    });
    play();
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", init);
  else init();
})();
