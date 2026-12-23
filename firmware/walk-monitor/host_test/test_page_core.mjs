// Tests the page's own arithmetic inside main/index.html: node --test test_page_core.mjs
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const page = readFileSync(new URL("../main/index.html", import.meta.url), "utf8");
const block = page.match(/<script id="page-core">([\s\S]*?)<\/script>/);
assert.ok(block, "index.html has no page-core script");
const core = vm.runInNewContext(`${block[1]}\n({ duration, activityColumns, activityTotals, csvText, newWindows, walkBegan })`);
const plain = value => JSON.parse(JSON.stringify(value));  // objects from the vm have other prototypes

const HOUR = 3600e3;
const activity = (first, walking_s, uptime_s, more = {}) => ({
  bin_s: 600, first, uptime_s, walking_s, sensed_s: walking_s.map(() => 600), starts: walking_s.map(w => w ? 1 : 0), ...more,
});

test("durations use at most two units", () => {
  assert.equal(core.duration(9.4), "9 秒");
  assert.equal(core.duration(59.7), "1 分 0 秒");
  assert.equal(core.duration(125), "2 分 5 秒");
  assert.equal(core.duration(3 * 3600 + 5 * 60 + 40), "3 小時 5 分");
  assert.equal(core.duration(2 * 86400 + 3600), "2 天 1 小時");
});

test("activity columns end at the present and put each bin at its clock time", () => {
  // Up for 25 minutes: bins 0 and 1 are finished, bin 2 is half way.
  const now = 100 * HOUR;
  const columns = plain(core.activityColumns(activity(0, [60, 0, 30], 1500), now, 1));
  assert.equal(columns.length, 144);
  assert.deepEqual(columns.slice(0, 141).filter(c => c.sensed_s), []);
  const last = columns.at(-1);
  assert.equal(last.from, now - 300e3);
  assert.equal(last.to, now + 300e3);
  assert.deepEqual(columns.slice(-3).map(c => c.walking_s), [60, 0, 30]);
  assert.equal(columns[0].to - columns[0].from, 600e3);
});

test("grouped columns add up and lose nothing", () => {
  const data = activity(0, Array.from({ length: 144 }, (_, i) => i), 144 * 600 - 1);
  const columns = plain(core.activityColumns(data, 100 * HOUR, 3));
  assert.equal(columns.length, 48);
  assert.equal(columns[0].walking_s, 0 + 1 + 2);
  assert.equal(columns.reduce((sum, c) => sum + c.walking_s, 0), 143 * 144 / 2);
  assert.equal(columns[0].sensed_s, 1800);
  assert.equal(columns[0].to - columns[0].from, 1800e3);
});

test("totals cover every bin", () => {
  const totals = plain(core.activityTotals(activity(3, [60, 0, 30], 1500, { sensed_s: [600, 500, 40], starts: [2, 0, 1] })));
  assert.deepEqual(totals, { walking_s: 90, sensed_s: 1140, starts: 3 });
});

test("CSV quotes what needs it and starts with a mark that makes Excel read UTF-8", () => {
  assert.equal(core.csvText([["時間", "a,b"], ['say "hi"', 1.5], [null, "x\ny"]]),
    '\ufeff時間,"a,b"\r\n"say ""hi""",1.5\r\n,"x\ny"\r\n');
});

test("only windows that were not seen before are new, also after a restart", () => {
  const status = (uptime_s, ...times) => ({ uptime_s, windows: times.map(t => ({ t })) });
  const seen = { uptime: 0, t: -1 };
  const take = d => plain(core.newWindows(seen, d)).map(w => w.t);
  assert.deepEqual(take(status(10, 0, 2, 4)), [0, 2, 4]);
  assert.deepEqual(take(status(11, 0, 2, 4)), []);
  assert.deepEqual(take(status(15, 2, 4, 6, 8)), [6, 8]);
  assert.deepEqual(take(status(5, 0)), [0], "the board restarted");
  assert.deepEqual(take(status(8, 0, 2)), [2]);
});

test("walking that began and ended between two updates still counts", () => {
  const seen = { uptime: 0, seq: null };
  const status = (uptime_s, ...types) => ({
    uptime_s, events: types.map((type, i) => ({ seq: i + 1, type })).reverse(),
  });
  const began = d => core.walkBegan(seen, d);
  assert.equal(began(status(50, "walk_started")), false, "it began before the page was opened");
  assert.equal(began(status(51, "walk_started")), false);
  assert.equal(began(status(60, "walk_started", "walk_stopped")), false);
  assert.equal(began(status(120, "walk_started", "walk_stopped", "walk_started", "walk_stopped")), true);
  assert.equal(began(status(121, "walk_started", "walk_stopped", "walk_started", "walk_stopped")), false);
  assert.equal(began(status(5)), false, "the board restarted");
  assert.equal(began(status(20, "walk_started")), true, "event numbers start again at 1");
});

/* Runs the script in the page's head as a browser with this saved choice and system setting would. */
function openTheme(saved, systemDark) {
  const script = page.match(/<script id="theme-core">([\s\S]*?)<\/script>/);
  assert.ok(script, "index.html has no theme-core script");
  const store = new Map(saved === null ? [] : [["walk-theme", saved]]);
  const system = { matches: systemDark, addEventListener: (_, f) => { system.changed = f; } };
  const document = { documentElement: { dataset: {} } };
  const localStorage = saved === "blocked"
    ? { getItem() { throw new Error("blocked"); }, setItem() { throw new Error("blocked"); } }
    : { getItem: key => store.get(key) ?? null, setItem: (key, value) => store.set(key, value) };
  const theme = vm.runInNewContext(`${script[1]}\ntheme`, { document, localStorage, matchMedia: () => system });
  return { theme, store, system, shown: () => document.documentElement.dataset.theme };
}

test("the appearance follows the system until the user chooses one", () => {
  assert.equal(openTheme(null, true).shown(), "dark");
  assert.equal(openTheme(null, false).shown(), "light");
  assert.equal(openTheme("light", true).shown(), "light");
  assert.equal(openTheme("dark", false).shown(), "dark");
  assert.equal(openTheme("nonsense", true).shown(), "dark");
  assert.equal(openTheme("blocked", true).shown(), "dark");
});

test("choosing an appearance applies at once and is remembered", () => {
  const p = openTheme(null, true);
  p.theme.choose("light");
  assert.equal(p.shown(), "light");
  assert.equal(p.store.get("walk-theme"), "light");
  p.theme.choose("system");
  assert.equal(p.shown(), "dark");
  p.system.matches = false;
  p.system.changed();
  assert.equal(p.shown(), "light", "a change of the system setting is followed");
  const blocked = openTheme("blocked", false);
  blocked.theme.choose("dark");
  assert.equal(blocked.shown(), "dark");
});
