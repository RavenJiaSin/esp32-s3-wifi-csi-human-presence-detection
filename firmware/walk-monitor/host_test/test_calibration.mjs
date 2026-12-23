// Tests the calibration arithmetic inside main/index.html: node --test test_calibration.mjs
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const page = readFileSync(new URL("../main/index.html", import.meta.url), "utf8");
const block = page.match(/<script id="calibration-core">([\s\S]*?)<\/script>/);
assert.ok(block, "index.html has no calibration-core script");
const core = vm.runInNewContext(
  `${block[1]}\n({ decide, tally, suggest, beginStep, collectStep, completeWindows, CAL })`);
const plain = value => JSON.parse(JSON.stringify(value));  // objects from the vm have other prototypes

const windows = (n, score, csi) => Array.from({ length: n }, (_, i) => ({ score: score(i), csi: csi(i) }));
const status = (t, uptime, make = () => ({ score: 0.1, csi: 0.002 })) => ({
  uptime_s: uptime,
  windows: Array.from({ length: 60 }, (_, i) => t - 2 * (59 - i)).filter(x => x >= 0)
    .map(x => ({ t: x, bins: 20, ...make(x) })),
});

test("decide follows the board's three modes and counts a score at the threshold", () => {
  const at = (mode, score, csi) => core.decide({ mode, threshold_db: 0.4, csi_threshold: 0.0032 }, { score, csi });
  assert.deepEqual(["both", "either", "rssi"].map(m => at(m, 0.4, 0.0032)), [true, true, true]);
  assert.deepEqual(["both", "either", "rssi"].map(m => at(m, 0.5, 0.001)), [false, true, true]);
  assert.deepEqual(["both", "either", "rssi"].map(m => at(m, 0.1, 0.005)), [false, true, false]);
});

test("tally counts missed walking and false alarms, still separately from empty", () => {
  const steps = {
    empty: windows(4, i => i === 0 ? 1 : 0, () => 0), still: windows(6, i => i < 2 ? 1 : 0, () => 0),
    walk: windows(5, i => i === 0 ? 0 : 1, () => 0),
  };
  const result = plain(core.tally({ mode: "rssi", threshold_db: 0.5, csi_threshold: 1 }, steps));
  assert.deepEqual(result, { missed: 1, walk: 5, alarms: { empty: 1, still: 2 }, quiet: 10, error: (1 / 5 + 3 / 10) / 2 });
});

test("cleanly separated scores give no errors and a threshold in the middle of the gap", () => {
  const steps = {
    empty: windows(30, i => 0.05 * (i % 3), () => 0.002), still: windows(30, i => 0.1 * (i % 3), () => 0.0022),
    walk: windows(30, i => 0.6 + 0.05 * (i % 4), () => 0.004),
  };
  const { options } = core.suggest(steps);
  for (const option of options) assert.equal(option.counts.error, 0, option.rule.mode);
  const rssi = options.find(o => o.rule.mode === "rssi");
  assert.equal(rssi.rule.threshold_db, 0.4);
});

test("both is recommended when each signal alone raises false alarms", () => {
  const steps = {
    empty: windows(30, i => i % 5 === 0 ? 0.9 : 0.1, () => 0.002),
    still: windows(30, () => 0.1, i => i % 5 === 0 ? 0.006 : 0.002),
    walk: windows(30, i => 0.8 + 0.01 * (i % 3), i => 0.005 + 0.0001 * (i % 3)),
  };
  const result = core.suggest(steps);
  assert.equal(result.best.rule.mode, "both");
  assert.equal(result.best.counts.error, 0);
  assert.equal(result.separable, true);
});

test("RSSI alone is recommended when CSI carries no information", () => {
  const steps = {
    empty: windows(30, () => 0.1, i => 0.002 + 0.0001 * (i % 10)),
    still: windows(30, () => 0.2, i => 0.002 + 0.0001 * (i % 10)),
    walk: windows(30, () => 0.8, i => 0.002 + 0.0001 * (i % 10)),
  };
  assert.equal(core.suggest(steps).best.rule.mode, "rssi");
});

test("scores that overlap completely are reported as not separable", () => {
  const same = () => windows(30, i => 0.1 * (i % 6), i => 0.002 + 0.0001 * (i % 7));
  assert.equal(core.suggest({ empty: same(), still: same(), walk: same() }).separable, false);
  const flat = () => windows(30, () => 0, () => 0.002);
  assert.equal(core.suggest({ empty: flat(), still: flat(), walk: flat() }).separable, false);
});

test("a few extreme CSI scores while walking do not move the thresholds", () => {
  const steps = extreme => ({
    empty: windows(30, i => 0.05 * (i % 3), i => 0.002 + 0.00001 * i), still: windows(30, i => 0.1 * (i % 3), () => 0.0022),
    walk: windows(30, i => 0.6 + 0.05 * (i % 4), i => i >= 22 && extreme ? 0.875 : 0.004 + 0.00001 * i),
  });
  const rules = extreme => plain(core.suggest(steps(extreme)).options.map(o => o.rule));
  assert.deepEqual(rules(true), rules(false));
});

test("each threshold also separates by itself when the other signal already would", () => {
  const steps = {
    empty: windows(30, i => 0.05 * (i % 3), i => 0.0024 + 0.00002 * i),
    still: windows(30, i => 0.08 * (i % 4), i => 0.0025 + 0.00002 * i),
    walk: windows(30, i => 0.6 + 0.15 * (i % 9), i => 0.0036 + 0.00004 * i),
  };
  for (const { rule } of core.suggest(steps).options) {
    assert.equal(rule.threshold_db, 0.42, rule.mode);
    if (rule.mode !== "rssi") assert.equal(rule.csi_threshold, 0.00334, rule.mode);
  }
});

test("thresholds fit the settings form: 0.01 steps inside the accepted range", () => {
  const steps = {
    empty: windows(30, () => 0, i => 0.00001 * (i % 3)), still: windows(30, () => 0, () => 0.00002),
    walk: windows(30, () => 0.0526, () => 0.00009),
  };
  for (const { rule } of core.suggest(steps).options) {
    assert.ok(rule.threshold_db >= 0.05 && rule.threshold_db <= 5);
    assert.ok(rule.csi_threshold >= 0.0001 && rule.csi_threshold <= 0.1);
    assert.equal(rule.threshold_db, Number(rule.threshold_db.toFixed(2)));
    assert.equal(rule.csi_threshold, Number(rule.csi_threshold.toFixed(5)));
  }
});

test("a step waits for the lead time, then keeps exactly one minute of windows", () => {
  const step = core.beginStep(status(200, 210));
  assert.equal(core.collectStep(step, status(210, 220)), "lead");
  assert.equal(step.windows.size, 0);
  let state;
  for (let t = 212; t <= 290; t += 2) state = core.collectStep(step, status(t, t + 10));
  assert.equal(state, "done");
  const times = [...step.windows.keys()];
  assert.equal(times.length, core.CAL.windows);
  assert.ok(times[0] >= 200 + 2 + core.CAL.lead_s, "starts only after the lead time");
  assert.equal(times.at(-1) - times[0], 58);
});

test("a page asleep for the whole step recovers it from the board's history", () => {
  const step = core.beginStep(status(200, 210));
  assert.equal(core.collectStep(step, status(290, 300)), "done");
  assert.equal(core.completeWindows(step).length, 30);
});

test("a step fails after a restart or with too few complete windows", () => {
  const restarted = core.beginStep(status(200, 210));
  assert.equal(core.collectStep(restarted, status(4, 12)), "restarted");
  const sparse = core.beginStep(status(200, 210));
  const gaps = x => x % 4 ? { score: null, csi: null } : { score: 0.1, csi: 0.002 };
  assert.equal(core.collectStep(sparse, status(290, 300, gaps)), "sparse");
  const overslept = core.beginStep(status(200, 210));
  assert.equal(core.collectStep(overslept, status(400, 410)), "sparse");
});
