// Site analytics: GoatCounter (cookieless, always on) and Google Analytics 4 (only after Accept).
// Settings live in js/analytics-config.js. Nothing here touches Web Serial. The installer and updater only
// call darksideAnalytics.event() with a fixed name from EVENTS below (a finished install or update, or why
// the browser was refused), which never throws. The page passes only the event name (GoatCounter adds its
// usual screen size, as on any page view).
(function (w) {
  "use strict";
  var d = w.document;
  var cfg = w.DARKSIDE_ANALYTICS || {};
  var KEY = "darkside-analytics-consent";
  var GOATCOUNTER_JS = "https://gc.zgo.at/count.v4.js";
  // SHA-384 of count.v4.js, computed locally on 2026-12-18 and matching the value published at
  // https://www.goatcounter.com/help/countjs-versions.
  var GOATCOUNTER_SRI = "sha384-nRw6qfbWyJha9LhsOtSb2YJDyZdKvvCFh0fJYlkquSFjUxp9FVNugbfy8q1jdxI+";
  var EVENTS = ["install_verified", "update_verified", "browser_no_serial", "browser_mobile",
    "browser_mac_chromium", "browser_untested"];
  var gaLoaded = false;
  var banner = null;

  function readChoice() {
    try { return w.localStorage.getItem(KEY); } catch (e) { return null; }
  }
  function saveChoice(v) {
    try { w.localStorage.setItem(KEY, v); } catch (e) { /* private mode: ask again next visit */ }
  }

  function addScript(src, attrs) {
    var s = d.createElement("script");
    s.async = true;
    for (var k in attrs) s.setAttribute(k, attrs[k]);
    s.src = src;
    d.head.appendChild(s);
  }

  function loadGoatCounter() {
    if (!cfg.goatCounterCode) return;
    var endpoint = "https://" + cfg.goatCounterCode + ".goatcounter.com/count";
    w.goatcounter = w.goatcounter || {};
    w.goatcounter.endpoint = endpoint;
    addScript(GOATCOUNTER_JS, { "data-goatcounter": endpoint, integrity: GOATCOUNTER_SRI, crossorigin: "anonymous" });
  }

  // Google Analytics is injected only from here, and only after an Accept.
  function loadGA() {
    if (!cfg.gaMeasurementId) return;
    w["ga-disable-" + cfg.gaMeasurementId] = false;
    if (gaLoaded) return;
    gaLoaded = true;
    w.dataLayer = w.dataLayer || [];
    w.gtag = function () { w.dataLayer.push(arguments); };
    w.gtag("js", new Date());
    w.gtag("config", cfg.gaMeasurementId, {
      allow_google_signals: false,
      allow_ad_personalization_signals: false,
    });
    addScript("https://www.googletagmanager.com/gtag/js?id=" + encodeURIComponent(cfg.gaMeasurementId), {});
  }

  function choose(v) {
    saveChoice(v);
    if (v === "granted") loadGA();
    // gtag cannot be unloaded; this stops it sending anything more on this page.
    else if (gaLoaded) w["ga-disable-" + cfg.gaMeasurementId] = true;
    if (banner) banner.hidden = true;
  }

  function el(tag, cls, text) {
    var e = d.createElement(tag);
    if (cls) e.className = cls;
    if (text) e.textContent = text;
    return e;
  }

  function showBanner() {
    if (!banner) {
      banner = el("div", "consent");
      banner.setAttribute("role", "region");
      banner.setAttribute("aria-label", "Cookie choice");
      var p = el("p", "", "DARKSIDE counts visits with GoatCounter (no cookies, no personal data). With your OK it also uses " +
        "Google Analytics, which sets cookies to measure page views, rough location and device type. " +
        "Nothing about your puck is ever sent. You can change this any time under Cookie settings. ");
      var more = el("a", "", "Privacy note");
      more.href = "/index.html#privacy";
      p.appendChild(more);
      var row = el("div", "consent-buttons");
      var yes = el("button", "consent-accept", "Accept");
      var no = el("button", "consent-decline", "Decline");
      yes.type = "button";
      no.type = "button";
      yes.addEventListener("click", function () { choose("granted"); });
      no.addEventListener("click", function () { choose("denied"); });
      row.appendChild(yes);
      row.appendChild(no);
      banner.appendChild(p);
      banner.appendChild(row);
      d.body.appendChild(banner);
    }
    banner.hidden = false;
  }

  function countGC(name) {
    if (w.goatcounter && typeof w.goatcounter.count === "function") {
      w.goatcounter.count({ path: name, title: name, event: true });
      return true;
    }
    return false;
  }

  // Fire-and-forget. Only the fixed event name leaves the page: no device data, ever.
  function event(name) {
    try {
      if (typeof name !== "string" || EVENTS.indexOf(name) === -1) return;
      if (gaLoaded && readChoice() === "granted" && typeof w.gtag === "function") w.gtag("event", name);
      // An event sent while the page loads can arrive before count.v4.js: retry once on window load.
      if (!countGC(name) && d.readyState !== "complete" && typeof w.addEventListener === "function") {
        w.addEventListener("load", function () { try { countGC(name); } catch (e) { /* ignore */ } }, { once: true });
      }
    } catch (e) { /* analytics must never affect the page */ }
  }

  w.darksideAnalytics = { event: event, openSettings: showBanner };

  try {
    loadGoatCounter();
    var choice = readChoice();
    if (choice === "granted") loadGA();
    else if (choice !== "denied") showBanner();
    var links = d.querySelectorAll("[data-cookie-settings]");
    for (var i = 0; i < links.length; i++) {
      links[i].addEventListener("click", function (e) { e.preventDefault(); showBanner(); });
    }
  } catch (e) { /* never break the page */ }
})(window);
