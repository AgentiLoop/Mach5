// What a page's clock and its timers do: run.c calls `clock` with no function below it, until it says that it is done.
let n = 0, T = 0; const timers = new Map(), turns = [0, 0, 0]; let count = 0;
const start = (call, pause) => { timers.set(++count, { call, pause, moment: T + pause, values: [] }); };
turns.map((_, which) => start(() => turns[which]++, 4 + which * .5));
start(() => { console.log("turns", turns); }, 300); start(() => { n = 1; }, 3000);
globalThis.clock = () => { const now = T; let next = null; for (const [number, one] of timers) if (!next || one.moment < next.moment) next = one;
  if (next.moment <= now) { next.moment = Math.max(now, next.moment + next.pause); next.call.apply(null, next.values); return n; }
  T += Math.ceil(next.moment - now); return n; };
