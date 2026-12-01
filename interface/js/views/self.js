/* This node: summary tiles, statistics, and Ping neighbors. */
"use strict";
const FRAME_TYPES = ["HELLO", "DATA", "HOP_ACK", "STATUS", "ROUTE_REQ"];

function renderSelf() {
  const s = st.stats;
  const now = nodeNow();
  const up = st.links.filter(l => l.up && l.bidir).length;
  const reach = st.routes.filter(r => !r.retracted).length;
  const held = st.msgs.filter(m => m.role !== "history").length;
  const tiles = [
    ["Uptime", now === null || st.down ? "—" : duration(now / 1000)],
    ["Neighbors", st.ident ? `${up}` : "—"],
    ["Reachable", st.ident ? `${reach}` : "—"],
    ["Delivered", s ? s.delivered : "—"],
  ];
  const more = [
    ["Store", st.storeDepth ?? (st.ident ? held : "—")],
    ["Airtime", s ? duration(s.airtime_ms / 1000) : "—"],
    ["Ack timeouts", s ? s.ack_timeouts : "—"],
    ["Link failures", s ? s.link_failures : "—"],
    ["Dropped", s ? s.evicted + s.expired + s.hop_limit_drops : "—"],
    ["Bad frames", s ? s.rx_bad_tag + s.rx_foreign + s.rx_malformed : "—"],
    ["Ignored frames", s && s.rx_ignored !== undefined ? s.rx_ignored : "—"],
    ["Pings sent / heard", s && s.rx_pings !== undefined ? `${s.tx_pings} / ${s.rx_pings}` : "—"],
  ];
  $("self").innerHTML = tiles.map(([k, v]) => `<div><span>${T(k)}</span><b>${esc(v)}</b></div>`).join("");
  $("self-more").innerHTML = more.map(([k, v]) => `<div><span>${T(k)}</span><b>${esc(v)}</b></div>`).join("");
  renderIgnore();
  if (!s) { $("frames").innerHTML = ""; return; }
  $("frames").innerHTML = `<tr><th>${T("Frames")}</th>${FRAME_TYPES.map(t => `<th>${T(t)}</th>`).join("")}</tr>` +
    `<tr><td>Sent</td>${FRAME_TYPES.map((_, i) => `<td>${s.tx_frames[i]}</td>`).join("")}</tr>` +
    `<tr><td>Received</td>${FRAME_TYPES.map((_, i) => `<td>${s.rx_frames[i]}</td>`).join("")}</tr>`;
}

/* Ping: one HELLO now; neighbors that hear it answer with a triggered HELLO within about 1 to 3 s of node time.
   A neighbor counts as answered when its last-HELLO time moves after the ping. */
const PING_WINDOW_MS = 15000;  // node time in which answers are still expected
const PING_SHOW_MS = 30000;    // wall time the result stays on screen
function pingAnswered(l) {
  const p = st.ping;
  return !!p && l.hello_at_ms !== undefined && l.hello_at_ms !== p.before.get(l.id) && l.hello_at_ms >= p.at - 1000;
}
function renderPing() {
  const btn = $("btn-ping");
  btn.disabled = !transport || st.down || !st.ident;
  if (st.ping && performance.now() - st.ping.wall > PING_SHOW_MS) st.ping = null;  // wall time, so the result stays readable at any sim speed
  const p = st.ping, now = nodeNow();
  if (!p) { $("ping-note").textContent = ""; return; }
  const up = st.links.filter(l => l.up);
  const got = up.filter(pingAnswered).length;
  const open = now !== null && now - p.at < PING_WINDOW_MS;
  $("ping-note").textContent = `ping: ${got} of ${up.length} answered${open ? "…" : ""}`;
}
async function sendPing() {
  const before = new Map(st.links.map(l => [l.id, l.hello_at_ms]));
  const at = nodeNow();
  let res;
  try { res = await command("ping", false); } catch (e) { log(String(e.message || e), "err"); return; }
  if (!res.ok) {
    $("ping-note").textContent = res.reason === "too_soon" ? "ping: wait a moment" : `ping failed: ${res.reason}`;
    return;
  }
  st.ping = { at: at ?? 0, before, wall: performance.now() };
  renderLinks();
  const k = speed > 0 ? speed : 1;  // replies come in node time; poll sooner than the 5 s cycle while they arrive
  for (const ms of [1500, 3500, 6000]) setTimeout(refresh, ms / k);
}
$("btn-ping").onclick = sendPing;

/* Ignore list: nodes whose frames this node drops on receipt, to force multi-hop paths between nodes in radio range. */
function renderIgnore() {
  const row = $("ignore-row");
  row.hidden = !Array.isArray(st.ignored) || st.down;
  if (row.hidden) return;
  $("ignore-list").innerHTML = st.ignored.length
    ? st.ignored.map(id => `<button type="button" class="chip" data-unignore="${id}" title="Stop ignoring node ${id}">${id} ×</button>`).join("")
    : `<span class="muted">none</span>`;
  $("btn-ignore").disabled = !transport;
}
async function setIgnore(line) {
  let res;
  try { res = await command(line, false, { accept: o => Array.isArray(o.ignored) }); } catch (e) { log(String(e.message || e), "err"); return; }
  if (!res.ok) { log(`${line}: ${res.reason}`, "err"); return; }
  st.ignored = res.ignored;
  renderIgnore();
  refresh();
}
$("btn-ignore").onclick = () => {
  const id = Number($("ignore-id").value);
  if (!Number.isInteger(id) || id < 1 || id > 254) return;
  $("ignore-id").value = "";
  setIgnore(`ignore ${id}`);
};
$("ignore-id").addEventListener("keydown", e => { if (e.key === "Enter") $("btn-ignore").click(); });
$("ignore-list").addEventListener("click", e => {
  const b = e.target.closest("[data-unignore]");
  if (b) setIgnore(`unignore ${b.dataset.unignore}`);
});
