#!/usr/bin/env node

// Measures wall time for the batches in a run-bulk-entities-memory plan.
// Run it once without --trace and once with --trace on the same firmware to
// estimate the sampling overhead of the HIL memory trace.

import { readFile, writeFile } from 'node:fs/promises';
import http from 'node:http';
import https from 'node:https';

function usage() {
  return `Usage:
  node scripts/hil/measure-bulk-entities-timing.mjs --controller URL --plan PATH [options]

Options:
  --controller URL   Controller web-server URL; required.
  --plan PATH        plan.json from run-bulk-entities-memory.mjs; required.
  --output PATH      Result JSON path; required.
  --repeats N        Repetitions per scenario (default: 5).
  --interval-ms N    Delay between requests (default: 300).
  --trace            Add oq_trace=1 so the instrumented build samples heap.
  --help             Show this help.
`;
}

function requiredValue(argv, index, option) {
  const value = argv[index + 1];
  if (!value || value.startsWith('--')) throw new Error(`${option} requires a value`);
  return value;
}

function parseArgs(argv) {
  const options = { repeats: 5, intervalMs: 300, trace: false, help: false };
  for (let index = 0; index < argv.length; index += 1) {
    const option = argv[index];
    if (option === '--help') options.help = true;
    else if (option === '--trace') options.trace = true;
    else if (option === '--controller') options.controller = requiredValue(argv, index++, option);
    else if (option === '--plan') options.plan = requiredValue(argv, index++, option);
    else if (option === '--output') options.output = requiredValue(argv, index++, option);
    else if (option === '--repeats') options.repeats = Number(requiredValue(argv, index++, option));
    else if (option === '--interval-ms') options.intervalMs = Number(requiredValue(argv, index++, option));
    else throw new Error(`unknown option: ${option}`);
  }
  if (options.help) return options;
  if (!options.controller || !options.plan || !options.output) {
    throw new Error('--controller, --plan and --output are required');
  }
  if (!Number.isInteger(options.repeats) || options.repeats < 1) {
    throw new Error('--repeats must be an integer >= 1');
  }
  options.controller = options.controller.replace(/\/+$/, '');
  return options;
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function requestText(url, { method = 'GET', body = null, timeoutMs = 20000 } = {}) {
  return new Promise((resolve, reject) => {
    const parsed = new URL(url);
    const transport = parsed.protocol === 'https:' ? https : http;
    const headers = { Accept: 'application/json' };
    if (body != null) {
      headers['Content-Type'] = 'application/x-www-form-urlencoded';
      headers['Content-Length'] = Buffer.byteLength(body);
    }
    const started = process.hrtime.bigint();
    const request = transport.request(parsed, { method, headers, agent: false }, (response) => {
      const chunks = [];
      response.on('data', (chunk) => chunks.push(chunk));
      response.on('end', () => {
        const finished = process.hrtime.bigint();
        resolve({
          status: response.statusCode,
          body: Buffer.concat(chunks).toString('utf8'),
          durationMs: Number(finished - started) / 1e6,
        });
      });
    });
    request.setTimeout(timeoutMs, () => request.destroy(new Error(`request timed out after ${timeoutMs} ms`)));
    request.on('error', reject);
    if (body != null) request.write(body);
    request.end();
  });
}

function formBody(fields) {
  const params = new URLSearchParams();
  for (const [key, value] of Object.entries(fields)) params.set(key, value);
  return params.toString();
}

function median(values) {
  const sorted = [...values].sort((a, b) => a - b);
  const middle = Math.floor(sorted.length / 2);
  return sorted.length % 2 === 1 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
}

async function main() {
  const options = parseArgs(process.argv.slice(2));
  if (options.help) {
    console.log(usage());
    return;
  }
  const plan = JSON.parse(await readFile(options.plan, 'utf8'));
  const runs = [];
  const scenarios = [];
  for (const scenario of plan.scenarios) {
    const lines = scenario.lines;
    const entities = lines.join('\n');
    const body = formBody({ entities, detail: scenario.detail });
    const traceQuery = options.trace ? '&oq_trace=1' : '';
    const samples = [];
    for (let repeat = 1; repeat <= options.repeats; repeat += 1) {
      const response = await requestText(
        `${options.controller}/openquatt/entities?detail=${scenario.detail}${traceQuery}`,
        { method: 'POST', body },
      );
      const sample = {
        scenario: scenario.name,
        detail: scenario.detail,
        repeat,
        status: response.status,
        bytes: response.body.length,
        lines: lines.length,
        encodedChars: body.length,
        wallMs: response.durationMs,
      };
      runs.push(sample);
      samples.push(sample.wallMs);
      if (response.status !== 200) {
        throw new Error(`${scenario.name} returned HTTP ${response.status}`);
      }
      await sleep(options.intervalMs);
    }
    scenarios.push({
      scenario: scenario.name,
      detail: scenario.detail,
      lines: lines.length,
      runs: samples.length,
      wallMsMedian: median(samples),
      wallMsMin: Math.min(...samples),
      wallMsMax: Math.max(...samples),
      wallMsSpread: Math.max(...samples) - Math.min(...samples),
    });
    console.log(`${scenario.name}: median ${median(samples).toFixed(2)} ms (spread ${(Math.max(...samples) - Math.min(...samples)).toFixed(2)} ms)`);
  }
  await writeFile(options.output, JSON.stringify({
    controller: options.controller,
    plan: options.plan,
    trace: options.trace,
    repeats: options.repeats,
    intervalMs: options.intervalMs,
    startedAt: new Date().toISOString(),
    scenarios,
    runs,
  }, null, 2));
  console.log(`result: ${options.output}`);
}

main().catch((error) => {
  console.error(error.stack ?? error.message);
  process.exitCode = 1;
});
