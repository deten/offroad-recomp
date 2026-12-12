// Offroad Recomp project page: optional. Without it the page shows every section in one column.
// With it: a menu that shows one section at a time (arrow keys, Enter, Esc, or a controller's d-pad and A / B),
// and a screenshot viewer.
(function () {
  "use strict";
  document.documentElement.classList.add("js");

  function start() {
    var links = Array.prototype.slice.call(document.querySelectorAll("#menu a"));
    var secs = links.map(function (a) { return document.getElementById(a.hash.slice(1)); });
    var detail = document.getElementById("detail");
    var panel = document.getElementById("panel");
    var cur = 0;

    function show(i, focusPanel, push) {
      cur = (i + links.length) % links.length;
      secs.forEach(function (s, n) { s.classList.toggle("on", n === cur); });
      links.forEach(function (a, n) { a.setAttribute("aria-current", n === cur ? "true" : "false"); });
      detail.textContent = links[cur].getAttribute("data-detail") || "";
      if (push && location.hash !== links[cur].hash) history.replaceState(null, "", links[cur].hash);
      if (focusPanel) panel.focus({ preventScroll: true });
    }

    function fromHash() {
      var id = location.hash.slice(1);
      var target = id && document.getElementById(id);
      if (!target) return 0;
      var sec = target.closest(".sec");
      var n = secs.indexOf(sec);
      return n < 0 ? 0 : n;
    }

    links.forEach(function (a, n) {
      a.addEventListener("click", function (e) {
        e.preventDefault();
        show(n, window.innerWidth <= 820, true);
      });
      a.addEventListener("focus", function () { detail.textContent = a.getAttribute("data-detail") || ""; });
    });
    document.addEventListener("click", function (e) {
      var a = e.target.closest && e.target.closest('a[href^="#"]');
      if (!a || a.closest("#menu") || a.classList.contains("skip")) return;
      var target = document.getElementById(a.hash.slice(1));
      var sec = target && target.closest(".sec");
      if (sec) { e.preventDefault(); show(secs.indexOf(sec), true, true); }
    });
    window.addEventListener("hashchange", function () { show(fromHash(), false, false); });

    // Screenshot viewer.
    var shots = Array.prototype.slice.call(document.querySelectorAll("a.shot"));
    var viewer = null, vi = 0;
    function openViewer(i) {
      vi = (i + shots.length) % shots.length;
      if (!viewer) {
        viewer = document.createElement("div");
        viewer.className = "viewer";
        viewer.setAttribute("role", "dialog");
        viewer.setAttribute("aria-modal", "true");
        viewer.innerHTML = '<img alt=""><p class="vc"></p><p class="vk">&larr; &rarr; next · Esc close</p><button type="button">Close</button>';
        viewer.querySelector("button").addEventListener("click", closeViewer);
        viewer.addEventListener("click", function (e) { if (e.target === viewer) closeViewer(); });
        document.body.appendChild(viewer);
      }
      var a = shots[vi];
      var img = viewer.querySelector("img");
      img.src = a.getAttribute("href");
      img.alt = a.querySelector("img").alt;
      viewer.querySelector(".vc").textContent = a.getAttribute("data-title") + ": " + a.getAttribute("data-caption");
      viewer.hidden = false;
      viewer.querySelector("button").focus();
    }
    function closeViewer() {
      if (!viewer || viewer.hidden) return;
      viewer.hidden = true;
      shots[vi].focus();
    }
    shots.forEach(function (a, n) {
      a.addEventListener("click", function (e) { e.preventDefault(); openViewer(n); });
    });

    function key(k) {
      var inViewer = viewer && !viewer.hidden;
      if (inViewer) {
        if (k === "left") openViewer(vi - 1);
        else if (k === "right") openViewer(vi + 1);
        else if (k === "back") closeViewer();
        return true;
      }
      var inMenu = document.activeElement && document.activeElement.closest && document.activeElement.closest("#menu");
      if (k === "up" || k === "down") {
        if (!inMenu) return false;
        var i = links.indexOf(document.activeElement) + (k === "up" ? -1 : 1);
        links[(i + links.length) % links.length].focus();
        return true;
      }
      if (k === "back") { links[cur].focus(); return true; }
      if (k === "ok" && inMenu) { show(links.indexOf(document.activeElement), true, true); return true; }
      return false;
    }
    document.addEventListener("keydown", function (e) {
      if (e.altKey || e.ctrlKey || e.metaKey) return;
      var map = { ArrowUp: "up", ArrowDown: "down", ArrowLeft: "left", ArrowRight: "right", Escape: "back" };
      var k = map[e.key];
      if (!k && e.key === "Enter" && document.activeElement && document.activeElement.closest &&
          document.activeElement.closest("#menu")) k = "ok";
      if ((k === "left" || k === "right") && !(viewer && !viewer.hidden)) return;
      if (k && key(k)) e.preventDefault();
    });

    // Controllers: d-pad or left stick to move, A to open, B to go back.
    var held = {};
    function poll() {
      var pads = navigator.getGamepads ? navigator.getGamepads() : [];
      var any = false;
      for (var p = 0; p < pads.length; p++) {
        var g = pads[p];
        if (!g) continue;
        any = true;
        var ax = g.axes[0] || 0, ay = g.axes[1] || 0;
        var b = function (n) { return !!(g.buttons[n] && g.buttons[n].pressed); };
        var state = {
          up: b(12) || ay < -0.6, down: b(13) || ay > 0.6, left: b(14) || ax < -0.6, right: b(15) || ax > 0.6,
          ok: b(0), back: b(1)
        };
        for (var k in state) {
          var id = p + k;
          if (state[k] && !held[id]) {
            if ((k === "up" || k === "down") && !(document.activeElement && document.activeElement.closest &&
                document.activeElement.closest("#menu"))) links[cur].focus();
            else if (k === "ok" && !(viewer && !viewer.hidden) && document.activeElement &&
                     document.activeElement.classList.contains("shot")) document.activeElement.click();
            else key(k);
          }
          held[id] = state[k];
        }
      }
      if (any) requestAnimationFrame(poll);
    }
    window.addEventListener("gamepadconnected", function () { requestAnimationFrame(poll); });

    show(fromHash(), false, false);
  }

  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start);
  else start();
})();
