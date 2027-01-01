// The page's side of ovel_web: loads the app, sends it what the page hears,
// and copies what a frame repainted to the canvas.
//
//   <canvas id="ovel" data-app="/app.wasm" data-assets="/inter.ttf /mono.ttf"></canvas>
//   <script type="module" src="/page.js"></script>
//
// Nothing here trusts the app's text: an address has to be on this site, and
// no text is ever read as HTML.
const canvas = document.getElementById("ovel");
const view = canvas.getContext("2d", { alpha: false });
const decoder = new TextDecoder();
const encoder = new TextEncoder();

// Event kinds, as in host.blood.
const RESIZE = 2, MOVE = 3, DOWN = 4, UP = 5, KEY = 7, TEXT = 8, IME = 9, SCALE = 10, LEAVE = 11;
const FOCUS = 13, THEME = 14, SCROLL = 16, LOST = 17, MARKED = 18, GENTLE = 19, PATH = 32, REPLY = 33, LINE = 34, LINK = 35;
const SHIFT = 1, CTRL = 2, ALT = 4, META = 8;
// Events wait here for the app, and texts beside them in the same order.
const queue = [];
const texts = [];
// A tab nobody looks at still hears its streams, in turns this far apart.
const HIDDEN_TURN_MS = 1000;
// An input method, a paste and an answer may be long, but not without end.
const MOST_BYTES = 64 * 1024 * 1024;

let wasm = null, app = 0n, memory = null, due = false, broken = false;

const say = (kind, a = 0, b = 0, c = 0, d = 0, e = 0) => {
  // Of a run of moves only the last place counts.
  const n = queue.length;
  if (kind === MOVE && n >= 6 && queue[n - 6] === MOVE) queue.length = n - 6;
  queue.push(kind, a | 0, b | 0, c | 0, d | 0, e | 0);
  wake();
};
const put = (text) => {
  const bytes = typeof text === "string" ? encoder.encode(text) : text;
  texts.push(bytes);
  return bytes.length;
};

const turn = () => {
  due = false;
  if (broken || !wasm) return;
  try {
    if (wasm.ovel_web_turn(app)) wake();
  } catch (error) {
    stop(error);
  }
};
const wake = () => {
  if (due || broken || !wasm) return;
  due = true;
  if (document.hidden) setTimeout(turn, HIDDEN_TURN_MS);
  else requestAnimationFrame(turn);
};

// A module that trapped cannot go on. Say so in a way that needs no module.
const stop = (error) => {
  broken = true;
  console.error(error);
  for (const s of streams.values()) s.close();
  const box = document.createElement("div");
  box.setAttribute("role", "alert");
  box.style.cssText = "position:fixed;inset:0;display:grid;place-content:center;justify-items:center;gap:16px;background:#f2f2f6;color:#0b0b0f;font:17px/1.5 system-ui,sans-serif";
  const text = document.createElement("p");
  text.textContent = "This page stopped working.";
  const again = document.createElement("button");
  again.textContent = "Load it again";
  again.style.cssText = "height:48px;padding:0 24px;border:0;border-radius:24px;background:#0b0b0f;color:#fff;font:600 15px system-ui,sans-serif;cursor:pointer";
  again.onclick = () => location.reload();
  box.append(text, again);
  document.body.append(box);
  again.focus();
};

// Size and scale.
const scale = () => Math.min(8, Math.max(0.25, devicePixelRatio || 1));
const size = () => {
  const box = canvas.getBoundingClientRect();
  return [Math.max(1, Math.round(box.width * scale())), Math.max(1, Math.round(box.height * scale()))];
};
let shown = 0;
const fit = () => {
  const [w, h] = size();
  if (shown !== scale()) {
    shown = scale();
    say(SCALE, Math.round(shown * 1000));
  }
  if (canvas.width === w && canvas.height === h) return;
  // A canvas that changes its size is empty until the next copy. Keep the old
  // picture meanwhile, so a window that is dragged wider does not flash.
  const old = canvas.width && canvas.height ? view.getImageData(0, 0, Math.min(w, canvas.width), Math.min(h, canvas.height)) : null;
  canvas.width = w;
  canvas.height = h;
  if (old) view.putImageData(old, 0, 0);
  say(RESIZE, w, h);
};

// The pointer. A place is in the canvas's pixels.
const place = (e) => {
  const box = canvas.getBoundingClientRect();
  return [Math.round((e.clientX - box.left) * scale()), Math.round((e.clientY - box.top) * scale())];
};
const mods = (e) => (e.shiftKey ? SHIFT : 0) | (e.ctrlKey ? CTRL : 0) | (e.altKey ? ALT : 0) | (e.metaKey ? META : 0);
const button = (e) => (e.button === 2 ? 1 : e.button === 1 ? 2 : 0);
// A finger that moves scrolls; one that stays is a press.
const SLOP = 8;
let finger = null;

canvas.addEventListener("pointermove", (e) => {
  const [x, y] = place(e);
  if (finger && finger.id === e.pointerId) {
    const dx = e.clientX - finger.x, dy = e.clientY - finger.y;
    if (!finger.scrolls && Math.hypot(dx, dy) < SLOP) return;
    finger.scrolls = true;
    finger.x = e.clientX;
    finger.y = e.clientY;
    say(SCROLL, finger.at[0], finger.at[1], -dx * scale() * 1000, -dy * scale() * 1000, 0);
    return;
  }
  if (!finger) say(MOVE, x, y);
});
canvas.addEventListener("pointerdown", (e) => {
  const [x, y] = place(e);
  if (e.pointerType === "touch") {
    if (!finger) finger = { id: e.pointerId, x: e.clientX, y: e.clientY, at: [x, y], scrolls: false };
    return;
  }
  canvas.setPointerCapture(e.pointerId);
  say(DOWN, x, y, button(e), mods(e), e.timeStamp % 2147483648);
  if (e.button === 1) e.preventDefault();
});
canvas.addEventListener("pointerup", (e) => {
  const [x, y] = place(e);
  if (finger && finger.id === e.pointerId) {
    const tap = !finger.scrolls;
    finger = null;
    if (!tap) return;
    say(MOVE, x, y);
    say(DOWN, x, y, 0, mods(e), e.timeStamp % 2147483648);
    say(UP, x, y, 0, mods(e));
    say(LEAVE);
    now();
    return;
  }
  say(UP, x, y, button(e), mods(e));
  now();
});
canvas.addEventListener("pointercancel", (e) => {
  if (finger && finger.id === e.pointerId) finger = null;
  else say(LOST);
});
canvas.addEventListener("pointerleave", () => { if (!finger) say(LEAVE); });
// The right button is the app's, as its menus are. With Shift the browser's
// own menu opens.
canvas.addEventListener("contextmenu", (e) => { if (!e.shiftKey) e.preventDefault(); });
canvas.addEventListener("wheel", (e) => {
  // Ctrl and the wheel is the browser's zoom.
  if (e.ctrlKey) return;
  e.preventDefault();
  const [x, y] = place(e);
  const line = e.deltaMode === 1 ? 20 : e.deltaMode === 2 ? canvas.clientHeight : 1;
  let dx = e.deltaX * line, dy = e.deltaY * line;
  if (e.shiftKey && !dx) [dx, dy] = [dy, 0];
  const k = scale() * 1000;
  say(SCROLL, x, y, dx * k, dy * k, mods(e));
}, { passive: false });

// Typing goes into a field of the page's own. It lies under the caret of the
// app's field and is empty between two letters.
const field = document.createElement("textarea");
field.setAttribute("aria-hidden", "true");
field.tabIndex = -1;
for (const [k, v] of [["autocomplete", "off"], ["autocapitalize", "off"], ["autocorrect", "off"], ["spellcheck", "false"]]) field.setAttribute(k, v);
field.style.cssText = "position:fixed;left:0;top:0;width:1px;height:20px;padding:0;border:0;margin:0;outline:0;resize:none;overflow:hidden;opacity:0;font-size:16px;pointer-events:none";
document.body.append(field);
canvas.tabIndex = 0;
canvas.style.outline = "none";
canvas.style.touchAction = "none";
let writes = false, composes = false;

const NAMED = {
  Backspace: 8, Tab: 9, Enter: 13, Escape: 27, " ": 32, ArrowLeft: 1114112, ArrowRight: 1114113, ArrowUp: 1114114,
  ArrowDown: 1114115, Home: 1114116, End: 1114117, Delete: 1114118, Insert: 1114119, PageUp: 1114120, PageDown: 1114121,
};
// A letter is its Latin one on any layout, so a shortcut works in all of them.
const code = (e) => {
  if (NAMED[e.key] !== undefined) return NAMED[e.key];
  if (/^F([1-9]|1[0-2])$/.test(e.key)) return 1114127 + Number(e.key.slice(1));
  if (/^Key[A-Z]$/.test(e.code)) return e.code.charCodeAt(3) + 32;
  if (/^Digit[0-9]$/.test(e.code) && (e.ctrlKey || e.metaKey || e.altKey)) return e.code.charCodeAt(5);
  return [...e.key].length === 1 ? e.key.codePointAt(0) : 0;
};
// What the app answers with Ctrl or Cmd. The rest stays the browser's: a new
// tab, a reload, its zoom. Copy, cut and paste come by their own events.
const OURS = new Set(["KeyA", "KeyF", "KeyK", "KeyZ", "KeyY", "Slash", "Enter", "Backspace", "Delete", "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "Home", "End"]);
const CLIP = new Set(["KeyC", "KeyX", "KeyV"]);
const key = (e) => {
  if (e.isComposing || composes) return;
  const held = e.ctrlKey || e.metaKey;
  if (held && !e.altKey && CLIP.has(e.code)) return;
  // AltGr types a letter on many layouts, and comes as Ctrl and Alt.
  const types = [...e.key].length === 1 && (!held || e.getModifierState("AltGraph"));
  const k = code(e);
  if (!k) return;
  if (e.type === "keydown") {
    if (held && !types && !OURS.has(e.code)) return;
    if (/^F([1-9]|1[0-2])$/.test(e.key) && e.key !== "F2" && e.key !== "F3") return;
    if (!types || !writes) e.preventDefault();
  }
  say(KEY, k, mods(e), e.type === "keydown" ? 1 : 0, e.repeat ? 1 : 0);
};
addEventListener("keydown", key);
addEventListener("keyup", key);
field.addEventListener("input", (e) => {
  if (composes || e.isComposing) return;
  if (field.value) say(TEXT, put(field.value));
  field.value = "";
});
field.addEventListener("compositionstart", () => { composes = true; });
field.addEventListener("compositionupdate", (e) => say(MARKED, put(e.data)));
field.addEventListener("compositionend", (e) => {
  composes = false;
  field.value = "";
  say(MARKED, put(""));
  if (e.data) say(IME, put(e.data));
});

// Copy and paste. A browser gives the clipboard only inside these events, so
// the app takes its turn at once and not with the next frame.
let copied = null, pasted = null;
const now = () => { if (wasm && !broken) turn(); };
for (const [type, k] of [["copy", 99], ["cut", 120]]) {
  addEventListener(type, (e) => {
    copied = null;
    const held = e.isTrusted && navigator.platform.startsWith("Mac") ? META : CTRL;
    say(KEY, k, held, 1, 0);
    inside = true;
    now();
    inside = false;
    if (copied === null) return;
    e.clipboardData.setData("text/plain", copied);
    e.preventDefault();
  });
}
let inside = false;
addEventListener("paste", (e) => {
  pasted = e.clipboardData.getData("text/plain").replace(/\r\n?/g, "\n");
  say(KEY, 118, navigator.platform.startsWith("Mac") ? META : CTRL, 1, 0);
  now();
  pasted = null;
  e.preventDefault();
});
const copy = (text) => {
  copied = text;
  if (inside) return;
  // From a button: the new way on a secure page, the old one on any other.
  if (navigator.clipboard && isSecureContext) {
    navigator.clipboard.writeText(text).catch(() => {});
    return;
  }
  const had = document.activeElement;
  const t = document.createElement("textarea");
  t.value = text;
  t.style.cssText = "position:fixed;opacity:0";
  document.body.append(t);
  t.select();
  const stop = (e) => e.stopImmediatePropagation();
  addEventListener("copy", stop, { capture: true, once: true });
  document.execCommand("copy");
  removeEventListener("copy", stop, { capture: true });
  t.remove();
  had?.focus?.();
};

// The server. Every address is made on this site, and checked once more.
const own = (path) => {
  const url = new URL(path, location.origin);
  return url.origin === location.origin && path.startsWith("/") ? url : null;
};
const asked = new Map();
const ask = (id, method, path, body) => {
  const url = own(path);
  if (!url) return 0;
  asked.get(id)?.abort();
  const control = new AbortController();
  asked.set(id, control);
  const head = body ? { "Content-Type": "application/json" } : {};
  const answer = (status, bytes) => {
    if (asked.get(id) !== control) return;
    asked.delete(id);
    say(REPLY, id, status, put(bytes));
  };
  fetch(url, { method, headers: head, body: body || undefined, signal: control.signal, credentials: "same-origin", redirect: "error" })
    .then(async (r) => {
      const bytes = new Uint8Array(await r.arrayBuffer());
      if (bytes.length > MOST_BYTES) answer(0, new Uint8Array());
      else answer(r.status, bytes);
    })
    .catch(() => answer(0, new Uint8Array()));
  return 1;
};
const streams = new Map();
const hush = (id) => {
  streams.get(id)?.close();
  streams.delete(id);
};
const listen = (id, path) => {
  const url = own(path);
  if (!url) return 0;
  hush(id);
  const s = new EventSource(url);
  streams.set(id, s);
  const mine = () => streams.get(id) === s;
  s.onopen = () => { if (mine()) say(LINK, id, 1); };
  s.onerror = () => { if (mine()) say(LINK, id, 0); };
  s.onmessage = (e) => { if (mine()) say(LINE, id, 0, put(e.data)); };
  return 1;
};

const assets = new Map();
const read = (ptr, len) => decoder.decode(new Uint8Array(memory.buffer, ptr >>> 0, len >>> 0));
const poke = (ptr, v) => new DataView(memory.buffer).setInt32(ptr >>> 0, v, true);
const CURSORS = ["default", "pointer", "text", "ew-resize", "ns-resize"];
const where = () => location.pathname + location.search + location.hash;
let alarm = 0;

const page = {
  ovel_web_info(w, h, s, dark) {
    [canvas.width, canvas.height] = size();
    shown = scale();
    poke(w, canvas.width);
    poke(h, canvas.height);
    poke(s, Math.round(shown * 1000));
    poke(dark, night.matches ? 1 : 0);
  },
  ovel_web_take(ptr, len) {
    const n = Math.min(len - (len % 6), queue.length);
    new Int32Array(memory.buffer, ptr >>> 0, n).set(queue.splice(0, n));
    return n;
  },
  ovel_web_text_into(ptr, len) {
    const bytes = texts.shift() ?? new Uint8Array();
    new Uint8Array(memory.buffer, ptr >>> 0, len >>> 0).set(bytes.subarray(0, len));
  },
  ovel_web_present(ptr, len, x, y, w, h) {
    view.putImageData(new ImageData(new Uint8ClampedArray(memory.buffer, ptr >>> 0, len * 4), w, h), x, y);
  },
  ovel_web_now: () => performance.now(),
  ovel_web_later(ms) {
    clearTimeout(alarm);
    alarm = setTimeout(wake, ms);
  },
  ovel_web_zone: (at) => -new Date(at).getTimezoneOffset(),
  ovel_web_title(ptr, len) { document.title = read(ptr, len); },
  ovel_web_cursor(shape) { canvas.style.cursor = CURSORS[shape] ?? "default"; },
  ovel_web_caret(x, y, h) {
    writes = h > 0;
    if (!writes) {
      if (document.activeElement === field) canvas.focus({ preventScroll: true });
      return;
    }
    const box = canvas.getBoundingClientRect();
    field.style.left = `${box.left + x / scale()}px`;
    field.style.top = `${box.top + y / scale()}px`;
    field.style.height = `${h / scale()}px`;
    if (document.activeElement !== field) field.focus({ preventScroll: true });
  },
  ovel_web_copy(ptr, len) { copy(read(ptr, len)); },
  ovel_web_paste() { return pasted === null ? -1 : put(pasted); },
  ovel_web_browse(ptr, len) {
    const url = new URL(read(ptr, len));
    if (url.protocol !== "https:" && url.protocol !== "http:") return 0;
    open(url, "_blank", "noopener,noreferrer");
    return 1;
  },
  ovel_web_asset(ptr, len) {
    const bytes = assets.get(read(ptr, len));
    return bytes ? put(bytes) : -1;
  },
  ovel_web_path: () => put(where()),
  ovel_web_go(ptr, len, replace) {
    const url = own(read(ptr, len));
    if (!url) return 0;
    history[replace ? "replaceState" : "pushState"](null, "", url);
    return 1;
  },
  ovel_web_save(ptr, len) {
    const url = own(read(ptr, len));
    if (!url) return 0;
    const link = document.createElement("a");
    link.href = url;
    link.download = "";
    link.click();
    return 1;
  },
  ovel_web_keep(k, kn, v, vn) { try { localStorage.setItem(read(k, kn), read(v, vn)); } catch { /* A private window keeps nothing. */ } },
  ovel_web_kept(k, kn) {
    let v = null;
    try { v = localStorage.getItem(read(k, kn)); } catch { /* The same. */ }
    return v === null ? -1 : put(v);
  },
  ovel_web_ask: (id, m, mn, p, pn, b, bn) => ask(id, read(m, mn), read(p, pn), read(b, bn)),
  ovel_web_listen: (id, p, pn) => listen(id, read(p, pn)),
  ovel_web_hush: hush,
  ovel_web_gentle: () => (less.matches ? 1 : 0),
};

const night = matchMedia("(prefers-color-scheme: dark)");
const less = matchMedia("(prefers-reduced-motion: reduce)");
const start = async () => {
  const names = (canvas.dataset.assets ?? "").split(/\s+/).filter(Boolean);
  const bytes = async (path) => {
    const r = await fetch(path);
    if (!r.ok) throw new Error(`${path}: ${r.status}`);
    return r.arrayBuffer();
  };
  const [module] = await Promise.all([
    bytes(canvas.dataset.app),
    ...names.map(async (n) => assets.set(n, new Uint8Array(await bytes(n)))),
  ]);
  const { instance } = await WebAssembly.instantiate(module, { env: page });
  wasm = instance.exports;
  memory = wasm.memory;
  wasm.__wasm_call_ctors?.();
  app = wasm.ovel_web_start();
  assets.clear();
  night.addEventListener("change", () => say(THEME, night.matches ? 1 : 0));
  less.addEventListener("change", () => say(GENTLE, less.matches ? 1 : 0));
  addEventListener("popstate", () => say(PATH, put(where())));
  addEventListener("focus", () => say(FOCUS, 1));
  addEventListener("blur", () => say(FOCUS, 0));
  document.addEventListener("visibilitychange", () => { due = false; wake(); });
  new ResizeObserver(fit).observe(canvas);
  addEventListener("resize", fit);
  canvas.focus({ preventScroll: true });
  turn();
};
start().catch(stop);
