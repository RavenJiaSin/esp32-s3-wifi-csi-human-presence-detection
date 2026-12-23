// Tests the calibration arithmetic inside main/index.html: node --test test_calibration.mjs
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const page = readFileSync(new URL("../main/index.html", import.meta.url), "utf8");
const block = page.match(/<script id="calibration-core">([\s\S]*?)<\/script>/);
assert.ok(block, "index.html has no calibration-core script");
const core = vm.runInNewContext(
  `${block[1]}\n({ compareCsi, separation, decide, tally, suggest, beginStep, collectStep, completeWindows, CAL })`);
const plain = value => JSON.parse(JSON.stringify(value));  // objects from the vm have other prototypes

const windows = (n, score, csi) => Array.from({ length: n }, (_, i) => ({ score: score(i), csi: csi(i) }));
const status = (t, uptime, make = () => ({ score: 0.1, csi: 0.02 })) => ({
  uptime_s: uptime,
  windows: Array.from({ length: 60 }, (_, i) => t - 2 * (59 - i)).filter(x => x >= 0)
    .map(x => ({ t: x, bins: 20, ...make(x) })),
});

test("decide follows the board's four modes and counts a score at the threshold", () => {
  const at = (mode, score, csi) => core.decide({ mode, threshold_db: 0.4, csi_threshold: 0.025 }, { score, csi });
  const modes = ["both", "either", "rssi", "csi"];
  assert.deepEqual(modes.map(m => at(m, 0.4, 0.025)), [true, true, true, true]);
  assert.deepEqual(modes.map(m => at(m, 0.5, 0.01)), [false, true, true, false]);
  assert.deepEqual(modes.map(m => at(m, 0.1, 0.05)), [false, true, false, true]);
});

test("tally counts missed walking and false alarms", () => {
  const steps = {
    idle: windows(10, i => i < 3 ? 1 : 0, () => 0),
    walk: windows(5, i => i === 0 ? 0 : 1, () => 0),
  };
  const result = plain(core.tally({ mode: "rssi", threshold_db: 0.5, csi_threshold: 1 }, steps));
  assert.deepEqual(result, { missed: 1, walk: 5, alarms: 3, idle: 10, error: (1 / 5 + 3 / 10) / 2 });
});

test("cleanly separated scores give no errors and a threshold in the middle of the gap", () => {
  const steps = {
    idle: windows(30, i => 0.1 * (i % 3), i => 0.02 + 0.002 * (i % 2)),
    walk: windows(30, i => 0.6 + 0.05 * (i % 4), () => 0.04),
  };
  const { options } = core.suggest(steps);
  for (const option of options) assert.equal(option.counts.error, 0, option.rule.mode);
  const rssi = options.find(o => o.rule.mode === "rssi");
  assert.equal(rssi.rule.threshold_db, 0.4);
});

test("both is recommended when each signal alone raises false alarms", () => {
  const steps = {
    idle: windows(30, i => i % 5 === 0 ? 0.9 : 0.1, i => i % 5 === 1 ? 0.06 : 0.02),
    walk: windows(30, i => 0.8 + 0.01 * (i % 3), i => 0.05 + 0.001 * (i % 3)),
  };
  const result = core.suggest(steps);
  assert.equal(result.best.rule.mode, "both");
  assert.equal(result.best.counts.error, 0);
  assert.equal(result.separable, true);
});

test("RSSI alone is recommended when CSI carries no information", () => {
  const steps = {
    idle: windows(30, i => i % 2 ? 0.1 : 0.2, i => 0.02 + 0.001 * (i % 10)),
    walk: windows(30, () => 0.8, i => 0.02 + 0.001 * (i % 10)),
  };
  assert.equal(core.suggest(steps).best.rule.mode, "rssi");
});

test("CSI alone is recommended when RSSI carries no information", () => {
  const rssi = i => 0.1 * (i % 6);
  const { best } = core.suggest({ idle: windows(30, rssi, () => 0.02), walk: windows(30, rssi, () => 0.06) });
  assert.equal(best.rule.mode, "csi");
  assert.equal(best.rule.csi_threshold, 0.04);
  assert.equal(best.counts.error, 0);
});

test("scores that overlap completely are reported as not separable", () => {
  const same = () => windows(30, i => 0.1 * (i % 6), i => 0.02 + 0.001 * (i % 7));
  assert.equal(core.suggest({ idle: same(), walk: same() }).separable, false);
  const flat = () => windows(30, () => 0, () => 0.02);
  assert.equal(core.suggest({ idle: flat(), walk: flat() }).separable, false);
});

test("a few extreme CSI scores while walking do not move the thresholds", () => {
  const steps = extreme => ({
    idle: windows(30, i => 0.1 * (i % 3), i => 0.02 + 0.0001 * i),
    walk: windows(30, i => 0.6 + 0.05 * (i % 4), i => i >= 22 && extreme ? 0.4 : 0.04 + 0.0001 * i),
  });
  const rules = extreme => plain(core.suggest(steps(extreme)).options.map(o => o.rule));
  assert.deepEqual(rules(true), rules(false));
});

test("each threshold also separates by itself when the other signal already would", () => {
  const steps = {
    idle: windows(30, i => 0.08 * (i % 4), i => 0.025 + 0.0002 * i),
    walk: windows(30, i => 0.6 + 0.15 * (i % 9), i => 0.036 + 0.0004 * i),
  };
  for (const { rule } of core.suggest(steps).options) {
    if (rule.mode !== "csi") assert.equal(rule.threshold_db, 0.42, rule.mode);
    if (rule.mode !== "rssi") assert.equal(rule.csi_threshold, 0.0334, rule.mode);
  }
});

test("thresholds fit the settings form: 0.01 steps inside the accepted range", () => {
  const steps = {
    idle: windows(30, () => 0, i => 0.00001 * (i % 3)),
    walk: windows(30, () => 0.0526, () => 0.00009),
  };
  for (const { rule } of core.suggest(steps).options) {
    assert.ok(rule.threshold_db >= 0.05 && rule.threshold_db <= 5);
    assert.ok(rule.csi_threshold >= 0.0001 && rule.csi_threshold <= 0.5);
    assert.equal(rule.threshold_db, Number(rule.threshold_db.toFixed(2)));
    assert.equal(rule.csi_threshold, Number(rule.csi_threshold.toFixed(4)));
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

test("separation is 1 for scores apart, a half for equal ones", () => {
  assert.equal(core.separation([1, 2], [3, 4]), 1);
  assert.equal(core.separation([1, 1], [1, 1]), 0.5);
  assert.equal(core.separation([1, 3], [2, 4]), 0.75);
});

test("a CSI score only wins the comparison when the difference is beyond chance", () => {
  const mixed = i => 0.02 + 0.001 * (i * 7 % 30);
  const steps = (idle, walk) => ({
    idle: Array.from({ length: 30 }, (_, i) => ({ score: 0, csi: mixed(i), steady: idle(i) })),
    walk: Array.from({ length: 30 }, (_, i) => ({ score: 1, csi: mixed(i + 1), steady: walk(i) })),
  });
  const clear = plain(core.compareCsi(steps(i => 0.01 + 0.0001 * i, i => 0.03 + 0.0001 * i)));
  assert.equal(clear.steady, 1);
  assert.equal(clear.better, "steady");
  const worse = plain(core.compareCsi(steps(i => 0.03 + 0.0001 * i, i => 0.01 + 0.0001 * i)));
  assert.equal(worse.better, "csi");
  const same = plain(core.compareCsi(steps(mixed, i => mixed(i + 1))));
  assert.equal(same.csi, same.steady);
  assert.equal(same.better, null);
});

test("the expected errors come from windows that did not choose the thresholds", () => {
  const steps = {
    idle: windows(30, i => 0.1 * (i % 3), () => 0.02), walk: windows(30, i => 0.6 + 0.05 * (i % 4), () => 0.04),
  };
  const clean = core.suggest(steps).best.expected;
  assert.deepEqual(plain(clean), { missed: 0, walk: 30, alarms: 0, idle: 30, error: 0 });

  // Scores without any difference between the steps: a threshold picked on them still looks better than chance.
  const noise = shift => i => ((i * 37 + shift) % 61) / 61;
  const { best, separable } = core.suggest({
    idle: windows(30, noise(5), i => 0.05 * noise(11)(i)), walk: windows(30, noise(23), i => 0.05 * noise(41)(i)),
  });
  assert.ok(best.expected.error > best.error + 0.05, `${best.expected.error} against ${best.error}`);
  assert.equal(best.expected.walk, 30);
  assert.equal(best.expected.idle, 30);
  assert.equal(separable, false);
});

test("a site is refused when only the chosen windows make it look usable", () => {
  let seed = 3, refused = 0;
  const random = () => (seed = seed * 48271 % 2147483647) / 2147483647;
  for (let n = 0; n < 12; n++) {
    const steps = {
      idle: windows(30, () => 0.4 * random(), () => 0.03 * random()),
      walk: windows(30, () => 0.12 + 0.4 * random(), () => 0.008 + 0.03 * random()),
    };
    const { best, separable } = core.suggest(steps);
    assert.equal(separable, best.expected.error <= core.CAL.max_error);
    if (best.error <= core.CAL.max_error && !separable) refused++;
  }
  assert.ok(refused > 0);
});
