"use strict";
const $ = id => document.getElementById(id);
let selected = "", currentState = null;
function text(id, value) { $(id).textContent = value; }
function chart(run) {
  const svg = $("chart"), ns = "http://www.w3.org/2000/svg";
  svg.replaceChildren();
  function add(type, attrs, label) {
    const el = document.createElementNS(ns, type);
    for (const [k,v] of Object.entries(attrs)) el.setAttribute(k, v);
    if (label !== undefined) el.textContent = label;
    svg.append(el); return el;
  }
  for (const percent of [0, 50, 100]) {
    const y = 155 - percent * 1.3;
    add("line", {x1:32,y1:y,x2:790,y2:y,stroke:"#e5ebe0","stroke-dasharray":"3 5"});
    add("text", {x:0,y:y+4,fill:"#85917e","font-size":10}, String(percent));
  }
  const records = run ? run.recent.filter(r => r.packet.sensor !== null) : [];
  if (!records.length) { text("chart-note", "No measured samples yet"); return; }
  const first = records[0].received_host_ns, last = records[records.length-1].received_host_ns;
  const span = Math.max(1, last-first);
  const points = records.map(r => [32+(r.received_host_ns-first)/span*758,155-r.packet.sensor.moisture_bp/100*1.3]);
  add("polyline", {points:points.map(p=>p.join(",")).join(" "),fill:"none",stroke:"#398064","stroke-width":2.5,"stroke-linejoin":"round"});
  const p = points[points.length-1]; add("circle",{cx:p[0],cy:p[1],r:4,fill:"#398064"});
  text("chart-note", `${records.length} received samples · ${(span/1e9).toFixed(1)} s host receipt window · cached values may repeat`);
}
function render(state) {
  currentState = state;
  const existing = new Set([...$("run").options].map(o=>o.value));
  for (const run of state.runs) if (!existing.has(run.run_id)) {
    const o = document.createElement("option"); o.value=run.run_id; o.textContent=run.run_id; $("run").append(o);
  }
  if (!selected && state.runs.length) selected=state.runs[state.runs.length-1].run_id;
  $("run").value=selected;
  const run = state.runs.find(r=>r.run_id===selected), p=run?.packet, s=p?.sensor, pump=p?.pump;
  const status=run?.connection || "AWAITING FEED";
  text("feed", state.feed_mode==="REPLAY" ? "REPLAY" : status);
  $("feed").className="badge "+(status==="LIVE" ? "live":"warn");
  text("receipt", run ? `Last received ${run.host_receipt_age_s.toFixed(1)} s ago` : "No packets received");
  text("mode", p?.mode || "—"); text("source",run?.source_label || "SOURCE UNKNOWN");
  const component=run?.source_label==="COMPONENT_TEST";
  const warning=status!=="LIVE" || run?.sensor_stale || component;
  $("notice").className="notice"+(warning?" warning":"");
  text("notice", !run ? "Waiting for validated QNX telemetry. Unavailable measurements remain unknown." :
    `${state.feed_mode} · ${component ? "Scripted component-test inputs; full sensor/control integration is pending. " : "Application-reported data. "}`+
    `${status==="DISCONNECTED" ? "Feed disconnected: values below are last reported. " : ""}`+
    `${status==="BROKER_UNAVAILABLE" ? "Broker unavailable: snapshot data is unknown. " : ""}`+
    `${run.sensor_stale ? "Moisture is stale or unavailable." : "Moisture was fresh at the QNX packet timestamp."}`);
  text("moisture",s ? `${(s.moisture_bp/100).toFixed(1)}%`:"—");
  text("temperature",s ? `${(s.temp_centi/100).toFixed(1)}°C`:"—");
  text("humidity",s ? `${(s.humidity_bp/100).toFixed(1)}%`:"—");
  text("freshness",run ? `${run.sensor_stale?"STALE / UNKNOWN":"FRESH AT REPORT"}${run.sensor_age_ms===null?"":` · ${(run.sensor_age_ms/1000).toFixed(2)} s QNX age`}`:"Unknown freshness");
  text("pump",pump ? ["OFF","ON","OFF · LATCHED"][pump.state]:"UNKNOWN");
  text("reason",pump ? `Reported reason: ${["boot","dry","wet","stale","IPC failure","recovered","shutdown"][pump.reason]}`:"No reported state");
  text("received",run?.received ?? 0); text("gaps",run?.sequence_gaps ?? 0);
  text("order",`${run?.duplicates??0} / ${run?.out_of_order??0}`);
  text("timeouts",p?.metrics.ipc_timeouts ?? "Unknown"); text("misses",p?.metrics.deadline_misses ?? "Unknown");
  text("invalid",state.receiver.invalid); text("transport",state.transport);
  chart(run);
  text("details",p ? JSON.stringify({...p, packet_seq:run.packet_seq_text,qnx_mono_ns:run.qnx_mono_ns_text},null,2):"No received packet.");
  const body=$("comparison"); body.replaceChildren();
  const rows=state.comparison?.summary || [];
  if (!rows.length) { const tr=document.createElement("tr"),td=document.createElement("td");td.colSpan=6;td.textContent="No comparison evidence loaded";tr.append(td);body.append(tr); }
  for (const row of rows) {
    const tr=document.createElement("tr");
    for (const value of [row.mode,row.protocol,row.trials,`${row.median_ipc_ms.toFixed(3)} ms`,`${row.max_ipc_ms.toFixed(3)} ms`,row.verdict]) {
      const td=document.createElement("td");td.textContent=String(value);tr.append(td);
    } body.append(tr);
  }
  const a=state.analysis;
  text("analysis-status",`${a.status}${a.actual_model?" · "+a.actual_model:""}${a.review_status?" · "+a.review_status:""}${a.run_id?" · Analysis of "+a.run_id:""}`);
  text("analysis",a.interpretation ? JSON.stringify({interpretation:a.interpretation,review_flags:a.issues},null,2) : a.raw_text || (a.error ? `${a.error}: no model output substituted.` : "No model output yet."));
  $("analyze").disabled=!run || a.status==="RUNNING";
}
$("run").addEventListener("change",()=>{selected=$("run").value;if(currentState)render(currentState);});
$("analyze").addEventListener("click",async()=>{
  $("analyze").disabled=true;text("analysis-status","Requesting recorded-evidence analysis…");
  try { const r=await fetch("/api/analyze",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({run_id:selected})});if(!r.ok)throw Error("Analysis request failed"); }
  catch(e){text("analysis-status",e.message);}
});
async function refresh(){
  try{const r=await fetch("/api/state",{cache:"no-store"});if(!r.ok)throw Error("HTTP error");render(await r.json());}
  catch(_){text("feed","HOST DISCONNECTED");$("feed").className="badge warn";text("notice","Cannot reach the local receiver. Displayed values are last reported.");}
  finally{setTimeout(refresh,500);}
}refresh();
