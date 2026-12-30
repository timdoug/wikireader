// Milliseconds for small loops, each over one part of the engine.
const benchmarks = {
  calls() { function f(n) { return n < 2 ? n : f(n - 1) + f(n - 2); } return f(18); },
  integers() { let s = 0; for (let i = 0; i < 60000; i++) s = (s + i * 7) & 0xffff; return s; },
  doubles() { let x = 0.5; for (let i = 0; i < 30000; i++) x = 3.7 * x * (1 - x); return x; },
  properties() { const o = { a: 1, b: 2, c: 0 }; for (let i = 0; i < 20000; i++) o.c = o.a + o.b + o.c; return o.c; },
  arrays() { const a = []; for (let i = 0; i < 10000; i++) a.push(i); let s = 0; for (const v of a) s += v; return s; },
  strings() { let s = ""; for (let i = 0; i < 3000; i++) s += String.fromCharCode(97 + i % 26); return s.split("a").length; },
  regexp() { let n = 0; for (let i = 0; i < 300; i++) if (/(\d+)-(\w+)/.test("item 12-ab" + i)) n++; return n; },
};
for (const [name, run] of Object.entries(benchmarks)) {
  const start = Date.now();
  const result = run();
  print(name.padEnd(11), String(Date.now() - start).padStart(6), "ms ", result);
}
