// Drives viewer.js outside a browser, under gjs: `gjs page_check.js <bundle dir>`.
// A stand-in document records text, attributes and event handlers; the script
// renders records, fires the controls' handlers and prints one JSON object.
// test_viz.py runs it; it also checks a real bundle's data.json.
const GLib = imports.gi.GLib;
const read = path => imports.byteArray.toString(GLib.file_get_contents(path)[1]);
const bundle = ARGV[0];
// viewer.js is strict code, so indirect eval keeps its names local; return them.
const v = (0, eval)(read(bundle + "/viewer.js") + "\n;({directoryAfter, buildCheckpoints, Viewer})");
const data = JSON.parse(read(bundle + "/data.json"));
const RENDERED = 200;  // records rendered one by one; then the last one

class Element {
  constructor(tag) {
    this.tagName = tag;
    this.children = [];
    this.attributes = {};
    this.handlers = {};
    this.style = {};
    this.textContent = "";
    this.hidden = false;
    this.className = "";
    this.value = "";
  }
  appendChild(child) { this.children.push(child); return child; }
  replaceChildren(...children) { this.children = children; }
  setAttribute(key, value) { this.attributes[key] = String(value); }
  addEventListener(type, handler) { this.handlers[type] = handler; }
  getBoundingClientRect() { return { left: 0, width: 600 }; }
  allText() {
    return [this.textContent].concat(this.children.map(c => (c.allText ? c.allText() : c.textContent))).join(" ");
  }
}

const global = (0, eval)("this");  // gjs 1.56 has no globalThis
const byId = {};
const documentHandlers = {};
global.document = {
  createElement: tag => new Element(tag.toUpperCase()),
  createElementNS: (ns, tag) => new Element(tag),
  createTextNode: text => ({ textContent: text }),
  addEventListener: (type, handler) => { documentHandlers[type] = handler; },
  getElementById: id => byId[id] || (byId[id] = new Element("#" + id)),
};
const el = id => global.document.getElementById(id);
let tick = null;
global.setInterval = handler => { tick = handler; return 1; };
global.clearInterval = () => { tick = null; };

const out = { states: [], views: [] };
if (data.events && data.events.length <= RENDERED) {
  const checkpoints = v.buildCheckpoints(data.tables, data.events);
  for (let seq = 0; seq < data.events.length; seq++) {
    const state = v.directoryAfter(data.events, checkpoints, seq);
    const plain = {};
    for (const name of Object.keys(state)) plain[name] = [...state[name].entries()];
    out.states.push(plain);
  }
}

const viewer = new v.Viewer(data);
viewer.start();
const positions = [];
for (let i = 0; i < Math.min(viewer.length, RENDERED); i++) positions.push(i);
if (viewer.length > RENDERED) positions.push(viewer.length - 1);
for (const i of positions) {
  viewer.go(i);
  out.views.push({
    position: el("position").textContent,
    record: el("record").textContent,
    messages: el("messages").children.length,
    tables: el("tables").allText(),
  });
}

if (viewer.length > 1) {
  const controls = {};
  el("slider").value = "1";
  el("slider").handlers.input();
  controls.slider = viewer.position;
  viewer.go(0);
  el("play").handlers.click();
  controls.playing = [el("play").textContent, tick !== null];
  tick();
  controls.afterTick = viewer.position;
  el("play").handlers.click();
  controls.paused = [el("play").textContent, tick === null];
  const key = name => documentHandlers.keydown({ key: name, target: { tagName: "BODY" }, preventDefault() {} });
  key("ArrowRight");
  controls.afterRight = viewer.position;
  key("ArrowLeft");
  controls.afterLeft = viewer.position;
  if (el("charts").children.length) {
    el("charts").children[0].children[2].handlers.click({ clientX: 600 });
    controls.chartClickLast = viewer.position;
  }
  out.controls = controls;
}
if (data.events) {
  viewer.go(0, 0);
  viewer.stepMessage(1);
  out.afterStep = [viewer.position, viewer.message];
  viewer.go(0);
  viewer.stepMessage(-1);
  out.beforeLast = [viewer.position, viewer.message];
  viewer.go(0);
  viewer.stepMessage(1);
  out.pastLast = [viewer.position, viewer.message];
}
out.length = viewer.length;
// A note element exists here only once the page has shown it.
out.notes = ["charts-note", "transaction-note", "tables-note"].map(id =>
  byId[id] && !byId[id].hidden ? byId[id].textContent : null);
out.charts = el("charts").children.length;
print(JSON.stringify(out));
