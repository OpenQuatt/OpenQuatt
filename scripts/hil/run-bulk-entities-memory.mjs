#!/usr/bin/env node

// Reproducible HIL measurement for POST /openquatt/entities.
//
// The controller must run a firmware built with OPENQUATT_ENTITY_MEMORY_TRACE,
// which registers GET /openquatt/hil/entities-memory. The runner only reads
// entity state; it does not mutate controller settings.

import { mkdir, readFile, writeFile } from 'node:fs/promises';
import http from 'node:http';
import https from 'node:https';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const DEFAULT_OUTPUT_ROOT = '.tmp/2026-12-09-entities-geheugen/measurements';
const TRACE_PATH = '/openquatt/hil/entities-memory';
const ENTITIES_PATH = '/openquatt/entities';
const APP_BODY_LIMIT_CHARS = 900;
const SERVER_BODY_LIMIT_CHARS = 3800;
const PREFLIGHT_CHUNK_SIZE = 16;
const MAX_ATTEMPTS = 3;
const EXPECTED_PHASES = [
  'handler_entry_post_body',
  'handler_after_arg',
  'write_entry',
  'write_alloc_done',
  'parse_done',
  'payloads_done',
  'missing_done',
  'errors_done',
  'response_flush_begin',
  'response_done',
];
const HIL_ONLY_DEFINITIONS = {
  hilTestProfile: { domain: 'text_sensor', name: 'HIL Test Profile' },
};

function usage() {
  return `Usage:
  node scripts/hil/run-bulk-entities-memory.mjs --controller URL [options]

Options:
  --controller URL        Controller web-server URL; required.
  --output-root PATH      Run artifacts (default: ${DEFAULT_OUTPUT_ROOT}).
  --repeats N             Repetitions per scenario, minimum 1 (default: 3).
  --interval-ms N         Delay between requests, minimum 0 (default: 200).
  --preflight-cache PATH  Reuse a preflight result for the same firmware.
  --skip-preflight        Require the resolved cache and skip device preflight.
  --help                  Show this help.
`;
}

function requiredValue(argv, index, option) {
  const value = argv[index + 1];
  if (!value || value.startsWith('--')) throw new Error(`${option} requires a value`);
  return value;
}

function parseArgs(argv) {
  const options = {
    outputRoot: DEFAULT_OUTPUT_ROOT,
    repeats: 3,
    intervalMs: 200,
    skipPreflight: false,
    help: false,
  };
  for (let index = 0; index < argv.length; index += 1) {
    const option = argv[index];
    if (option === '--help') options.help = true;
    else if (option === '--skip-preflight') options.skipPreflight = true;
    else if (option === '--controller') options.controller = requiredValue(argv, index++, option);
    else if (option === '--output-root') options.outputRoot = requiredValue(argv, index++, option);
    else if (option === '--preflight-cache') options.preflightCache = requiredValue(argv, index++, option);
    else if (option === '--repeats') options.repeats = Number(requiredValue(argv, index++, option));
    else if (option === '--interval-ms') options.intervalMs = Number(requiredValue(argv, index++, option));
    else throw new Error(`unknown option: ${option}`);
  }
  if (options.help) return options;
  if (!options.controller) throw new Error('--controller is required');
  if (!Number.isInteger(options.repeats) || options.repeats < 1) {
    throw new Error('--repeats must be an integer >= 1');
  }
  if (!Number.isFinite(options.intervalMs) || options.intervalMs < 0) {
    throw new Error('--interval-ms must be >= 0');
  }
  if (options.skipPreflight && !options.preflightCache) {
    throw new Error('--skip-preflight requires --preflight-cache');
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
          headers: response.headers,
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

async function resetTrace(controller) {
  const response = await requestText(`${controller}${TRACE_PATH}?reset=1`);
  if (response.status !== 200) throw new Error(`trace reset failed: HTTP ${response.status}`);
  return { response, payload: JSON.parse(response.body) };
}

async function readTrace(controller) {
  const response = await requestText(`${controller}${TRACE_PATH}`);
  if (response.status !== 200) throw new Error(`trace read failed: HTTP ${response.status}`);
  return { response, payload: JSON.parse(response.body) };
}

async function postEntities(controller, detail, lines, { trace = false } = {}) {
  const entities = lines.join('\n');
  const body = formBody({ entities, detail });
  const traceQuery = trace ? '&oq_trace=1' : '';
  const response = await requestText(`${controller}${ENTITIES_PATH}?detail=${detail}${traceQuery}`, {
    method: 'POST',
    body,
  });
  if (response.status !== 200) {
    throw new Error(`entities request failed: HTTP ${response.status} ${response.body.slice(0, 200)}`);
  }
  return { response, entities, encodedLength: body.length };
}

function entityLine(key, definition) {
  return `${key}\t${definition.domain}\t${definition.name}`;
}

function chunk(items, size) {
  const chunks = [];
  for (let index = 0; index < items.length; index += size) chunks.push(items.slice(index, index + size));
  return chunks;
}

async function loadDefinitions() {
  const configPath = path.resolve('openquatt/web/js/src/core/config.js');
  const module = await import(pathToFileURL(configPath).href);
  return { ...module.ENTITY_DEFS, ...HIL_ONLY_DEFINITIONS };
}

async function preflight(controller, definitions) {
  const entries = Object.entries(definitions);
  const resolved = new Map();
  const missing = [];
  const chunks = chunk(entries, PREFLIGHT_CHUNK_SIZE);
  let offset = 0;
  for (const group of chunks) {
    const groupOffset = offset;
    const lines = group.map(([, definition], index) => entityLine(`preflight${groupOffset + index}`, definition));
    offset += group.length;
    const { response } = await postEntities(controller, 'state', lines);
    const payload = JSON.parse(response.body);
    const found = new Set(Object.keys(payload.entities).map((key) => Number(key.replace('preflight', ''))));
    for (let index = 0; index < group.length; index += 1) {
      if (found.has(groupOffset + index)) resolved.set(group[index][0], group[index][1]);
      else missing.push(group[index][0]);
    }
  }
  return { resolved, missing };
}

function pickKeys(resolved, keys) {
  return keys.filter((key) => resolved.has(key));
}

function fillToBodyLimit(resolved, seedKeys, limitChars, { countLimit = Infinity } = {}) {
  const seen = new Set(seedKeys);
  const keys = [...seedKeys];
  for (const key of resolved.keys()) {
    if (keys.length >= countLimit) break;
    if (seen.has(key)) continue;
    const candidate = [...keys, key];
    const size = candidate.map((item) => entityLine(item, resolved.get(item))).join('\n').length;
    if (size > limitChars) continue;
    keys.push(key);
    seen.add(key);
  }
  return keys;
}

function fillToEncodedLimit(resolved, seedKeys, limitChars) {
  const seen = new Set(seedKeys);
  const keys = [...seedKeys];
  for (const key of resolved.keys()) {
    if (seen.has(key)) continue;
    const candidate = [...keys, key];
    const entities = candidate.map((item) => entityLine(item, resolved.get(item))).join('\n');
    if (formBody({ entities, detail: 'state' }).length > limitChars) continue;
    keys.push(key);
    seen.add(key);
  }
  return keys;
}

function buildScenarios(resolved) {
  const smallKeys = pickKeys(resolved, [
    'heapFree',
    'status',
    'projectVersionText',
    'openquattEnabled',
    'strategy',
    'electricalCurrentLimit',
  ]);
  const mixCore = fillToBodyLimit(resolved, smallKeys, APP_BODY_LIMIT_CHARS);
  const duplicateKey = mixCore[0];
  const duplicateDefinition = resolved.get(duplicateKey);
  const internalKey = pickKeys(resolved, ['hilTestProfile', 'hilProfile']);
  const mixedKeys = [...mixCore];
  if (duplicateDefinition) mixedKeys.push(duplicateKey);
  if (internalKey.length > 0) mixedKeys.push(internalKey[0]);

  const metadataKeys = pickKeys(resolved, [
    'firmwareUpdate',
    'firmwareUpdateChannel',
    'firmwareUpdateTarget',
    'firmwareUpdateStatus',
    'preferredConnection',
    'strategy',
    'hpGeneration',
  ]);
  const metadataFallback = [...resolved.entries()]
    .filter(([, definition]) => ['update', 'select', 'text', 'switch'].includes(definition.domain))
    .map(([key]) => key)
    .slice(0, 8);
  const largeMetadataKeys = metadataKeys.length >= 3 ? metadataKeys : [...new Set([...metadataKeys, ...metadataFallback])];

  const serverLargeKeys = fillToEncodedLimit(resolved, mixCore, SERVER_BODY_LIMIT_CHARS);

  return [
    {
      name: 'small-state',
      detail: 'state',
      keys: smallKeys,
      description: 'Six resolved entities across sensor, binary_sensor, text_sensor, switch, select and number.',
    },
    {
      name: 'small-all',
      detail: 'all',
      keys: smallKeys,
      description: 'Same six-entity batch with detail=all.',
    },
    {
      name: 'app-limit-state',
      detail: 'state',
      keys: mixCore,
      description: 'Mixed-domain batch filled to the web app 900-character request-body limit.',
    },
    {
      name: 'app-limit-all',
      detail: 'all',
      keys: mixCore,
      description: 'Same app-limit batch with detail=all.',
    },
    {
      name: 'mixed-state',
      detail: 'state',
      keys: mixedKeys,
      unknownKeys: ['unknownEntityAlpha', 'unknownEntityBeta'],
      description: 'App-limit batch plus one duplicate key, two unknown keys and the internal HIL profile entity when present.',
    },
    {
      name: 'mixed-all',
      detail: 'all',
      keys: mixedKeys,
      unknownKeys: ['unknownEntityAlpha', 'unknownEntityBeta'],
      description: 'Same mixed batch with detail=all.',
    },
    {
      name: 'server-large-state',
      detail: 'state',
      keys: serverLargeKeys,
      description: 'Largest mixed batch whose URL-encoded form body stays under 3800 characters.',
    },
    {
      name: 'server-large-all',
      detail: 'all',
      keys: serverLargeKeys,
      description: 'Same server-large batch with detail=all.',
    },
    {
      name: 'metadata-all',
      detail: 'all',
      keys: largeMetadataKeys,
      description: 'Large valid metadata responses from update/select/text/switch entities.',
    },
  ];
}

function scenarioLines(scenario, resolved) {
  const lines = scenario.keys.map((key) => entityLine(key, resolved.get(key)));
  for (const key of scenario.unknownKeys ?? []) {
    lines.push(`${key}\tsensor\tNo Such Entity`);
  }
  return lines;
}

function topLevelEntityKeys(raw) {
  const marker = '"entities":{';
  const start = raw.indexOf(marker);
  if (start < 0) return [];
  let index = start + marker.length;
  const keys = [];
  let depth = 0;
  let inString = false;
  let escaped = false;
  const readString = () => {
    let value = '';
    for (; index < raw.length; index += 1) {
      const character = raw[index];
      if (escaped) {
        value += character;
        escaped = false;
      } else if (character === '\\') {
        escaped = true;
      } else if (character === '"') {
        index += 1;
        return value;
      } else {
        value += character;
      }
    }
    return value;
  };
  while (index < raw.length) {
    const character = raw[index];
    if (inString) {
      if (escaped) escaped = false;
      else if (character === '\\') escaped = true;
      else if (character === '"') inString = false;
      index += 1;
      continue;
    }
    if (character === '"') {
      index += 1;
      if (depth === 0) keys.push(readString());
      else inString = true;
      continue;
    }
    if (character === '{' || character === '[') depth += 1;
    else if (character === '}' || character === ']') {
      if (depth === 0) break;
      depth -= 1;
    } else if (character === ',' && depth === 0) {
      index += 1;
      continue;
    }
    index += 1;
  }
  return keys;
}

function duplicateValues(values) {
  const counts = new Map();
  for (const value of values) counts.set(value, (counts.get(value) ?? 0) + 1);
  return [...counts.entries()].filter(([, count]) => count > 1).map(([value, count]) => ({ value, count }));
}

function markMap(marks) {
  return Object.fromEntries(marks.map((mark) => [mark.phase, mark]));
}

function analyzeRun({ reset, trace, response, entities, encodedLength, scenario, repeat }) {
  const base = reset.payload.probe;
  const marks = trace.payload.marks;
  const map = markMap(marks);
  const phases = marks.map((mark, index) => ({
    phase: mark.phase,
    at_us: mark.at_us,
    duration_us: index === 0 ? mark.at_us : mark.at_us - marks[index - 1].at_us,
    internal_free: mark.internal_free,
    internal_free_delta_vs_probe: mark.internal_free - base.internal_free,
    internal_free_delta_vs_previous: index === 0 ? null : mark.internal_free - marks[index - 1].internal_free,
    internal_largest: mark.internal_largest,
    psram_free: mark.psram_free,
    psram_free_delta_vs_probe: mark.psram_free - base.psram_free,
    psram_free_delta_vs_previous: index === 0 ? null : mark.psram_free - marks[index - 1].psram_free,
  }));
  const minimumInternalFree = Math.min(base.internal_free, ...marks.map((mark) => mark.internal_free));
  const minimumPsramFree = Math.min(base.psram_free, ...marks.map((mark) => mark.psram_free));
  const parse = map.parse_done;
  const payloads = map.payloads_done;
  const alloc = map.write_alloc_done;
  const entry = map.handler_entry_post_body;
  const keys = topLevelEntityKeys(response.body);
  const body = JSON.parse(response.body);
  return {
    scenario: scenario.name,
    detail: scenario.detail,
    description: scenario.description,
    repeat,
    status: response.status,
    request: {
      lines: entities.split('\n').length,
      decoded_chars: entities.length,
      encoded_chars: encodedLength,
    },
    response: {
      bytes: response.body.length,
      wall_ms: response.durationMs,
      entity_keys: keys,
      duplicate_entity_keys: duplicateValues(keys),
      missing: body.missing ?? [],
      errors: body.errors ?? [],
    },
    probe: {
      internal_free: base.internal_free,
      internal_largest: base.internal_largest,
      psram_free: base.psram_free,
    },
    phases,
    summary: {
      retained_body_and_request_bytes:
        entry == null ? null : base.internal_free - entry.internal_free,
      arg_copy_bytes:
        entry == null || !map.handler_after_arg ? null : entry.internal_free - map.handler_after_arg.internal_free,
      parse_internal_bytes: parse == null || alloc == null ? null : alloc.internal_free - parse.internal_free,
      parse_duration_us: parse == null || alloc == null ? null : parse.at_us - alloc.at_us,
      payload_internal_bytes: payloads == null || parse == null ? null : parse.internal_free - payloads.internal_free,
      payload_duration_us: payloads == null || parse == null ? null : payloads.at_us - parse.at_us,
      psram_allocation_bytes: alloc == null || !map.write_entry ? null : map.write_entry.psram_free - alloc.psram_free,
      serialization_buffer_requested_bytes: 5120,
      chunk_writer_buffer_requested_bytes: 512,
      response_flush_us:
        !map.response_done || !map.response_flush_begin
          ? null
          : map.response_done.at_us - map.response_flush_begin.at_us,
      minimum_internal_free: minimumInternalFree,
      internal_drop_vs_probe: base.internal_free - minimumInternalFree,
      minimum_psram_free: minimumPsramFree,
      psram_drop_vs_probe: base.psram_free - minimumPsramFree,
      entity_stats: trace.payload.entities,
    },
    trace: trace.payload,
  };
}

function median(values) {
  const sorted = values.filter((value) => Number.isFinite(value)).sort((a, b) => a - b);
  if (sorted.length === 0) return null;
  const middle = Math.floor(sorted.length / 2);
  return sorted.length % 2 === 1 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
}

function spread(values) {
  const finite = values.filter((value) => Number.isFinite(value));
  return finite.length === 0 ? null : Math.max(...finite) - Math.min(...finite);
}

function aggregate(runs) {
  const byScenario = new Map();
  for (const run of runs) {
    if (!byScenario.has(run.scenario)) byScenario.set(run.scenario, []);
    byScenario.get(run.scenario).push(run);
  }
  const result = [];
  for (const [scenario, scenarioRuns] of byScenario) {
    const phaseNames = scenarioRuns[0].phases.map((phase) => phase.phase);
    const phases = phaseNames.map((phase) => {
      const samples = scenarioRuns
        .map((run) => run.phases.find((item) => item.phase === phase))
        .filter(Boolean);
      const internalDrops = samples.map((sample) => -sample.internal_free_delta_vs_previous);
      return {
        phase,
        samples: samples.length,
        at_us_median: median(samples.map((sample) => sample.at_us)),
        at_us_spread: spread(samples.map((sample) => sample.at_us)),
        duration_us_median: median(samples.map((sample) => sample.duration_us)),
        duration_us_spread: spread(samples.map((sample) => sample.duration_us)),
        internal_free_median: median(samples.map((sample) => sample.internal_free)),
        internal_free_spread: spread(samples.map((sample) => sample.internal_free)),
        internal_drop_vs_previous_median: median(internalDrops),
        psram_free_median: median(samples.map((sample) => sample.psram_free)),
        psram_free_spread: spread(samples.map((sample) => sample.psram_free)),
      };
    });
    const summaries = scenarioRuns.map((run) => run.summary);
    result.push({
      scenario,
      detail: scenarioRuns[0].detail,
      runs: scenarioRuns.length,
      request: {
        lines_median: median(scenarioRuns.map((run) => run.request.lines)),
        decoded_chars_median: median(scenarioRuns.map((run) => run.request.decoded_chars)),
        encoded_chars_median: median(scenarioRuns.map((run) => run.request.encoded_chars)),
      },
      response: {
        bytes_median: median(scenarioRuns.map((run) => run.response.bytes)),
        wall_ms_median: median(scenarioRuns.map((run) => run.response.wall_ms)),
        wall_ms_spread: spread(scenarioRuns.map((run) => run.response.wall_ms)),
        missing: [...new Set(scenarioRuns.flatMap((run) => run.response.missing))].sort(),
        errors: [...new Set(scenarioRuns.flatMap((run) => run.response.errors))].sort(),
      },
      retained_body_and_request_bytes_median: median(summaries.map((item) => item.retained_body_and_request_bytes)),
      payload_internal_bytes_median: median(summaries.map((item) => item.payload_internal_bytes)),
      payload_internal_bytes_spread: spread(summaries.map((item) => item.payload_internal_bytes)),
      psram_allocation_bytes_median: median(summaries.map((item) => item.psram_allocation_bytes)),
      minimum_internal_free_median: median(summaries.map((item) => item.minimum_internal_free)),
      internal_drop_vs_probe_median: median(summaries.map((item) => item.internal_drop_vs_probe)),
      internal_drop_vs_probe_spread: spread(summaries.map((item) => item.internal_drop_vs_probe)),
      response_flush_us_median: median(summaries.map((item) => item.response_flush_us)),
      entity_build_us_median: median(summaries.map((item) => item.entity_stats.build_us)),
      entity_serialize_us_median: median(summaries.map((item) => item.entity_stats.serialize_us)),
      max_json_bytes_median: median(summaries.map((item) => item.entity_stats.max_json_bytes)),
      max_internal_used_median: median(summaries.map((item) => item.entity_stats.max_internal_used)),
      phases,
    });
  }
  return result;
}

function unexpectedMissing(scenario, run) {
  const expectedUnknown = new Set(scenario.unknownKeys ?? []);
  return run.response.missing.filter((key) => !expectedUnknown.has(key));
}

async function runScenario({ controller, scenario, resolved, repeat, intervalMs, outputDir }) {
  const lines = scenarioLines(scenario, resolved);
  let lastError = null;
  for (let attempt = 1; attempt <= MAX_ATTEMPTS; attempt += 1) {
    const reset = await resetTrace(controller);
    await sleep(intervalMs);
    const { response, entities, encodedLength } = await postEntities(controller, scenario.detail, lines, {
      trace: true,
    });
    await sleep(intervalMs);
    const trace = await readTrace(controller);
    const fileName = `${scenario.name}-r${repeat}-a${attempt}`;
    await writeFile(path.join(outputDir, 'responses', `${fileName}.json`), response.body);
    await writeFile(path.join(outputDir, 'traces', `${fileName}.json`), JSON.stringify(trace.payload, null, 2));
    const run = analyzeRun({ reset, trace, response, entities, encodedLength, scenario, repeat });
    const unexpected = unexpectedMissing(scenario, run);
    const contamination = [];
    if (trace.payload.entities.attempts !== lines.length) {
      contamination.push(`attempts ${trace.payload.entities.attempts} != ${lines.length}`);
    }
    if (trace.payload.body_chars !== entities.length) {
      contamination.push(`body_chars ${trace.payload.body_chars} != ${entities.length}`);
    }
    const phases = trace.payload.marks.map((mark) => mark.phase);
    if (phases.length !== EXPECTED_PHASES.length ||
        phases.some((phase, index) => phase !== EXPECTED_PHASES[index])) {
      contamination.push(`phase sequence ${phases.join(',')}`);
    }
    if (trace.payload.detail !== scenario.detail) {
      contamination.push(`detail ${trace.payload.detail} != ${scenario.detail}`);
    }
    if (run.response.entity_keys.length !== scenario.keys.length ||
        run.response.entity_keys.some((key, index) => key !== scenario.keys[index])) {
      contamination.push(
        `entity key order ${run.response.entity_keys.join(',')} != ${scenario.keys.join(',')}`,
      );
    }
    if (run.response.errors.length !== 0) {
      contamination.push(`unexpected errors ${run.response.errors.join(',')}`);
    }
    run.attempt = attempt;
    run.unexpected_missing = unexpected;
    run.contamination = contamination;
    run.trace_file = `traces/${fileName}.json`;
    run.response_file = `responses/${fileName}.json`;
    if (unexpected.length === 0 && contamination.length === 0) {
      await writeFile(path.join(outputDir, 'runs', `${fileName}.json`), JSON.stringify(run, null, 2));
      return run;
    }
    lastError = new Error(
      `unusable run for ${scenario.name}: ` +
      [...unexpected.map((key) => `missing ${key}`), ...contamination].join(', '),
    );
    await sleep(intervalMs);
  }
  throw lastError;
}

async function readDeviceIdentity(controller) {
  const lines = [
    'projectVersion\ttext_sensor\tOpenQuatt Version',
    'hardwareProfile\ttext_sensor\tOpenQuatt Hardware Profile',
    'uptime\ttext_sensor\tUptime readable',
    'heapFree\tsensor\tHeap Free',
    'heapMinFree\tsensor\tHeap Min Free',
    'heapLargestBlock\tsensor\tHeap Max Block',
    'psramFree\tsensor\tPSRAM Free',
  ];
  const { response } = await postEntities(controller, 'state', lines);
  return JSON.parse(response.body);
}

async function main() {
  const options = parseArgs(process.argv.slice(2));
  if (options.help) {
    console.log(usage());
    return;
  }
  const startedAt = new Date().toISOString();
  const runDir = path.join(options.outputRoot, startedAt.replace(/[:.]/g, '-'));
  await mkdir(path.join(runDir, 'responses'), { recursive: true });
  await mkdir(path.join(runDir, 'traces'), { recursive: true });
  await mkdir(path.join(runDir, 'runs'), { recursive: true });

  const definitions = await loadDefinitions();
  const identity = await readDeviceIdentity(options.controller);
  if (identity.entities?.hardwareProfile?.value !== 'heatpump_controller_q') {
    throw new Error('controller does not report the heatpump_controller_q hardware profile');
  }

  let preflightResult;
  if (options.preflightCache) {
    try {
      preflightResult = JSON.parse(await readFile(options.preflightCache, 'utf8'));
      preflightResult.resolved = new Map(preflightResult.resolved);
    } catch (error) {
      if (error.code !== 'ENOENT' || options.skipPreflight) throw error;
    }
  }
  if (!preflightResult) preflightResult = await preflight(options.controller, definitions);
  if (!options.skipPreflight) {
    const cachePath = options.preflightCache ?? path.join(runDir, 'preflight.json');
    await mkdir(path.dirname(cachePath), { recursive: true });
    await writeFile(cachePath, JSON.stringify({
      resolved: [...preflightResult.resolved.entries()],
      missing: preflightResult.missing,
    }, null, 2));
    if (!options.preflightCache) console.log(`preflight cache: ${cachePath}`);
  }

  const scenarios = buildScenarios(preflightResult.resolved);
  for (const scenario of scenarios) {
    if (scenario.keys.length === 0) throw new Error(`scenario ${scenario.name} has no resolved entities`);
  }

  await writeFile(path.join(runDir, 'plan.json'), JSON.stringify({
    startedAt,
    controller: options.controller,
    repeats: options.repeats,
    intervalMs: options.intervalMs,
    appBodyLimitChars: APP_BODY_LIMIT_CHARS,
    serverBodyLimitChars: SERVER_BODY_LIMIT_CHARS,
    identity,
    resolvedEntityCount: preflightResult.resolved.size,
    preflightMissingCount: preflightResult.missing.length,
    scenarios: scenarios.map((scenario) => ({
      ...scenario,
      lines: scenarioLines(scenario, preflightResult.resolved),
    })),
  }, null, 2));

  const runs = [];
  for (const scenario of scenarios) {
    for (let repeat = 1; repeat <= options.repeats; repeat += 1) {
      const run = await runScenario({
        controller: options.controller,
        scenario,
        resolved: preflightResult.resolved,
        repeat,
        intervalMs: options.intervalMs,
        outputDir: runDir,
      });
      runs.push(run);
      console.log(
        `${scenario.name} r${repeat}: status=${run.status} lines=${run.request.lines} ` +
        `bytes=${run.response.bytes} internal_drop=${run.summary.internal_drop_vs_probe} ` +
        `build_us=${run.summary.entity_stats.build_us} missing=${run.response.missing.length}`,
      );
    }
  }

  const aggregateResult = aggregate(runs);
  await writeFile(path.join(runDir, 'summary.json'), JSON.stringify({
    startedAt,
    finishedAt: new Date().toISOString(),
    controller: options.controller,
    identity,
    repeats: options.repeats,
    intervalMs: options.intervalMs,
    runs,
    aggregate: aggregateResult,
  }, null, 2));
  console.log(`summary: ${path.join(runDir, 'summary.json')}`);
}

main().catch((error) => {
  console.error(error.stack ?? error.message);
  process.exitCode = 1;
});
