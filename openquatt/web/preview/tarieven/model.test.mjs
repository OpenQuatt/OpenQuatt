import test from "node:test";
import assert from "node:assert/strict";
import { quarterForecast, marketNow, calculate, sample, change, switchWindow, slots, readDate, today, activePrice, through, historicalEditScope, reviewCosts, validCostCorrection, unpricedPeriods, previewEnergyDay } from "./model.js";
import { backupTariffArchive } from "./backup.js";

const one = (opts={}, data=sample(), day=20261214) =>
  calculate(data,{carrier:"electricity",start:day,end:day,...opts});
const fixed14 = price => change(sample(), [{
  carrier: "electricity", original: 20261212, row: { start: 20261212, through: 20261231, price_micros: price }
}], "use");

test("gedeeltelijk geboekt, aanvullen, herhalen en intrekken",()=>{
  const data=fixed14(300000);
  const original=one({},data);
  assert.equal(original.booked,1440000);
  assert.equal(original.additions[0].open,4000);
  const p=one({},data);
  assert.equal(p.total,2640000);
  assert.equal(p.extra,1200000);
  assert.ok(!p.additions[0].estimate);
  assert.equal(p.remaining,0);
  data.saved.push(p);
  assert.equal(one({},data).extra,0);
  assert.equal(one({},data).total,2640000);
  data.saved.pop();
  assert.deepEqual(one({},data),original);
});
test("nul en negatief zijn geldige prijzen",()=>{
  for(const price of [0,-100000]) {
    const p=one({},fixed14(price));
    assert.equal(p.additions.length,1);
    assert.equal(p.extra,4*price);
    assert.equal(p.remaining,0);
  }
});
test("geen dubbeltelling bij ontbrekend of onbekend volume",()=>{
  const p=one({start:20261208,dynamicEstimate:true,spread:true});
  assert.equal(p.unknown.length,1);
  assert.equal(p.partial,true);
  assert.equal(p.booked,4810000);
  assert.equal(p.extra,9983333);
  assert.equal(p.additions.length,4);
  assert.equal(one({carrier:"gas",start:20261211,end:20261211}).additions.length,0);
  assert.equal(one({end:20261212,start:20261212,dynamicEstimate:true}).extra,0);
});
test("normaal/dal met en zonder gemeten tariefverdeling",()=>{
  assert.equal(one({},sample(),20261209).remaining,12000);
  assert.equal(one({spread:true},sample(),20261209).extra,3240000);
  const p=one({},sample(),20261210);
  assert.equal(p.extra,2130000);
  assert.ok(!p.additions[0].estimate);
});
test("metadata zonder gemeten dalvolume vraagt om een schatting en slaat geen ongeldige bedragen op",()=>{
  const data = change(sample(), [{
    carrier: "electricity", original: 20261212, row: { start: 20261212, through: 20261231, mode: "daily",
      normal_micros: 260000, off_micros: 360000, off_start: 23, off_end: 7 }
  }], "use");
  // Deze dag bevat marktprijsgegevens, maar geen gemeten dalvolume.
  const scope = { carrier: "electricity", start: 20261213, end: 20261213 };
  const withoutEstimate = reviewCosts(data, scope);
  assert.equal(withoutEstimate.lines[0].reason, "Verdeling ontbreekt");
  assert.equal(withoutEstimate.remaining, 8000);
  assert.deepEqual(withoutEstimate.additions, []);
  const withEstimate = reviewCosts(data, scope, { spread: true });
  assert.equal(withEstimate.extra, 2346667);
  assert.equal(withEstimate.remaining, 0);
  assert.equal(withEstimate.additions[0].estimate, true);
  assert.ok(validCostCorrection(withEstimate));
  assert.ok(!validCostCorrection({ ...withEstimate, extra: NaN }));
  assert.ok(!validCostCorrection({ ...withEstimate, additions: [{ amount: null }] }));
});
test("normaal/dal rekent uitsluitend met complete en sluitende uurdata uit de back-up",async()=>{
  const model = await import("./model.js?backup-uurverbruik");
  const days = [
    { dateKey: 20261024, electricalInputWh: 4000 },
    { dateKey: 20261025, electricalInputWh: 4000 }, // repeated local hour is not separately stored
    { dateKey: 20261026, electricalInputWh: 4001 }, // hour total conflicts with the day
    { dateKey: 20261027, electricalInputWh: 3800 }, // hour total matches but one hour is missing
    { dateKey: 20261028, electricalInputWh: 4000 }, // no hour measurements
    { dateKey: 20261029, electricalInputWh: 4000, costFields: ["720000000000", "0", 1000000, 0, 0, 0, 1] },
  ];
  const hours = days.filter(day=>day.dateKey!==20261028).flatMap(({dateKey})=>
    Array.from({length:24}, (_,hour)=>({ dateKey, hour, electricalInputWh: hour<7 || hour===23 ? 100 : 200 }))
      .filter(reading=>dateKey!==20261027 || reading.hour!==12));
  model.useDemoBackup(20261218,backupTariffArchive(days,hours));
  const row = { start: 20261024, through: 20261029, mode: "daily", normal_micros: 260000, off_micros: 360000,
    off_start: 23, off_end: 7 };
  const data = { electricity: [row], gas: [], saved: [] };
  const scope = { carrier: "electricity", start: 20261024, end: 20261029 };
  const measured = model.reviewCosts(data,scope);
  assert.deepEqual(measured.additions.map(line=>line.date),[20261024]);
  assert.equal(measured.extra,1120000);
  assert.equal(measured.additions[0].measuredOff,800);
  assert.equal(measured.booked,720000);
  const combined = model.reviewCosts(data,scope,{spread:true});
  assert.deepEqual(combined.additions.filter(line=>line.estimate).map(line=>line.date),[20261025,20261026,20261027,20261028]);
  assert.equal(combined.additions[0].amount,measured.additions[0].amount);
  assert.equal(combined.booked,measured.booked);
  assert.equal(combined.remaining,1000);
  assert.ok(model.unpricedPeriods(data).some(gap=>gap.start===20261024 && gap.end===20261028));
});
test("Amsterdam telt werkelijke uren voor een raming",()=>{
  assert.equal(slots(20261025).filter(h=>h===2).length,2);
  assert.equal(slots(20260329).length,23);
  const data=sample();
  Object.assign(data.electricity[1],{mode:"daily",normal_micros:300000,off_micros:200000,off_start:23,off_end:7});
  for(const [day,hours,off] of [[20260329,23,7],[20261025,25,9]]) {
    const line=one({spread:true},data,day).additions[0];
    assert.equal(line.hours,hours);
    assert.equal(line.off,off);
    assert.ok(line.estimate);
  }
});
test("dynamisch daggemiddelde vraagt bevestiging en vult de buurliggende dag niet", () => {
  const data=sample();
  const scope={carrier:"electricity",start:20261213,end:20261214};
  assert.equal(reviewCosts(data,scope).extra,0);
  const review=reviewCosts(data,scope,{dynamicEstimate:true});
  assert.equal(review.additions.length,1);
  assert.equal(review.additions[0].date,20261213);
  assert.ok(review.additions[0].estimate);
  assert.equal(review.remaining,4000);
  assert.equal(review.booked,1440000);
  data.saved.push(review);
  assert.equal(reviewCosts(data,scope,{dynamicEstimate:true}).extra,0);
  assert.ok(unpricedPeriods(data).some(gap=>gap.start===20261214&&gap.open===4000&&gap.method==="dynamic"));
});

test("lijst groepeert ontbrekende prijzen per drager, meetreeks en tarief", () => {
  const data=sample();
  data.gas=[{ start:20260101, through:0, mode:"dynamic", fee_micros:20000 }];
  const periods=unpricedPeriods(data);
  assert.deepEqual(periods.map(gap=>gap.end),periods.map(gap=>gap.end).sort((a,b)=>b-a));
  assert.ok(!periods.some(gap=>gap.start===20251230));
  assert.deepEqual(periods.filter(gap=>gap.carrier==="gas").map(gap=>[gap.start,gap.end,gap.open]),
    [[20261212,20261214,5000],[20261209,20261210,2500]]);
  assert.ok(!periods.some(gap=>gap.start===20261206));
  assert.ok(!periods.some(gap=>gap.carrier==="electricity"&&gap.start===20261208));
  assert.ok(!periods.some(gap=>gap.start<=20261211&&gap.end>=20261211));
});

test("bewerkt historisch tarief biedt betrokken dagen aan en laat opnieuw boeken expliciet kiezen", () => {
  const before=sample(), carrier="electricity";
  const updated={...before.electricity[1],price_micros:300000};
  const after=change(before,[{carrier,original:updated.start,row:updated}],"store");
  const scope=historicalEditScope(before,after,carrier,updated);
  assert.deepEqual(scope.dates,[20260329,20261025,20261206,20261207,20261208]);
  const fill=reviewCosts(after,scope);
  assert.equal(fill.booked,1890000);
  assert.equal(fill.extra,0);
  assert.equal(fill.automatic,10700000);
  assert.equal(fill.replacements.length,0);
  assert.equal(fill.lines.find(line=>line.date===20261206).price,220000);
  const replace=reviewCosts(after,scope,{reprice:true});
  assert.equal(replace.replacements[0].amount,2100000);
  assert.equal(replace.replacements[0].original,1890000);
  after.saved.push(replace);
  assert.equal(reviewCosts(after,scope,{reprice:true}).change,0);
  assert.equal(reviewCosts(after,scope).total,replace.total);
  after.saved.pop();
  assert.deepEqual(reviewCosts(after,scope),fill);
  assert.equal(historicalEditScope(before,before,carrier,before.electricity[1]),null);
});

test("vervangen begrenst uitsluitend de actieve periode",()=>{
  const update=start=>[{carrier:"electricity",row:{start,through:0,price_micros:200000}}];
  assert.throws(()=>change(sample(),update(20270102),"replace"));
  const next=change(sample(),update(today),"replace");
  assert.equal(next.electricity[3].through,20261214);
  assert.equal(next.using.electricity,today);
  assert.equal(next.using.gas,20260101);
});
test("bewerken houdt één periode, wisselen bewaart beide prijzen en de geplande opvolger",()=>{
  const data=sample(), original=data.electricity[3];
  data.saved.push({extra:123});
  const carrier="electricity";
  const updated={...original,fee_micros:30000};
  const edit=change(data,[{carrier,original:original.start,row:updated}],"use");
  assert.equal(edit.electricity.length,data.electricity.length);
  assert.equal(edit.using.electricity,original.start);
  assert.deepEqual(edit.electricity[3],updated);
  assert.deepEqual(edit.saved,data.saved);
  const row={start:20261220,through:0,price_micros:310000};
  const next=change(data,[{carrier,row}],"replace");
  assert.equal(next.using.electricity,original.start);
  assert.deepEqual(next.electricity[3],original);
  assert.equal(through(next.electricity,next.electricity[3]),20261219);
  assert.deepEqual(next.electricity[4],row);
  assert.deepEqual(next.electricity[5],data.electricity[4]);
  assert.deepEqual(next.saved,data.saved);
  assert.equal(original.through,20261231);
});
test("een vandaag ingegaan tarief kan op zijn vroegst morgen wisselen",()=>{
  const current={start:today,through:0,price_micros:250000};
  const data=sample();
  data.gas=[current];
  data.using.gas=today;
  assert.deepEqual(switchWindow(data.gas,current),{first:20261216,last:0});
  assert.throws(()=>change(data,[{carrier:"gas",row:{...current}}],"replace"));
  assert.deepEqual(switchWindow([current,{start:20261216}],current),{first:20261216,last:today});
});
test("verwijderen laat geen oude prijs of historie herleven",()=>{
  const data=sample();
  data.electricity[2].through=0;
  const next=change(data,[{carrier:"electricity",original:20261212}],"stop");
  assert.equal(next.electricity[2].through,20261211);
  assert.equal(next.using.electricity,0);
  assert.equal(one({},next).remaining,4000);
});
test("toetsenborddatums en schrikkeldagen",()=>{
  for(const s of ["1-1-2026","01012026","01/01/2026","2026-01-01"]) assert.equal(readDate(s),20260101);
  assert.equal(readDate("29022026"),0);
  assert.equal(readDate("29022028"),20280229);
});

test("bewaarde tariefinformatie heeft voorrang, zelfs zonder geboekt bedrag",()=>{
  const data=sample();
  data.electricity[1].price_micros=990000;
  const p=one({},data,20261206);
  assert.equal(p.booked,0);
  assert.equal(p.extra,1100000);
  assert.equal(p.additions[0].reason,"Historische prijs");
});
test("stroom en gas wijzigen samen of helemaal niet",()=>{
  const data=sample();
  assert.throws(()=>change(data,["gas","electricity"].map(carrier=>({
    carrier,row:{start:20270101,through:0,price_micros:350000}
  })),"store"));
  assert.deepEqual(data,sample());
});

test("twee verschillende dagen met kwartierprijzen en de actieve inkoopvergoeding", () => {
  const state = sample();
  const forecast = quarterForecast(state);
  assert.equal(forecast.prices.length, 192);
  assert.equal(forecast.prices[(forecast.now - forecast.start) / 900], marketNow / 1e6 + forecast.fee);
  assert.equal(forecast.prices[48], .22);
  assert.equal(forecast.prices[96 + 48], .13);
  assert.notDeepEqual(forecast.prices.slice(0, 96), forecast.prices.slice(96));
  state.electricity[3].fee_micros = 30000;
  assert.equal(quarterForecast(state).prices[48], .23);
  assert.equal(quarterForecast(state).prices[144], .14);
  state.electricity[3].through = today;
  assert.equal(quarterForecast(state).prices.length, 96);
  state.using.electricity = 0;
  assert.equal(quarterForecast(state), null);
  state.using.electricity = state.electricity[3].start;
  delete state.electricity[3].mode;
  assert.equal(quarterForecast(state), null);
});

test("bij de jaargrens schakelt dynamische stroom naar vast en vaste gas naar dynamisch", () => {
  const data = sample();
  const gas = { start: 20270101, through: 0, mode: "dynamic", fee_micros: 90000 };
  const planned = change(data, [{ carrier: "gas", row: gas }], "store");
  assert.equal(activePrice(planned, "electricity", 20261231, 1439), 170000);
  assert.equal(activePrice(planned, "electricity", 20270101, 0), 290000);
  assert.equal(activePrice(planned, "gas", 20261231, 1439), 1240000);
  assert.equal(activePrice(planned, "gas", 20270101, 0), 1230000);
  assert.deepEqual(planned.using, data.using);
  assert.deepEqual(one({}, planned), one({}, data));
});

test("een bewerkte wissel gebruikt de nieuwe datum en annuleren herstelt de oorspronkelijke einddatum", () => {
  const carrier = "electricity";
  const row = { start: 20261220, through: 0, mode: "daily",
    normal_micros: 310000, off_micros: 180000, off_start: 23, off_end: 7 };
  const planned = change(sample(), [{ carrier, row }], "store");
  const revised = change(planned, [{ carrier, original: row.start, row: { ...row, start: 20261221 } }], "store");
  assert.equal(activePrice(revised, carrier, 20261220, 0), 190000); // nog dynamisch
  assert.equal(activePrice(revised, carrier, 20261221, 0), 180000);
  assert.equal(activePrice(revised, carrier, 20261221, 720), 310000);
  assert.equal(through(revised.electricity, revised.electricity[3]), 20261220);
  const cancelled = change(revised, [{ carrier, original: 20261221 }], "stop");
  assert.deepEqual(cancelled, sample());
  assert.equal(through(cancelled.electricity, cancelled.electricity[3]), 20261231);
});

test("dynamisch op de ingangsdatum gebruikt de nieuwe inkoopvergoeding bij Amsterdamse middernacht", () => {
  const carrier = "electricity";
  const row = { start: 20270328, through: 20270328, mode: "dynamic", fee_micros: 30000 };
  const planned = change(sample(), [{ carrier, row }], "store");
  const forecast = quarterForecast(planned, row.start, 0);
  assert.equal(forecast.start, Date.parse("2027-03-27T23:00:00Z") / 1000);
  assert.equal(forecast.now, forecast.start);
  assert.equal(forecast.prices.length, 92);
  assert.equal(forecast.prices[0], activePrice(planned, carrier, row.start, 0) / 1e6);
  assert.equal(forecast.prices[91], activePrice(planned, carrier, row.start, 1439) / 1e6);
  assert.equal(activePrice(planned, carrier, 20270329, 0), null);
  planned.using.electricity = 0;
  assert.equal(activePrice(planned, carrier, today), null);
});

test("een actueel gastarief treedt bij opslaan in gebruik zonder een bestaand tarief stil te vervangen", () => {
  const carrier = "gas";
  const row = { start: today, through: 0, mode: "dynamic", fee_micros: 90000 };
  assert.throws(() => change(sample(), [{ carrier, row }], "use"), /Kies Tarief wisselen/);
  const data = sample();
  data.gas = [];
  data.using.gas = 0;
  const next = change(data, [{ carrier, row }], "use");
  assert.equal(next.using.gas, today);
  assert.equal(activePrice(next, "gas"), 1230000);
  assert.deepEqual(next.saved, data.saved);
});

test("eigen dynamisch tarief vult alleen het open volume aan en is zichtbaar in de eurohistorie", () => {
  const data = sample();
  const scope = unpricedPeriods(data).find(period => period.carrier === "electricity" && period.start === 20261214);
  const review = reviewCosts(data, scope, { manualPrice: 300000 });
  assert.equal(review.booked, 1440000);
  assert.equal(review.extra, 1200000);
  assert.equal(review.additions[0].reason, "Eigen all-in tarief");
  assert.ok(review.additions[0].estimate);
  assert.equal(previewEnergyDay(data, 20261214).electricity.amount, 1440000);
  assert.equal(previewEnergyDay(data, 20261213).electricity.amount, null);
  data.saved.push(review);
  assert.deepEqual(previewEnergyDay(data, 20261214).electricity,
    { volume: 10000, missing: 0, amount: 2640000, estimate: true });
  assert.ok(!unpricedPeriods(data).some(period => period.carrier === "electricity" && period.start === 20261214));
  data.saved.pop();
  assert.equal(previewEnergyDay(data, 20261214).electricity.amount, 1440000);
  for (const price of [0, -100000]) {
    const estimate = reviewCosts(data, scope, { manualPrice: price });
    assert.equal(estimate.extra, 4 * price);
    assert.equal(estimate.remaining, 0);
  }
});

test("bekend vast gastarief toont direct geschatte kosten zonder historie te wijzigen", () => {
  const data=sample();
  assert.deepEqual(previewEnergyDay(data,20261214).gas,
    { volume:2000,missing:0,amount:2480000,estimate:true,automaticRate:1240000 });
  assert.equal(previewEnergyDay(data,20261211).gas.amount,null);
  assert.equal(previewEnergyDay(data,20261208).gas.automaticRate,undefined);
  assert.equal(previewEnergyDay(data,20261208).gas.amount,2480000);
  assert.equal(previewEnergyDay(data,20261215).gas,undefined);
  assert.ok(unpricedPeriods(data).every(gap=>gap.carrier!=="gas"));
  assert.equal(data.saved.length,0);

  const correction={ carrier:"gas", additions:[{date:20261214,open:2000,amount:2600000,estimate:true}] };
  data.saved.push(correction);
  assert.deepEqual(previewEnergyDay(data,20261214).gas,
    { volume:2000,missing:0,amount:2600000,estimate:true });
  data.saved.pop();

  data.gas[0].through=20261213;
  assert.equal(previewEnergyDay(data,20261214).gas.amount,null);
  assert.ok(unpricedPeriods(data).some(gap=>gap.carrier==="gas"&&gap.start===20261214));
});

test("een vaste prijs vult alleen ongeprijsd volume aan, ook bij nulprijs", () => {
  const data=fixed14(300000);
  assert.deepEqual(previewEnergyDay(data,20261214).electricity,
    { volume:10000,missing:0,amount:2640000,estimate:false,automaticRate:300000 });
  assert.equal(previewEnergyDay(fixed14(0),20261214).electricity.amount,1440000);
  assert.equal(previewEnergyDay(fixed14(-100000),20261214).electricity.amount,1040000);
  const known=previewEnergyDay(data,20261206).electricity;
  assert.equal(known.automaticRate,220000);
  assert.equal(known.amount,1100000);
});
