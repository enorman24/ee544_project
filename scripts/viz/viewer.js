"use strict";

// The pure functions come first and touch no page element, so they can be run
// outside a browser. data.json is written by build_viz.py.

const CHECKPOINT_EVERY = 512;
const MAX_TABLE_ROWS = 2000;
const CHARTS = [
  { title: "Live directory entries", series: ["line_entries_live", "region_entries_live"] },
  { title: "Split line allocations", series: ["split_line_allocations"] },
  { title: "Cache misses", series: ["cache_data_misses", "cache_permission_misses"] },
  { title: "Probe messages", series: ["probe_messages"] },
  { title: "Directory table searches", series: ["directory_line_probes", "directory_region_probes"] },
];

function emptyDirectory(tables) {
  const state = {};
  for (const name of Object.keys(tables)) state[name] = new Map();
  return state;
}

function copyDirectory(state) {
  const copy = {};
  for (const name of Object.keys(state)) copy[name] = new Map(state[name]);
  return copy;
}

// An entry change holds the slot's contents after the record; null empties it.
function applyChanges(state, event) {
  for (const change of event.entries) {
    if (change.entry === null) state[change.table].delete(change.slot);
    else state[change.table].set(change.slot, change.entry);
  }
}

// checkpoints[k] is the directory after records 0 .. k * CHECKPOINT_EVERY - 1.
function buildCheckpoints(tables, events) {
  const checkpoints = [emptyDirectory(tables)];
  const state = emptyDirectory(tables);
  events.forEach((event, seq) => {
    applyChanges(state, event);
    if ((seq + 1) % CHECKPOINT_EVERY === 0) checkpoints.push(copyDirectory(state));
  });
  return checkpoints;
}

// The directory after record seq, every table starting empty at cold reset.
function directoryAfter(events, checkpoints, seq) {
  const k = Math.min(Math.floor((seq + 1) / CHECKPOINT_EVERY), checkpoints.length - 1);
  const state = copyDirectory(checkpoints[k]);
  for (let s = k * CHECKPOINT_EVERY; s <= seq; s++) applyChanges(state, events[s]);
  return state;
}

// Index of the time-series window holding record seq (first_seq is column 1).
function windowOf(rows, seq) {
  let low = 0;
  let high = rows.length - 1;
  while (low < high) {
    const mid = Math.ceil((low + high) / 2);
    if (rows[mid][1] <= seq) low = mid;
    else high = mid - 1;
  }
  return low;
}

function hex(value) {
  return "0x" + value.toString(16);
}

function agentSet(agents) {
  return "{" + agents.join(",") + "}";
}

// The columns after slot, set, way and base, by the keys the entry has: a line or
// coarse region entry, a dual-mode region entry, or a sectored region entry.
function entryFields(entry) {
  if ("lines" in entry) {
    return { lines: entry.lines.map((line, j) => j + ":" + (line.m ? "M" : "") + agentSet(line.mask)).join(" ") };
  }
  if ("presence" in entry) {
    return { owner: entry.owner, presence: entry.presence, bypass: entry.bypass };
  }
  const fields = { state: entry.state, sharers: agentSet(entry.mask) };
  for (const key of Object.keys(entry)) {
    if (!["type", "base", "state", "mask"].includes(key)) fields[key] = JSON.stringify(entry[key]);
  }
  return fields;
}

function nodeName(data, node) {
  if (node === data.directory_node) return "Directory";
  if (node === data.memory_node) return "Memory";
  return (data.agents[node].kind === "cpu" ? "CPU " : "Acc ") + node;
}

function messageText(data, message) {
  const parts = [message.opcode, nodeName(data, message.source) + " -> " + nodeName(data, message.destination),
    message.scope + " " + hex(message.address), message.cause];
  if (message.payload_bytes) parts.push(message.payload_bytes + " B");
  if (message.transaction) parts.push("txn [" + message.transaction.join(",") + "]");
  if (message.flags.length) parts.push(message.flags.join(" "));
  return parts.join("  ");
}

// ---- Page ----

const SVG_NS = "http://www.w3.org/2000/svg";

function svg(tag, attributes, parent) {
  const element = document.createElementNS(SVG_NS, tag);
  for (const [key, value] of Object.entries(attributes)) element.setAttribute(key, value);
  if (parent) parent.appendChild(element);
  return element;
}

function html(tag, text, parent, className) {
  const element = document.createElement(tag);
  if (text !== undefined && text !== null) element.textContent = text;
  if (className) element.className = className;
  if (parent) parent.appendChild(element);
  return element;
}

function showNote(id, text) {
  const note = document.getElementById(id);
  note.textContent = text;
  note.hidden = false;
}

class Viewer {
  constructor(data) {
    this.data = data;
    this.events = data.events;
    this.rows = data.timeseries ? data.timeseries.rows : null;
    this.byRecord = this.events !== null;
    this.checkpoints = this.byRecord ? buildCheckpoints(data.tables, this.events) : null;
    this.position = 0;
    this.message = 0;
    this.timer = null;
    this.charts = [];
  }

  get length() {
    if (this.byRecord) return this.events.length;
    return this.rows ? this.rows.length : 0;
  }

  start() {
    const data = this.data;
    const config = data.run.configuration;
    document.getElementById("title").textContent = "Run " + data.run.name;
    const kinds = data.agents.filter(a => a.kind === "cpu").length + " CPUs, " +
      data.agents.filter(a => a.kind === "accelerator").length + " accelerators";
    const generator = data.run.trace_generator;
    const trace = generator && generator.synthetic === false ? "real trace"
      : generator && generator.synthetic === true ? "synthetic trace" : "trace with no generator manifest";
    document.getElementById("summary").textContent = data.run.mode + " mode, " + data.run.completed_records +
      " records, " + kinds + ", " + config.line_bytes + " B lines, " + config.region_lines +
      " lines per region; model only, " + trace + ".";

    if (!this.rows) showNote("charts-note", "No time series. " + data.missing.timeseries);
    if (!this.byRecord) {
      const why = "No event log. " + data.missing.events;
      showNote("transaction-note", why);
      showNote("tables-note", why + " The directory entries are rebuilt from the event log.");
    } else {
      document.getElementById("transaction").hidden = false;
      if (Object.keys(data.tables).length === 0)
        showNote("tables-note", "Mode " + data.run.mode + " has no directory tables.");
    }
    if (this.rows) this.drawCharts();
    if (this.length === 0) return;

    const slider = document.getElementById("slider");
    slider.max = this.length - 1;
    slider.addEventListener("input", () => this.go(Number(slider.value)));
    document.getElementById("controls").hidden = false;
    document.getElementById("play").addEventListener("click", () => this.togglePlay());
    document.getElementById("speed").addEventListener("change", () => { if (this.timer) { this.togglePlay(); this.togglePlay(); } });
    document.getElementById("prev-record").addEventListener("click", () => this.go(this.position - 1));
    document.getElementById("next-record").addEventListener("click", () => this.go(this.position + 1));
    document.getElementById("prev-message").addEventListener("click", () => this.stepMessage(-1));
    document.getElementById("next-message").addEventListener("click", () => this.stepMessage(1));
    for (const id of ["prev-message", "next-message"]) document.getElementById(id).hidden = !this.byRecord;
    document.addEventListener("keydown", event => {
      // A focused button or select already acts on Space and the arrow keys.
      if (event.target.tagName === "SELECT" || event.target.tagName === "BUTTON") return;
      if (event.key === "ArrowLeft") this.go(this.position - 1);
      else if (event.key === "ArrowRight") this.go(this.position + 1);
      else if (event.key === "[") this.stepMessage(-1);
      else if (event.key === "]") this.stepMessage(1);
      else if (event.key === " ") this.togglePlay();
      else return;
      event.preventDefault();
    });
    this.go(0);
  }

  // Moving to a record shows all its messages, the last one current.
  go(position, message) {
    position = Math.max(0, Math.min(this.length - 1, position));
    this.position = position;
    const count = this.byRecord ? this.events[position].messages.length : 0;
    this.message = message === undefined ? count - 1 : Math.max(0, Math.min(count - 1, message));
    document.getElementById("slider").value = position;
    this.render();
  }

  stepMessage(direction) {
    if (!this.byRecord) return;
    const count = this.events[this.position].messages.length;
    const next = this.message + direction;
    if (next >= 0 && next < count) this.go(this.position, next);
    else if (direction > 0 && this.position + 1 < this.length) this.go(this.position + 1, 0);
    else if (direction < 0 && this.position > 0) this.go(this.position - 1);
  }

  togglePlay() {
    const button = document.getElementById("play");
    if (this.timer) {
      clearInterval(this.timer);
      this.timer = null;
      button.textContent = "Play";
      return;
    }
    if (this.position >= this.length - 1) this.go(0);
    button.textContent = "Pause";
    this.timer = setInterval(() => {
      if (this.position >= this.length - 1) this.togglePlay();
      else this.go(this.position + 1);
    }, Number(document.getElementById("speed").value));
  }

  currentWindow() {
    if (!this.rows) return null;
    return this.byRecord ? windowOf(this.rows, this.position) : this.position;
  }

  render() {
    const windowIndex = this.currentWindow();
    let text;
    if (this.byRecord) {
      text = "record " + this.position + " of " + (this.length - 1);
      if (windowIndex !== null) text += ", window " + windowIndex;
    } else {
      const row = this.rows[windowIndex];
      text = "window " + windowIndex + " of " + (this.length - 1) + " (records " + row[1] + " to " + row[2] + ")";
    }
    document.getElementById("position").textContent = text;
    for (const chart of this.charts) this.moveCursor(chart, windowIndex);
    if (this.byRecord) {
      this.renderTransaction();
      this.renderTables();
    }
  }

  drawCharts() {
    const columns = this.data.timeseries.columns;
    const container = document.getElementById("charts");
    const width = 600;
    const height = 150;
    const pad = { left: 44, right: 8, top: 8, bottom: 20 };
    const n = this.rows.length;
    const x = i => pad.left + (n === 1 ? 0 : i * (width - pad.left - pad.right) / (n - 1));
    for (const spec of CHARTS) {
      const indexes = spec.series.map(name => columns.indexOf(name));
      let max = 1;
      for (const row of this.rows) for (const i of indexes) max = Math.max(max, row[i]);
      const y = v => height - pad.bottom - v * (height - pad.top - pad.bottom) / max;
      const box = html("div", null, container, "chart");
      html("h3", spec.title + " per window", box);
      const legend = html("div", null, box, "legend");
      const plot = svg("svg", { viewBox: "0 0 " + width + " " + height, role: "img", "aria-label": spec.title }, box);
      svg("line", { x1: pad.left, x2: width - pad.right, y1: y(0), y2: y(0), class: "axis" }, plot);
      svg("line", { x1: pad.left, x2: pad.left, y1: pad.top, y2: y(0), class: "axis" }, plot);
      svg("text", { x: pad.left - 4, y: pad.top + 8, "text-anchor": "end", class: "axis-label" }, plot).textContent = max;
      svg("text", { x: pad.left - 4, y: y(0), "text-anchor": "end", class: "axis-label" }, plot).textContent = 0;
      svg("text", { x: pad.left, y: height - 4, class: "axis-label" }, plot).textContent = "window 0";
      svg("text", { x: width - pad.right, y: height - 4, "text-anchor": "end", class: "axis-label" }, plot).textContent = "window " + (n - 1);
      spec.series.forEach((name, k) => {
        const color = "var(--series-" + (k + 1) + ")";
        const points = this.rows.map((row, i) => x(i).toFixed(1) + "," + y(row[indexes[k]]).toFixed(1)).join(" ");
        svg("polyline", { points: points, fill: "none", stroke: color, "stroke-width": 1.5 }, plot);
        const item = html("span", null, legend);
        html("span", null, item, "swatch").style.background = color;
        item.appendChild(document.createTextNode(name));
      });
      const value = html("div", null, box, "legend mono");
      const cursor = svg("line", { y1: pad.top, y2: y(0), class: "cursor" }, plot);
      plot.addEventListener("click", event => {
        const bounds = plot.getBoundingClientRect();
        const px = (event.clientX - bounds.left) * width / bounds.width;
        const i = Math.round((px - pad.left) * (n - 1) / (width - pad.left - pad.right));
        const windowIndex = Math.max(0, Math.min(n - 1, i));
        this.go(this.byRecord ? this.rows[windowIndex][1] : windowIndex);
      });
      this.charts.push({ cursor: cursor, x: x, value: value, indexes: indexes, spec: spec });
    }
  }

  moveCursor(chart, windowIndex) {
    chart.cursor.setAttribute("x1", chart.x(windowIndex));
    chart.cursor.setAttribute("x2", chart.x(windowIndex));
    const row = this.rows[windowIndex];
    chart.value.textContent = "window " + windowIndex + ": " +
      chart.spec.series.map((name, k) => name + " " + row[chart.indexes[k]]).join(", ");
  }

  renderTransaction() {
    const data = this.data;
    const event = this.events[this.position];
    document.getElementById("record").textContent = "seq " + event.seq + "  " + nodeName(data, event.agent) + "  " +
      event.op + " " + hex(event.address) + "  " + event.outcome + (event.miss_cause ? " (" + event.miss_cause + ")" : "") +
      "  " + event.messages.length + " messages, " + event.entries.length + " entry changes";

    const agents = data.agents.length;
    const width = Math.max(640, agents * 96 + 40);
    const height = 400;
    const nodeW = 76;
    const nodeH = 34;
    const centers = {};
    data.agents.forEach((agent, i) => { centers[agent.id] = { x: 20 + (i + 0.5) * (width - 40) / agents, y: 100 }; });
    // Memory sits off the directory's vertical, so a middle agent's arrow to memory
    // (a bypass or software-mode MemRead) does not pass behind the directory.
    centers[data.directory_node] = { x: width / 2, y: 250 };
    centers[data.memory_node] = { x: width / 2 + 180, y: 350 };

    const plot = svg("svg", { viewBox: "0 0 " + width + " " + height, role: "img", "aria-label": "Messages of the selected record" });
    const defs = svg("defs", {}, plot);
    for (const [id, color] of [["head", "var(--muted)"], ["head-current", "var(--accent)"]]) {
      const marker = svg("marker", { id: id, viewBox: "0 0 10 10", refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: "auto" }, defs);
      svg("path", { d: "M0,0 L10,5 L0,10 z", style: "fill: " + color }, marker);
    }

    const shown = event.messages.slice(0, this.message + 1);
    // Count arrows per ordered pair so repeated messages bend apart instead of overlapping.
    const seen = {};
    const arrows = svg("g", {}, plot);
    const nodes = svg("g", {}, plot);
    const labels = svg("g", {}, plot);
    shown.forEach((message, i) => {
      const a = centers[message.source];
      const b = centers[message.destination];
      const pair = message.source + ">" + message.destination;
      seen[pair] = (seen[pair] || 0) + 1;
      const dx = b.x - a.x;
      const dy = b.y - a.y;
      const length = Math.hypot(dx, dy) || 1;
      const trimStart = Math.min(nodeW / 2 / Math.abs(dx / length || 1e-9), nodeH / 2 / Math.abs(dy / length || 1e-9)) + 2;
      const trimEnd = trimStart + 2;
      const start = { x: a.x + dx * trimStart / length, y: a.y + dy * trimStart / length };
      const end = { x: b.x - dx * trimEnd / length, y: b.y - dy * trimEnd / length };
      // Bend to the right of the direction of travel, so A->B and B->A separate. An
      // arrow between agents bends with its length to clear the agents between them.
      const between = message.source < agents && message.destination < agents;
      const bend = 18 + 14 * (seen[pair] - 1) + (between ? Math.min(0.3 * length, 120) : 0);
      const control = { x: (start.x + end.x) / 2 - dy / length * bend, y: (start.y + end.y) / 2 + dx / length * bend };
      const current = i === this.message;
      svg("path", {
        d: "M" + start.x + "," + start.y + " Q" + control.x + "," + control.y + " " + end.x + "," + end.y,
        class: current ? "arrow current" : "arrow", "marker-end": "url(#" + (current ? "head-current" : "head") + ")",
      }, arrows);
      const mid = { x: (start.x + 2 * control.x + end.x) / 4, y: (start.y + 2 * control.y + end.y) / 4 };
      // Earlier messages carry their number and opcode; the current one adds cause and flags.
      if (current) {
        svg("text", { x: mid.x, y: mid.y - 4, class: "arrow-label" }, labels).textContent =
          i + ". " + message.opcode + " (" + message.cause + ")" + (message.flags.length ? " " + message.flags.join(" ") : "");
      } else {
        svg("text", { x: mid.x, y: mid.y - 3, class: "arrow-number" }, labels).textContent = i + ". " + message.opcode;
      }
    });

    for (const [node, center] of Object.entries(centers)) {
      const id = Number(node);
      let kind = id === data.directory_node ? "directory" : id === data.memory_node ? "memory" : data.agents[id].kind;
      if (id === event.agent) kind += " requester";
      const group = svg("g", { class: "node " + kind }, nodes);
      svg("rect", { x: center.x - nodeW / 2, y: center.y - nodeH / 2, width: nodeW, height: nodeH, rx: 6 }, group);
      svg("text", { x: center.x, y: center.y }, group).textContent = nodeName(data, id);
    }
    const diagram = document.getElementById("diagram");
    diagram.replaceChildren(plot);

    const list = document.getElementById("messages");
    list.replaceChildren();
    event.messages.forEach((message, i) => {
      const item = html("li", messageText(data, message), list, i === this.message ? "current" : i > this.message ? "later" : "");
      item.addEventListener("click", () => this.go(this.position, i));
    });
    if (event.messages.length === 0) html("li", "No messages: the record completed in its cache.", list, "later");
  }

  renderTables() {
    const data = this.data;
    const event = this.events[this.position];
    const state = directoryAfter(this.events, this.checkpoints, this.position);
    const changed = {};
    for (const change of event.entries) changed[change.table + ":" + change.slot] = change.entry;
    const container = document.getElementById("tables");
    container.replaceChildren();
    html("p", "After record " + this.position + ". Highlighted rows changed in this record. Sharers and masks list agent numbers; presence is one bit per line in address order.", container, "muted");

    for (const [name, size] of Object.entries(data.tables)) {
      const sets = size.entries / size.ways;
      const slots = [...state[name].keys()].sort((p, q) => p - q);
      // The shared pool holds both entry types; show them as two tables.
      const groups = name === "pool"
        ? [["Pool: line entries", "line"], ["Pool: region entries", "region"]]
        : [[name === "line" ? "Line table" : "Region table", null]];
      for (const [title, type] of groups) {
        const mine = slots.filter(slot => type === null || state[name].get(slot).type === type);
        html("h3", title + " (" + mine.length + " valid of " + size.entries + " slots: " + sets + " x " + size.ways + " ways)", container);
        const cleared = event.entries.filter(c => c.table === name && c.entry === null).map(c => c.slot);
        if (cleared.length) html("p", "Invalidated in this record: slot " + cleared.join(", "), container, "muted");
        if (mine.length === 0) continue;
        const rows = mine.slice(0, MAX_TABLE_ROWS).map(slot => {
          const entry = state[name].get(slot);
          return { slot: slot, cells: Object.assign({ slot: slot, set: Math.floor(slot / size.ways), way: slot % size.ways, base: hex(entry.base) }, entryFields(entry)) };
        });
        const headers = [];
        for (const row of rows) for (const key of Object.keys(row.cells)) if (!headers.includes(key)) headers.push(key);
        const wrap = html("div", null, container, "table-wrap");
        const table = html("table", null, wrap, "mono");
        const head = html("tr", null, html("thead", null, table));
        for (const key of headers) html("th", key, head);
        const body = html("tbody", null, table);
        for (const row of rows) {
          const tr = html("tr", null, body, (name + ":" + row.slot) in changed ? "changed" : "");
          for (const key of headers) html("td", row.cells[key] === undefined ? "" : String(row.cells[key]), tr);
        }
        if (mine.length > MAX_TABLE_ROWS) html("p", "Showing the first " + MAX_TABLE_ROWS + " valid slots.", container, "muted");
      }
    }
  }
}

if (typeof document !== "undefined") {
  // A rebuild writes the same URL, so never take a cached copy.
  fetch("data.json", { cache: "no-store" })
    .then(response => {
      if (!response.ok) throw new Error("data.json: HTTP " + response.status);
      return response.json();
    })
    .then(data => new Viewer(data).start())
    .catch(error => { document.getElementById("summary").textContent = "Could not load the run: " + error.message; });
}
