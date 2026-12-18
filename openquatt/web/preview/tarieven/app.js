import { renderOqIcon } from "../../js/src/core/config.js";
import { contractDateInput as iso, contractDateKey, currentContract, parseContractPrice, dayBefore } from "../../js/src/core/tariff-contracts.js";
import { escapeHtml as esc } from "../../js/src/core/html.js";
import { quarterForecast, activePrice, activeTariff, sample, today, yesterday, readDate, change, through, carriers, switchWindow, historicalEditScope, reviewCosts, validCostCorrection, unpricedPeriods, previewEnergyDay, useDemoBackup } from "./model.js?v=normaal-dal-uurverbruik";
import { backupTariffArchive, loadLocalDemoBackup, previewBackupDays, renderDemoBackupPicker } from "./backup.js?v=standaard-back-up";

const storedBackup = loadLocalDemoBackup();
const showSample = new URLSearchParams(location.search).get("historie") === "voorbeeld";
const backup = showSample ? null : storedBackup;
if (backup) useDemoBackup(backup.today, backupTariffArchive(backup.records, backup.hourRecords));
renderDemoBackupPicker(backup, Boolean(storedBackup));

const key = backup ? "oq-tariffs-preview-" + backup.now : "oq-tariffs-preview-v1";
const defaults = () => backup ? { electricity: [], gas: [], using: { electricity: 0, gas: 0 }, saved: [] } : sample();
const initial = () => {
  try {
    const stored = JSON.parse(localStorage.getItem(key)) || defaults();
    return { ...stored, saved: stored.saved.filter(validCostCorrection) };
  } catch { return defaults(); }
};
let data = initial(), origin, originHost, draft, previous, revision, simulation, historyScroll = 0;
window.__OQ_TARIFF_DEMO_HISTORY__ = {
  now: backup?.now ?? iso(today)+"T12:00:00",
  day: date=>previewEnergyDay(data,date),
  ...(backup ? {
    days: () => previewBackupDays(backup, date => previewEnergyDay(data, date)),
    hours: backup.hourRecords.map((record, index) => ({ ...record, sequence: index + 1 })),
  } : {}),
  describeRate(price, locale) {
    if (locale === "en") return price ? `Calculated at ${price}` : "Calculated using the applicable rates";
    return price ? `Berekend met ${price}` : "Berekend met de geldende tarieven";
  },
};
const historyChanged = () => window.dispatchEvent(new Event("oq-tariff-demo-history"));
const modal = document.createElement("dialog");
modal.className = "tp";
modal.setAttribute("aria-labelledby","tp-title");
document.body.append(modal);
let surface = modal;
const historyTitle = "Ontbrekende prijzen en correcties";
const historyParam = "tariefbeheer";
const onHistoryPage = () => new URLSearchParams(location.search).get(historyParam) === "historie";
function historyUrl(open) {
  const url = new URL(location.href);
  if(open) url.searchParams.set(historyParam,"historie");
  else url.searchParams.delete(historyParam);
  return url.href;
}
const unit = c => c === "gas" ? "m³" : "kWh";
const name = c => c === "gas" ? "Gas" : "Stroom";
const mode = r => r.mode === "dynamic" ? "Dynamisch" : r.mode ? "Normaal/dal" : "Vast";
const num = (value,min=0,max=3) => value.toLocaleString("nl-NL",{minimumFractionDigits:min, maximumFractionDigits:max, useGrouping:false});
const money = v => "€ " + num(v/1e6,2,2);
const rate = (v,c) => "€\u00a0" + num(v/1e6,2,6) + "/" + unit(c);
const volume = (v,c) => num(v/1000) + " " + unit(c);
const date = d => new Date(iso(d)).toLocaleDateString("nl-NL",{dateStyle:"medium",timeZone:"UTC"});
const textDate = d => d ? iso(d).split("-").reverse().join("-") : "";
const range = (s,e) => e ? s === e ? date(s) : date(s) + " t/m " + date(e) : "Vanaf " + date(s);
const period = (c,r) => range(r.start,through(data[c],r));
const btn = (action,label,cls="",attrs="") => `<button type="button" class="${cls}" data-do="${action}" ${attrs}>${label}</button>`;
const tag = (s,cls="") => `<span class="state ${cls}">${s}</span>`;
const note = s => `<p class="note">${s}</p>`;
const icons = { calendar:"M4 5h16v16H4z M8 3v4m8-4v4M4 10h16", edit:"m4 16 12-12 4 4L8 20H4z M13 7l4 4", plus:"M12 5v14M5 12h14",
 next:"m9 6 6 6-6 6", back:"m15 6-6 6 6 6", close:"M6 6l12 12M6 18 18 6" };
const icon = id => `<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.85" stroke-linecap="round" stroke-linejoin="round"><path d="${icons[id]}"/></svg>`;
const priceText = (r,c) => r.mode === "dynamic" ? `Inkoopvergoeding ${rate(r.fee_micros,c)}` : r.mode ?
  `${rate(r.normal_micros,c)} normaal · ${rate(r.off_micros,c)} dal` : rate(r.price_micros,c);
function activeActions(c,row) {
  const {first,last}=switchWindow(data[c],row);
  const action=(id,symbol,label,detail)=>btn(id,icon(symbol)+`<span>${label}<small>${detail}</small></span>`,"",
    `aria-label="${label} · ${name(c)} · ${detail}"`);
  return `<div class="rate-actions">
    ${action("edit","edit","Periode bewerken","Prijs of datums aanpassen")}
    ${!last||first<=last?action("replace","calendar","Tarief wisselen","Nieuwe periode starten"):""}
  </div>`;
}

function section(c) {
  const day = simulation?.day ?? today;
  const rows = data[c], current = currentContract(rows, day);
  const price = activePrice(data, c, day, simulation?.minute);
  const active = price !== null;
  const future = rows.filter(r => r.start > day);
  const past = rows.filter(r => r.start <= day && r !== current).reverse();
  const tools = r => simulation ? "" : `<div class="actions">
    ${btn("edit",icon("edit")+"Bewerk","",`aria-label="Bewerk · ${name(c)} · ${period(c,r)}"`)}</div>`;
  const item = r => `<div class="entry" data-start="${r.start}"><div>
    <strong>${period(c,r)}</strong>
    ${r.mode === "daily" || r.mode === "nl"
      ? `<small class="dual-rates"><span>Normaal ${rate(r.normal_micros,c)}</span><span>Dal ${rate(r.off_micros,c)}</span></small>`
      : `<small>${mode(r)} · ${priceText(r,c)}</small>`}
    </div>${tools(r)}</div>`;
  return `<section class="carrier" data-carrier="${c}">
    <div class="line"><h3>${renderOqIcon(c === "gas" ? "flame" : "zap")}${name(c)}</h3>${tag(active?"In gebruik":current?"Niet in gebruik":"Geen tarief",active?"good":"wait")}</div>
    ${current ? `<div class="live" data-start="${current.start}">
      <div class="rate-info"><div class="price">${active?"€ "+num(price/1e6,2,6)+` <span>/ ${unit(c)}</span>`:"Prijs onbekend"}</div>
      <strong>${mode(current)}${current.mode || !active?" · "+priceText(current,c):""}</strong>
      <small>${period(c,current)}</small></div>
      ${simulation?"":active?activeActions(c,current):`<div class="actions">${btn("activate","Nu gebruiken","primary")}
        ${btn("edit",icon("edit")+"Periode bewerken","",`aria-label="Periode bewerken · ${name(c)}"`)}</div>`}</div>
      ` :
      `<div class="live"><p>Voor ${name(c).toLowerCase()} is de prijs onbekend.</p>${simulation?"":btn("new","Tarief instellen")}</div>`}
    ${future.length?`<h4>Gepland</h4>${future.map(item).join("")}`:""}
    ${past.length?`<details class="past"><summary>Eerdere periodes (${past.length})</summary>${past.map(item).join("")}</details>`:""}
  </section>`;
}

function gapSource(gap) {
  if (!gap.row) return "Geen tarief voor deze periode";
  if (gap.method === "dynamic-mean") return "Dynamisch · Schatting beschikbaar";
  if (gap.method === "dynamic") return "Dynamisch · Prijsgegevens ontbreken";
  if (gap.method === "spread") return "Normaal/dal · Verdeling ontbreekt";
  return mode(gap.row) + " · " + priceText(gap.row, gap.carrier);
}

function historyEntry() {
  const count=unpricedPeriods(data).length, savedCount=data.saved.length;
  const open=count?count+" "+(count===1?"periode":"periodes")+" zonder prijs":"Geen open periodes";
  const saved=savedCount?savedCount+" "+(savedCount===1?"bewaarde kostenaanpassing":"bewaarde kostenaanpassingen"):"";
  const status=count||savedCount?[open,saved].filter(Boolean).join(" · "):"Geen open periodes of kostenaanpassingen";
  return `<a class="history-entry" href="${esc(historyUrl(true))}" data-do="history-open" data-history-entry>
    <span><strong>${historyTitle}</strong><small>${status}</small></span>${icon("next")}</a>`;
}

function historyOverview() {
  const periods=unpricedPeriods(data);
  const items=periods.map(gap=>{
    const {carrier,start,end}=gap;
    const label=gap.method==="known"?"Bekijk aanvulling":
      gap.method==="dynamic"?"Tarief zelf invoeren":!gap.row&&gap.method==="unknown"?"Tarief toevoegen":"Bekijk opties";
    return `<li class="entry"><div><strong>${range(start,end)} <span class="gap-carrier">· ${name(carrier)}</span></strong>
      <small>${volume(gap.open,carrier)} zonder prijs · ${gapSource(gap)}</small></div>
      ${btn("open-gap",label,"",`data-carrier="${carrier}" data-start="${start}"
        aria-label="${label} · ${name(carrier)} · ${range(start,end)}"`)}</li>`;
  }).join("");
  const corrections=data.saved.map((item,index)=>{
    const label=item.replacements?.length?"Herberekening":"Aanvulling";
    const estimate=item.additions?.some(line=>line.estimate)?" · Inclusief schatting":"";
    return `<li class="entry"><div><strong>${titleOf(item)}</strong>
      <small>${label} · ${money(item.change??item.extra)}${estimate}</small></div>
      ${btn("view","Bekijk correctie","",`data-index="${index}" aria-label="Bekijk correctie · ${titleOf(item)}"`)}</li>`;
  }).reverse().join("");
  return `<div class="history-overview">
    <a class="history-back" href="${esc(historyUrl(false))}" data-do="history-exit">${icon("back")}Tarieven en kosten</a>
    <h2 tabindex="-1" data-focus-target>${historyTitle}</h2>
    <p class="history-caption">Dit overzicht gaat over alle afgesloten meetdagen.</p>
    <div role="status" class="history-status"></div>
    <div class="history-columns">
      <section class="history-panel" aria-labelledby="tp-gaps"><h3 id="tp-gaps">Verbruik zonder prijs</h3>
        <p class="history-panel-copy">Gemeten stroom of gas waarvoor nog kosten ontbreken. Ontbreekt het tarief ook? Voeg het dan toe voor die periode. Met een vast tarief kan Verbruik de ontbrekende kosten direct berekenen.</p>
        ${items?`<ul class="gap-list">${items}</ul>`:"<p>Geen gemeten verbruik zonder prijs gevonden.</p>"}</section>
      <section class="history-panel" aria-labelledby="tp-corrections"><h3 id="tp-corrections">Bewaarde kostenaanpassingen</h3>
        <p class="history-panel-copy">Bevestigde aanvullingen en herberekeningen die je hier kunt terugdraaien. Toegevoegde tarieven staan bij <strong>Eerdere periodes</strong>.</p>
        ${corrections?`<ul class="gap-list">${corrections}</ul>`:"<p>Nog geen kostenaanpassingen opgeslagen.</p>"}</section>
    </div>
  </div><section class="history-detail" aria-labelledby="tp-title" hidden></section>`;
}

function returnToHistory({message="", gap, index, restore=false}={}) {
  previous=null;
  surface=modal;
  const host=document.querySelector("oq-tariffs");
  if(!host) return;
  render(host);
  host.querySelector(".history-status").textContent=message;
  const selected=gap?host.querySelector(`[data-do="open-gap"][data-carrier="${gap.carrier}"][data-start="${gap.start}"]`):
    index!=null?host.querySelector(`[data-do="view"][data-index="${index}"]`):null;
  const target=selected||host.querySelector("[data-focus-target]");
  target?.focus({preventScroll:true});
  if(restore) window.scrollTo(0,historyScroll);
  else target?.scrollIntoView({block:"nearest"});
}

function navigateHistory(open) {
  history.pushState(history.state,"",historyUrl(open));
  historyScroll=0;
  surface=modal;
  previous=null;
  const host=document.querySelector("oq-tariffs");
  if(!host) return;
  render(host);
  const target=host.querySelector(open?"[data-focus-target]":"[data-history-entry]");
  target?.focus();
}

window.addEventListener("popstate",()=>{
  surface=modal;
  previous=null;
  const host=document.querySelector("oq-tariffs");
  if(host) render(host);
});

function render(host) {
  host.classList.add("tp");
  const historyView=onHistoryPage();
  const activeField=surface!==modal&&surface.contains(document.activeElement)?document.activeElement:null;
  host.innerHTML = historyView ? historyOverview() :
    `<div class="bar"><div><h2 tabindex="-1" data-focus-target>Tarieven</h2>
      <small>${simulation?`Wisseltest · ${date(simulation.day)} om ${simulation.minute ? "23.59" : "00.00"} uur`:backup?"Demo · Energieback-up van "+date(today):"Demo · 15 dec 2026 om 12.00 uur"}</small></div>
      <div class="actions">${simulation?
        btn("simulation-open","Ander testmoment")+btn("simulation-end","Terug naar de demodatum","primary"):
        btn("new",icon("plus")+"Tarief toevoegen","primary")}</div></div>
      <div role="status"></div><div class="carriers">${carriers.map(section).join("")}</div>
      ${simulation?"":historyEntry()}
      <div class="forecast"></div>
      <div class="bar bottom"><small>${backup ? "Historie uit je back-up" : "Voorbeeldgegevens"} · Wijzigingen blijven in deze browser.</small>
      ${simulation?"":`<div class="actions">${switchDates().length?btn("simulation-open","Wissel simuleren","link"):""}${backup ? "" : btn("reset","Demo herstellen","link")}</div>`}</div>`;
  host.onclick = handle;
  if(historyView&&surface!==modal) {
    host.querySelector(".history-detail").replaceWith(surface);
    host.querySelector(".history-overview").hidden=true;
    activeField?.focus({preventScroll:true});
  }
  const container = host.querySelector(".forecast");
  const forecast = container && quarterForecast(data, simulation?.day, simulation?.minute);
  if (forecast) {
    const chart = document.createElement("oq-quarter-chart");
    container.append(chart);
    chart.forecast = forecast;
  }
}
customElements.define("oq-tariffs",class extends HTMLElement {
  connectedCallback(){ render(this); }
});
function show(title,content,actions,kicker="Tarieven") {
  const inline=onHistoryPage()?document.querySelector("oq-tariffs .history-detail"):null;
  surface=inline||modal;
  if(inline) {
    inline.hidden=false;
    inline.previousElementSibling.hidden=true;
    inline.oninput=handleInput;
    inline.onchange=handleChange;
  } else modal.classList.toggle("dark",!!document.querySelector(".tp[data-theme=dark]"));
  surface.innerHTML=`<div class="head"><div><small>${inline?historyTitle:kicker}</small><h2 id="tp-title" tabindex="-1">${title}</h2></div>
    ${inline?"":btn("close",icon("close"),"close",'aria-label="Venster sluiten"')}</div>
    <div class="inside">${content}</div><div role="alert"></div><footer>${actions}</footer>`;
  if(!inline&&!modal.open) modal.showModal();
  surface.querySelector("h2").focus();
  surface.querySelector(".inside").scrollTop=0;
}

function close() {
  if(surface!==modal) return returnToHistory({restore:true});
  modal.close();
  (origin?.isConnected?origin:originHost?.querySelector("[data-focus-target]"))?.focus();
}
function persist(next, message, keepOpen=false) {
  if (revision !== localStorage.getItem(key)) throw Error("De demo is gewijzigd. Sluit dit venster en laad de pagina opnieuw.");
  localStorage.setItem(key,JSON.stringify(next));
  data=next;
  revision=localStorage.getItem(key);
  if (!keepOpen) modal.close();
  document.querySelectorAll("oq-tariffs").forEach(host=>{
    const expanded=[...host.querySelectorAll(".past[open]")].map(el=>el.closest("[data-carrier]").dataset.carrier);
    render(host);
    for(const carrier of expanded) {
      const details=host.querySelector(`.carrier[data-carrier="${carrier}"] .past`);
      if(details) details.open=true;
    }
    const status=host.querySelector('[role="status"]');
    if(status) status.textContent=message;
  });
  historyChanged();
  const start=origin?.closest(".entry[data-start]")?.dataset.start;
  const carrier=origin?.closest(".carrier")?.dataset.carrier;
  if(start && carrier)
    origin=originHost?.querySelector(`.carrier[data-carrier="${carrier}"] .entry[data-start="${start}"] button[data-do=edit]`) || origin;
  if(!keepOpen) (origin?.isConnected ? origin : originHost?.querySelector("[data-focus-target]"))?.focus();
}
window.addEventListener("storage",e=>{
  if(e.key!==key) return;
  data=initial();
  document.querySelectorAll("oq-tariffs").forEach(render);
  historyChanged();
});
const field = (label,id,value="",hint="0,00") => `<label>${label}<input name="${id}" inputmode="${hint==="dd-mm-jjjj"?"numeric":"decimal"}" autocomplete="off" placeholder="${hint}" value="${esc(value)}"></label>`;
const dateField = (label,id) => `<div class="date">${field(label,id,draft[id],"dd-mm-jjjj")}
  ${btn("calendar",icon("calendar"),"calendar",`aria-label="Kalender · ${label}"`)}
  <input type="date" tabindex="-1" aria-hidden="true" value="${iso(readDate(draft[id]))}"></div>`;
const dates = (end,from="Vanaf") => `<div class="pair">${dateField(from,"start")}${dateField(end,"end")}</div>`;
const options = (label,id,values) => `<label>${label}<select name="${id}">${values.map(([k,v])=>`<option value="${k}" ${draft[id]===k?"selected":""}>${v}</option>`).join("")}</select></label>`;
const check = (id,label) => `<label class="check"><input type="checkbox" name="${id}" ${draft[id]?"checked":""}>${label}</label>`;
function read() {
  surface.querySelectorAll("[name]:not([type=radio]),[type=radio]:checked").forEach(el=>{draft[el.name]=el.type==="checkbox"?el.checked:el.value;});
}
function amount(id,fee=false) {
  const v=parseContractPrice(draft[id]);
  if(v===null || (fee && v<0)) throw Error(fee?"Vul een positieve vergoeding of 0 in.":"Vul een tarief in, bijvoorbeeld 0,27. Gebruik maximaal zes decimalen.");
  return v;
}
function bounds() {
  const start=readDate(draft.start), end=readDate(draft.end);
  if(!start || (draft.end.trim() && !end) || (end && end<start)) throw Error("Controleer de datums. Gebruik bijvoorbeeld 15-12-2026.");
  return {start,end};
}

const choices = carriers.map(c=>[c,name(c)]);
const selected = () => draft.carrier==="both" ? carriers : [draft.carrier];
function edit(c,r,replace=false,gap=null) {
  draft={carrier:c,original:replace?null:r,replace,source:replace?r:null,gap,
    start:textDate(gap?.start||(replace?switchWindow(data[c],r).first:r?.start||today)),
    end:textDate(gap?.end||r?.through)};
  for(const id of carriers){
    const row=id===c?r:null;
    const value = p => p==null?"":num(p/1e6,2,6);
    draft[id]=row?.mode||"fixed";
    draft[id+"price"]=value(row?.price_micros ?? row?.normal_micros);
    draft[id+"fee"]=value(row?.fee_micros);
    draft[id+"off"]=value(row?.off_micros);
    draft[id+"from"]=String(row?.off_start??23);
    draft[id+"to"]=String(row?.off_end??7);
  }
  editor();
}
function product(c) {
  const hourChoices=Array.from({length:24},(_,i)=>[String(i),String(i).padStart(2,"0")+".00"]);
  const dual=c==="electricity"&&!draft.gap?[["daily","Normaal/dal · dagelijks"],["nl","Normaal/dal · NL"]]:[];
  const type=options("Tarieftype",c,[["fixed","Vast"],...dual,...(draft.gap?[]:[["dynamic","Dynamisch"]])]);
  const input=(key,label)=>field(label+" (€/"+unit(c)+")",c+key,draft[c+key]);
  const fee = `<div class="price-field"><label><span>Inkoopvergoeding incl. btw</span>
      <span class="input-with-unit"><input name="${c}fee" inputmode="decimal" autocomplete="off" placeholder="0,00"
        value="${esc(draft[c+"fee"])}" aria-describedby="${c}-fee-help"><span>€/${unit(c)}</span></span></label>
      <small id="${c}-fee-help">Deze vergoeding komt boven op de marktprijs.</small></div>`;
  return `<fieldset><legend>${draft.carrier==="both"?name(c)+"tarief":"Tarief"}</legend><div class="pair">${type}
    ${draft[c]==="dynamic"?fee:draft[c]==="fixed"?input("price","All-in tarief"):
      `<div class="pair">${input("price","Normaal")}${input("off","Dal")}</div>`}</div>
    ${draft[c]!=="fixed"&&draft[c]!=="dynamic"?`<div class="pair">${options("Dal vanaf",c+"from",hourChoices)}${options("Dal tot",c+"to",hourChoices)}</div>${draft[c]==="nl"?note("In het weekend en op de Nederlandse tarieffeestdagen geldt de hele dag het daltarief."):""}`:""}
    </fieldset>`;
}
const isActive = () => draft.original && data.using[draft.carrier]===draft.original.start;
function editor() {
  const {carrier,original,replace}=draft;
  previous=draft.gap?()=>returnToHistory({gap:draft.gap,restore:true}):null;
  const optionsOpen=surface.querySelector(".edit-options")?.open;
  show(replace?"Tarief wisselen":original?"Periode bewerken":"Tarief toevoegen",
    `${!original&&!replace&&!draft.gap?options("Voor", "carrier",[...choices,["both","Stroom en gas"]]):""}
    ${draft.gap?`<strong>${titleOf(draft.gap)}</strong>`:""}
    ${draft.gap?"":`<fieldset class="tariff-dates"><legend>Periode</legend>
      ${dates("Tot en met (optioneel)",replace?"Wisseldatum":"Vanaf")}
      <p id="tariff-date-error" class="date-error" aria-live="polite"></p>
    </fieldset>`}
    ${selected().map(product).join("")}
    <div id="timing" aria-live="polite"></div>
    ${original?`<details class="edit-options" ${optionsOpen?"open":""}><summary>Meer opties</summary>
      <div class="actions">${isActive() && original.start<today?btn("stop","Tarief beëindigen"):""}${btn("remove",original.start>today?"Wissel annuleren":"Tarief verwijderen","danger")}</div></details>`:""}`,
    '<div class="actions"></div>',original||replace?"Tarieven · "+name(carrier):"Tarieven");
  timing();
}
function rateRow(c,start,end) {
  const row={start,through:end};
  if(draft[c]==="fixed") row.price_micros=amount(c+"price");
  else if(draft[c]==="dynamic") Object.assign(row,{mode:"dynamic",fee_micros:amount(c+"fee",true)});
  else {
    if(draft[c+"from"]===draft[c+"to"]) throw Error("Kies verschillende begin- en einduren voor dal.");
    Object.assign(row,{mode:draft[c],normal_micros:amount(c+"price"),off_micros:amount(c+"off"),
      off_start:+draft[c+"from"],off_end:+draft[c+"to"]});
  }
  return row;
}
function switchSummary(start,end) {
  const carrier=draft.carrier, old=draft.source;
  let next;
  try { next=change(data,[{carrier,row:rateRow(carrier,start,end)}],"replace"); }
  catch(e) { return {error:e.message}; }
  const nextRow=currentContract(next[carrier],start);
  const entry=(label,when,row)=>`<div><small>${label}</small><strong>${when}</strong>
    <small>${mode(row)} · ${priceText(row,carrier)}</small></div>`;
  return {markup:`<div class="pair switch-summary">
    ${entry("Huidig tarief",start===today?"Tot bevestiging":"Tot en met "+date(dayBefore(start)),old)}
    ${entry("Nieuw tarief",start===today?"Vanaf bevestiging":date(start)+" om 00.00 uur",nextRow)}
  </div>`};
}
function activationText(start) {
  return `De nieuwe prijs geldt vanaf ${date(start)} om 00.00 uur (Nederlandse tijd).`;
}
function timing() {
  const start=readDate(draft.start),end=readDate(draft.end);
  const planned=start>today, current=start && !planned && (!end||end>=today);
  const active=isActive(), replace=draft.replace;
  const panel=surface.querySelector("#timing"), actions=surface.querySelector("footer .actions");
  let dateError="", invalidField="";
  if (!start) {
    dateError="Vul de ingangsdatum in als dd-mm-jjjj.";
    invalidField="start";
  } else if (draft.end.trim() && (!end || end<start)) {
    dateError=end?"Kies een einddatum op of na de ingangsdatum.":"Vul de einddatum in als dd-mm-jjjj.";
    invalidField="end";
  } else if (replace) {
    const {first,last}=switchWindow(data[draft.carrier],draft.source);
    if(start<first || (last&&start>last)) {
      dateError=last?`Je kunt wisselen ${first===last?"op":"van"} ${range(first,last)}.`:
        `Je kunt wisselen vanaf ${date(first)}.`;
      invalidField="start";
    }
  }
  const dateFeedback=surface.querySelector("#tariff-date-error");
  if(dateFeedback) dateFeedback.textContent=dateError;
  for (const input of surface.querySelectorAll(".tariff-dates input[name]")) {
    if (input.name===invalidField) {
      input.setAttribute("aria-invalid","true");
      input.setAttribute("aria-describedby","tariff-date-error");
    } else {
      input.removeAttribute("aria-invalid");
      input.removeAttribute("aria-describedby");
    }
  }
  const conflicting=current && !draft.original && !replace &&
    selected().some(carrier=>activeTariff(data,carrier));
  const result=replace&&!dateError?switchSummary(start,end):{};
  const footer=draft.gap?btn("back","Terug naar periodes"):btn("close","Annuleren");
  const saveLabel=draft.gap?"Tarief opslaan":replace?(planned?"Wissel inplannen":"Nu wisselen"):
    active?"Wijzigingen opslaan":planned?"Tarief inplannen":"Opslaan";
  if (dateError || result.error || conflicting) {
    const message=result.error || (conflicting ? "Er is al een tarief in gebruik. Kies Tarief wisselen op de tariefkaart of kies een latere ingangsdatum." : "");
    panel.innerHTML=message?`<p class="date-error">${esc(message)}</p>`:"";
    actions.innerHTML=footer+btn("store",saveLabel,"primary","disabled");
    return;
  }
  const startMessage=replace?"":active&&!current?"Opslaan stopt het huidige tarief. De prijs is daarna onbekend.":
    planned?activationText(start):current?"De nieuwe prijs geldt zodra je opslaat.":"";
  const gapHelp=draft[draft.carrier]==="fixed"?"Met dit vaste tarief berekent Verbruik de ontbrekende kosten direct.":
    "Na het opslaan kun je de kosten bekijken en de aanvulling bevestigen.";
  panel.innerHTML=`${result.markup??""}<div class="edit-effect">
    ${startMessage?`<p>${startMessage}</p>`:""}
    <small>${draft.gap?gapHelp:"Geboekte kosten en eerdere aanvullingen blijven staan."}</small>
  </div>`;
  actions.innerHTML=footer+
    (replace?btn("replace-save",saveLabel,"primary"):
     current?btn("use",saveLabel,"primary"):
       btn(active?"stop-save":"store",active?"Opslaan en stoppen":saveLabel,"primary"));
}
function saveEdit(action){
  const {start,end}=bounds();
  const updates=selected().map(c=>({carrier:c,original:draft.original?.start,row:rateRow(c,start,end)}));
  const next=change(data,updates,action);
  const carrier=draft.carrier, original=draft.original, gap=draft.gap;
  const previousEnd=original && through(data[carrier],original);
  const wasHistorical=previousEnd && previousEnd<today;
  const updated=wasHistorical && next[carrier].find(row=>row.start===start);
  const scope=updated && historicalEditScope(data,next,carrier,updated);
  persist(next,start>today ? activationText(start) : action==="replace" ? "Je gebruikt nu het nieuwe tarief." :
    action==="use"?"Tarief in gebruik.":"Tarief opgeslagen.",Boolean(scope||gap));
  if(scope) {
    draft={scope};
    return offerReview();
  }
  if(gap) return openGap(carrier,gap.start,true);
}
function remove(stop) {
  const {carrier:c,original:r}=draft;
  previous=editor;
  const planned = r.start > today;
  const prev = data[c][data[c].indexOf(r) - 1];
  show(stop?"Tarief beëindigen?":planned?"Gepland tarief annuleren?":"Tarief verwijderen?",
    `<strong>${name(c)} · ${priceText(r,c)}</strong><small>${period(c,r)}</small>
    ${isActive()?note("De prijs wordt onbekend. Nieuwe kosten voor "+name(c).toLowerCase()+" en de economische keuze zijn dan niet beschikbaar. Kies Tarief wisselen om een nieuwe periode te starten."):""}
    ${planned && prev && (!prev.through || prev.through >= r.start)?note("Het vorige tarief loopt dan langer door."):""}
    ${stop?note("De periode blijft tot en met gisteren zichtbaar."):""}
    <p>Geboekte kosten en bewaarde aanvullingen blijven staan.</p>`,
    btn("back","Terug")+btn(stop?"end":"delete",stop?"Nu beëindigen":isActive()?"Verwijderen en stoppen":planned?"Wissel annuleren":"Verwijderen","destructive"));
}

const goBack = () => previous?previous():close();
const amountLine=(title,detail,value,cls="")=>`<div class="line result ${cls}"><div><strong>${title}</strong>${detail?`<small>${detail}</small>`:""}</div><b>${value}</b></div>`;
const titleOf = p => name(p.carrier)+" · "+range(p.start,p.end);

function offerReview() {
  previous=null;
  show("Tarief opgeslagen", `<p>Wil je bekijken wat het gewijzigde tarief doet met de kosten?</p>
    <strong>${titleOf(draft.scope)}</strong><small>${draft.scope.dates.length} meetdagen</small>`,btn("close","Klaar")+btn("review-edit","Bekijk gevolgen","primary"));
}

function openGap(carrier,start,tariffSaved=false) {
  const gap=unpricedPeriods(data).find(period=>period.carrier===carrier && period.start===start);
  if(!gap) return returnToHistory({message:tariffSaved?
    "Tarief opgeslagen bij Eerdere periodes. De berekende kosten tellen mee in Verbruik.":""});
  if(!gap.row && gap.method==="unknown") return edit(carrier,null,false,gap);
  draft={scope:gap,manual:gap.method==="dynamic",manualRate:"",tariffSaved};
  return review();
}

function priceDetails(result) {
  const { carrier }=result;
  const lines=[
    ...result.additions.map(line=>({ ...line, units:line.open, label:"Aanvulling" })),
    ...(result.replacements ?? []).map(line=>({ ...line, units:line.volume, label:"Herberekend" }))
  ].sort((a,b)=>a.date-b.date);
  if(!lines.length) return "";
  return `<details><summary>Gebruikte prijs per dag</summary>${lines.map(line=>{
    const source=line.price===undefined && line.row ? priceText(line.row,carrier) : line.price===undefined ? "" : rate(line.price,carrier);
    const measured = line.measuredOff === undefined ? "" :
      volume(line.measuredNormal,carrier)+" normaal, "+volume(line.measuredOff,carrier)+" dal";
    return amountLine(date(line.date),[line.label,measured||volume(line.units,carrier),source,line.reason,line.estimate?"Geschat":""].filter(Boolean).join(" · "),
      money(line.amount));
  }).join("")}</details>`;
}

function review() {
  const scope=draft.scope, editing=Boolean(scope.dates);
  const manualPrice = draft.manual && draft.manualRate.trim() ? parseContractPrice(draft.manualRate) : null;
  const result=reviewCosts(data,scope,{reprice:draft.reprice,spread:draft.spread,dynamicEstimate:!draft.manual&&draft.dynamicEstimate,manualPrice});
  draft.review=result;
  previous=editing?offerReview:()=>returnToHistory({gap:scope,restore:true});
  const estimates=result.additions.some(line=>line.estimate);
  const spreadDays=result.lines.filter(line=>line.dual).length;
  const canSpread=spreadDays>0;
  const canEstimateDynamic=scope.method==="dynamic-mean" || result.lines.some(line=>line.dynamicMean);
  const hasWork=result.additions.length||result.replacements.length;
  const remaining=result.remaining>0;
  const daysLabel=count=>count+(count===1?" dag":" dagen");
  let explanation="";
  if(scope.method==="dynamic") explanation=note("De historische prijzen ontbreken. Vul het tarief van je afrekening in om dit verbruik te schatten.");
  else if(canSpread) explanation=note("Voor "+daysLabel(spreadDays)+" ontbreekt een volledige reeks uurmetingen die optelt tot het dagverbruik.");
  else if(!hasWork && !canEstimateDynamic && !draft.manual) explanation=note("De gegevens zijn onvoldoende om deze kosten te berekenen.");

  const first=result.additions[0];
  const singlePrice=first?.price!==undefined && result.additions.every(line=>line.price===first.price);
  const allVolume=!editing && singlePrice ? volume(scope.open-result.remaining,scope.carrier) : "";
  const addition=hasWork && first ? amountLine(estimates?"Geschatte aanvulling":"Aanvulling",
    allVolume?allVolume+" × "+rate(first.price,scope.carrier):"",money(result.extra),estimates?"estimate":""):"";
  const measured=result.additions.filter(line=>line.measuredOff!==undefined);
  const estimated=result.additions.filter(line=>line.estimate);
  const otherCount=result.additions.length-measured.length-estimated.length;
  const subtotal=lines=>lines.reduce((sum,line)=>sum+line.amount,0);
  const additions=measured.length ? [
    amountLine("Berekend met uurverbruik",daysLabel(measured.length),money(subtotal(measured))),
    otherCount ? amountLine("Aanvulling",daysLabel(otherCount),money(result.extra-subtotal(measured)-subtotal(estimated))) : "",
    estimated.length ? amountLine("Geschatte aanvulling",daysLabel(estimated.length),money(subtotal(estimated)),"estimate") : ""
  ].join("") : addition;
  const applied=result.replacements.length>0;
  const known=result.lines.some(line=>line.priced>0||line.prior||line.replacement);
  const includeToggle=editing && result.available.length && (result.additions.length||canSpread||canEstimateDynamic);
  show(editing?"Gevolgen voor de kosten":"Kosten aanvullen",`<div class="review-context"><strong>${titleOf(scope)}</strong>
    <small>${editing?mode(scope.row)+" · "+priceText(scope.row,scope.carrier):volume(scope.open,scope.carrier)+" zonder prijs · "+gapSource(scope)}</small></div>
    ${draft.tariffSaved?note("Het tarief staat bij Eerdere periodes. Bewaar de kostenaanpassing met Kosten aanvullen."):""}
    ${explanation}
    ${canSpread?check("spread","Schat "+daysLabel(spreadDays)+" bij gelijkmatig verbruik"):""}
    ${canEstimateDynamic&&!draft.manual?check("dynamicEstimate","Schat met de gemiddelde kwartierprijs van de meetdag")+
      btn("manual-price","Eigen tarief invoeren","link"):""}
    ${draft.manual?`<form id="tp-manual-form" class="manual-price">
      ${field("Eigen all-in tarief (€/"+unit(scope.carrier)+")","manualRate",draft.manualRate,"Bijv. 0,30")}
      <small>Inclusief belastingen, btw en inkoopvergoeding. Dit tarief geldt alleen voor het ongeprijsde verbruik in deze periode.</small>
      ${canEstimateDynamic?btn("manual-price","Daggemiddelde gebruiken","link"):""}
      </form>`:""}
    ${includeToggle?check("reprice","Bereken ook eerder geboekte kosten opnieuw"):""}
    ${editing&&hasWork?amountLine("Huidige bekende kosten","",money(result.booked+result.automatic)):""}
    ${!editing&&hasWork&&known?amountLine("Al geboekt","",money(result.booked)):""}
    ${additions}
    ${!editing&&hasWork&&(known||measured.length&&(estimated.length||otherCount))?
      amountLine(remaining?"Bekend bedrag na aanvulling":"Kosten na aanvulling","",money(result.total),"total"):""}
    ${editing&&hasWork?amountLine(remaining?"Bekend bedrag na wijziging":"Kosten na wijziging","",money(result.total),"total"):""}
    ${remaining&&hasWork?`<small>${volume(result.remaining,scope.carrier)} blijft zonder prijs.</small>`:""}
    ${hasWork?priceDetails(result):""}
    ${hasWork?`<small>${applied?"De oorspronkelijke boekingen blijven beschikbaar. Je kunt deze wijziging ongedaan maken.":
      "Eerder geboekte kosten blijven staan. Je kunt deze aanvulling ongedaan maken."}</small>`:""}`,
    btn("back",editing?"Annuleren":"Terug naar periodes")+
      (draft.manual&&!hasWork?btn("manual-preview","Bekijk aanvulling","primary"):
      hasWork?btn("save-review",applied?"Kosten aanpassen":"Kosten aanvullen","primary"):""),
    editing?"Tarieven":"Verbruik");
  const form = surface.querySelector("#tp-manual-form");
  if (form) form.onsubmit = event => {
    event.preventDefault();
    surface.querySelector('button[data-do="manual-preview"]')?.click();
  };
}

function view(i) {
  const p=data.saved[i];
  if(!p) return returnToHistory();
  previous=()=>returnToHistory({index:i,restore:true});
  show("Kostenaanpassing",`<strong>${titleOf(p)}</strong>
    ${amountLine("Verschil","",money(p.change??p.extra),"total")}
    ${p.replacements?.length?`<details><summary>Oorspronkelijk geboekte bedragen</summary>
      ${p.replacements.map(line=>amountLine(date(line.date),"",money(line.original))).join("")}</details>`:""}
    ${priceDetails(p)}`,
    btn("back","Terug naar overzicht")+btn("undo","Correctie terugdraaien","danger",`data-index="${i}"`),"Verbruik");
}

function switchDates() {
  const planned = carriers.flatMap(carrier => data[carrier].map(row => row.start).filter(day => day > today));
  return [...new Set(planned)].sort((a, b) => a - b);
}

function showSwitchTest() {
  const planned = switchDates();
  if (!planned.length) return;
  draft = { switchDate: String(planned.includes(simulation?.start) ? simulation.start : planned[0]) };
  show("Tariefwissel simuleren",
    options("Ingangsdatum", "switchDate", planned.map(day => [String(day), date(day)]))+
    note("Bekijk de tarieven rond middernacht met voorbeeldprijzen."),
    btn("close","Annuleren")+btn("simulation-before","Vlak vóór de wissel")+btn("simulation-after","Op de ingangsdatum","primary"),"Demo · Voorbeeldgegevens");
}

function renderSwitchTest() {
  close();
  const host = document.querySelector("oq-tariffs");
  if (!host) return;
  render(host);
  host.querySelector("h2").setAttribute("tabindex","-1");
  host.querySelector("h2").focus();
}

function handle(event) {
  const b=event.target.closest("[data-do]");
  if (!b || (b.tagName==="A" && (event.metaKey||event.ctrlKey||event.shiftKey||event.altKey))) return;
  event.preventDefault();
  const action=b.dataset.do;
  if (!modal.open && surface===modal) {
    origin=b;
    originHost=event.currentTarget;
    previous=null;
    revision=localStorage.getItem(key);
    if(JSON.stringify(data)!==JSON.stringify(initial())) {
      data=initial();
      render(event.currentTarget);
      return;
    }
  } else read();
  if((action==="open-gap"||action==="view")&&surface===modal) historyScroll=window.scrollY;
  const c=b.closest("[data-carrier]")?.dataset.carrier||"electricity";
  const r=data[c].find(row=>row.start===Number(b.closest("[data-start]")?.dataset.start));
  const index=Number(b.dataset.index);
  try {
    switch(action) {
      case "simulation-open": return showSwitchTest();
      case "simulation-before":
      case "simulation-after": {
        const start = Number(draft.switchDate);
        if (!switchDates().includes(start)) throw Error("Dit geplande tarief is gewijzigd.");
        const before = action === "simulation-before";
        simulation = { start, day: before ? dayBefore(start) : start, minute: before ? 1439 : 0 };
        return renderSwitchTest();
      }
      case "simulation-end":
        simulation = null;
        return renderSwitchTest();
      case "new": return edit(c);
      case "replace": return edit(c,r,true);
      case "activate":
      case "edit": return edit(c,r);
      case "calendar": {
        const input=b.parentElement.querySelector('[type="date"]');
        input.value=iso(readDate(b.previousElementSibling.querySelector("input").value)||today);
        return input.showPicker?input.showPicker():input.focus();
      }
      case "store":
      case "use": return saveEdit(action);
      case "replace-save": return saveEdit("replace");
      case "stop-save": return saveEdit("stop");
      case "stop": return remove(true);
      case "remove": return remove(false);
      case "end":
      case "delete": {
        const row=action==="end"?{...draft.original,through:yesterday}:null;
        persist(change(data,[{carrier:draft.carrier,original:draft.original.start,row}],"stop"),
          row?"Tarief beëindigd.":draft.original.start>today?"Wissel geannuleerd.":"Tarief verwijderd.");
        break;
      }
      case "history-open": return navigateHistory(true);
      case "history-exit": return navigateHistory(false);
      case "open-gap": return openGap(c,Number(b.dataset.start));
      case "review-edit": {
        const result=reviewCosts(data,draft.scope);
        draft.reprice=!result.additions.length&&!result.lines.some(line=>line.dual||line.dynamicMean)&&result.available.length>0;
        return review();
      }
      case "manual-price":
        draft.manual = !draft.manual;
        draft.dynamicEstimate = false;
        review();
        surface.querySelector('[name="manualRate"]')?.focus();
        return;
      case "manual-preview":
        amount("manualRate");
        return review();
      case "save-review": {
        const p=draft.review;
        if(!p?.additions.length&&!p?.replacements.length) return;
        if(!validCostCorrection(p) || !Number.isFinite(p.total)) throw Error("Dit bedrag kon niet worden berekend. Er is niets opgeslagen.");
        if(draft.manual && parseContractPrice(draft.manualRate)!==p.additions[0]?.price) return review();
        const {carrier,start,end,extra,change,additions,replacements}=p;
        const fromGap=!draft.scope.dates;
        const message=replacements.length?"Kosten aangepast.":"Kosten aangevuld.";
        const next={...data,saved:[...data.saved,{carrier,start,end,extra,change,additions,replacements}]};
        persist(next,message,fromGap);
        if(fromGap) {
          return returnToHistory({message,index:next.saved.length-1});
        }
        break;
      }
      case "view": return view(index);
      case "undo":
        previous=()=>view(index);
        return show("Kostenaanpassing ongedaan maken?",`<strong>${titleOf(data.saved[index])}</strong>
          <p>De bedragen worden opnieuw bepaald zonder deze aanpassing.</p>`,
          btn("back","Annuleren")+btn("undo-confirm","Correctie terugdraaien","destructive",`data-index="${index}"`),"Verbruik");
      case "undo-confirm": {
        const correction=data.saved[index];
        const next={...data,saved:data.saved.filter((_,i)=>i!==index)};
        const message="Correctie teruggedraaid.";
        persist(next,message,true);
        const gap=unpricedPeriods(next).find(period=>period.carrier===correction.carrier&&period.start<=correction.end&&
          period.end>=correction.start);
        return returnToHistory({message,gap});
      }
      case "reset": return show("Demo herstellen?","Je lokale wijzigingen en aanvullingen vervallen. De voorbeeldtarieven komen terug.",btn("close","Annuleren")+btn("reset-confirm","Herstellen","destructive"));
      case "reset-confirm": return persist(sample(),"Voorbeeldgegevens hersteld.");
      case "back": return goBack();
      case "close": return close();
    }
  }catch(e){
    surface.querySelector('[role="alert"]').textContent=e.message;
  }
}
modal.onclick=handle;
modal.oncancel=e=>{e.preventDefault();goBack();};
function handleInput(e) {
  surface.querySelector('[role="alert"]').textContent="";
  if(e.target.type==="date") {
    const text=e.target.closest(".date").querySelector("[name]");
    text.value=textDate(contractDateKey(e.target.value));
    text.focus();
  }
  read();
  if(e.target.name==="manualRate"&&surface.querySelector('[data-do="save-review"]')) {
    const button=surface.querySelector('[data-do="save-review"]');
    button.dataset.do="manual-preview";
    button.textContent="Bekijk aanvulling";
  }
  if(e.target.closest(".date")){
    if(surface.querySelector("#timing")) timing();
  } else if(draft.replace && surface.querySelector("#timing")) {
    timing();
  }
}
function handleChange(e) {
  if(e.target.name==="switchDate") return;
  if(e.target.type==="checkbox" && draft.review) {
    read();
    review();
    surface.querySelector(`[name="${e.target.name}"]`)?.focus();
    return;
  }
  if(e.target.tagName!=="SELECT") return;
  read();
  editor();
  surface.querySelector(`[name="${e.target.name}"]`)?.focus();
}
modal.oninput=handleInput;
modal.onchange=handleChange;
