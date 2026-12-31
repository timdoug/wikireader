// Prints the results of many small functions over edge values. The output has
// to be the same with and without Ion:
//
//   js --no-ion ion.js; js --ion-eager --ion-offthread-compile=off ion.js
//
// The arguments K N run part K of N, and a third argument selects the functions
// with a name that matches a regular expression.
const [part, parts] = scriptArgs.length ? scriptArgs.map(Number) : [0, 1];
const filter = new RegExp(scriptArgs[2] ?? "");
let index = 0;
const ints = [0, 1, -1, 2, -2, 3, 7, -7, 10, 100, 31, 32, 33, 255, 256, -128,
  65535, -65536, 46341, 0x7ffffff, 0x3fffffff, 0x40000000, -0x40000000,
  0x7ffffffe, 0x7fffffff, -0x7fffffff, -0x80000000];
const doubles = [0, -0, 0.5, -0.5, 1, -1, 1.5, 2.5, -2.5, 0.1, 3.7, 254.5, 255,
  255.5, 1e10, -1e10, 4294967295, 4294967296.5, 2147483647.5, -2147483648.5,
  2 ** 53, 2 ** 84, 1e300, -1e300, 5e-324, Infinity, -Infinity, NaN];
const bigs = [0n, 1n, -1n, 2n, 5n, -7n, 1000n, 0x7fffffffn, -0x80000000n,
  0xffffffffn, 1n << 32n, 0x123456789abcdefn, (1n << 63n) - 1n, -(1n << 63n),
  1n << 64n, (1n << 64n) + 3n];
const consts = [0, 1, -1, 2, -2, 3, -3, 4, 5, 6, 7, -7, 8, 9, 10, 12, 25, 31, 63,
  64, 100, 125, 255, 625, 641, 1000, 4096, 65535, 1000003, 0x40000000,
  0x7fffffff, -0x80000000];

const show = v => Object.is(v, -0) ? "-0" : typeof v === "bigint" ? v + "n" : String(v);
let hash = 0, count = 0;
function record(v) {
  for (const c of show(v)) hash = (Math.imul(hash, 31) + c.charCodeAt(0)) | 0;
  count++;
}
// A new function for each group of values keeps the types stable.
function run(name, params, body, lists) {
  if (!filter.test(name) || index++ % parts !== part) return;
  hash = count = 0;
  const f = new Function(params, body);
  const call = (...args) => {
    let r;
    try { r = f(...args); } catch (e) { r = e.constructor.name; }
    record(r);
  };
  for (let i = 0; i < 4; i++) {
    for (const a of lists[0]) {
      if (!lists[1]) call(a);
      else for (const b of lists[1]) call(a, b);
    }
  }
  print(name.padEnd(28), count, (hash >>> 0).toString(16));
}

const binary = ["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", ">>>",
  "<", "<=", ">", ">=", "==", "===", "!=", "!=="];
for (const op of binary) {
  run(`int ${op}`, "a, b", `return a ${op} b`, [ints, ints]);
  run(`int|0 ${op}`, "a, b", `return (a ${op} b) | 0`, [ints, ints]);
  run(`small ${op}`, "a, b", `return (a & 1023) ${op} (b & 1023)`, [ints, ints]);
  run(`double ${op}`, "a, b", `return a ${op} b`, [doubles, doubles]);
  run(`fround ${op}`, "a, b", `a = Math.fround(a); b = Math.fround(b); return Math.fround(a ${op} b)`, [doubles, doubles]);
  run(`branch ${op}`, "a, b", `if (a ${op} b) return 1; return 2`, [doubles, doubles]);
  run(`mixed ${op}`, "a, b", `return a ${op} b`, [ints, doubles]);
}
// Repeated inputs share a slot. Keep the dividend live across unsigned
// division too, so the result can reuse the divisor's register.
for (const op of ["+", "-", "*", "/"]) {
  run(`double same ${op}`, "a", `return a ${op} a`, [doubles]);
  run(`fround same ${op}`, "a", `a = Math.fround(a); return Math.fround(a ${op} a)`, [doubles]);
}
for (const op of ["/", "%"]) {
  run(`uint ${op}`, "a, b", `return ((a >>> 0) ${op} (b >>> 0)) >>> 0`, [ints, ints]);
  run(`uint same ${op}`, "a", `return ((a >>> 0) ${op} (a >>> 0)) | 0`, [ints]);
  run(`uint keep lhs ${op}`, "a, b", `return ((a >>> 0) ${op} (b >>> 0)) ^ a`, [ints, ints]);
}
run("uint / exact", "a, b", "return (a >>> 0) / (b >>> 0)", [ints, ints]);
run("uint % exact", "a, b", "return (a >>> 0) % (b >>> 0)", [ints, ints]);
for (const op of ["+", "-", "*", "/", "%", "&", "<<", ">>", ">>>", "<", "=="]) {
  for (const c of consts) {
    run(`a ${op} ${c}`, "a", `return a ${op} (${c})`, [ints]);
    run(`(a ${op} ${c})|0`, "a", `return (a ${op} (${c})) | 0`, [ints]);
    run(`${c} ${op} a`, "a", `return (${c}) ${op} a`, [ints]);
    run(`(a & 0xffff) ${op} ${c}`, "a", `return (a & 0xffff) ${op} (${c})`, [ints]);
  }
}
run("multiples / 10", "a", "return (a * 10 | 0) / 10", [ints]);
run("a + a", "a", "return a + a", [ints]);
run("a - a", "a", "return a - a", [ints]);
run("a * a", "a", "return a * a", [ints]);
run("overflow keeps input", "a, b", "var r = a + b; return r + a * 3 + b", [ints, ints]);
run("add used later", "a, b", "a = a + b; return [a, b, a - b].join()", [ints, ints]);

for (const e of ["-a", "~a", "!a", "a | 0", "a >>> 0", "a ? 1 : 2", "a + ''",
  "Math.abs(a)", "Math.sqrt(a)", "Math.floor(a)", "Math.ceil(a)", "Math.round(a)",
  "Math.trunc(a)", "Math.sign(a)", "Math.fround(a)", "Math.clz32(a)",
  "Math.pow(a, 0.5)", "Math.pow(a, 2)", "Math.pow(a, 3)", "Math.sin(a)",
  "Math.sqrt(Math.fround(a))", "Math.floor(Math.fround(a))",
  "Math.round(Math.fround(a))", "Math.ceil(Math.fround(a))",
  "~~Math.fround(a)", "-Math.fround(a)", "!Math.fround(a)",
  "Math.log(a)", "Math.exp(a)", "Number.isInteger(a)"]) {
  run(`int ${e}`, "a", `return ${e}`, [ints]);
  run(`double ${e}`, "a", `return ${e}`, [doubles]);
}
run("2 ** a", "a", "a &= 63; return 2 ** a", [ints]);
run("a ** b", "a, b", "a &= 15; b &= 15; return a ** b", [ints, ints]);
run("Math.imul", "a, b", "return Math.imul(a, b)", [ints, ints]);
// Keep both register widths live across calls and force double spills.
run("FP calls and spills", "x", `
  let a = x + 0.1, b = x - 0.2, c = x * 0.3, d = x / 0.4,
      e = x + 0.5, f = x - 0.6, g = x * 0.7, h = x / 0.8,
      i = x + 0.9, j = x - 1.1, k = x * 1.2, l = x / 1.3,
      m = Math.fround(x + 1.4), n = Math.fround(x - 1.5);
  let y = Math.sqrt(a * a + b * b), z = Math.sin(c);
  return y + z + a - b + c - d + e - f + g - h + i - j + k - l +
         Math.fround(m * n)`, [doubles]);

// Swap the argument order between calls and keep both results live.
run("FP native arguments", "a, b", `
  let x = Math.atan2(a, b), y = Math.atan2(b, a);
  return Math.hypot(y, x, a, b) + x - y`, [doubles, doubles]);
run("Math.atan2", "a, b", "return Math.atan2(a, b)", [doubles, doubles]);
run("Math.hypot", "a, b", "return Math.hypot(a, b)", [doubles, doubles]);
for (const f of ["min", "max"]) {
  run(`int ${f}`, "a, b", `return Math.${f}(a, b)`, [ints, ints]);
  run(`double ${f}`, "a, b", `return Math.${f}(a, b)`, [doubles, doubles]);
  run(`fround ${f}`, "a, b", `return Math.${f}(Math.fround(a), Math.fround(b))`, [doubles, doubles]);
  run(`int ${f} 5`, "a", `return Math.${f}(a, 5)`, [ints]);
}
run("rotate", "a, b", "return (a << (b & 31)) | (a >>> (32 - (b & 31)))", [ints, ints]);

for (const op of ["+", "-", "*", "/", "%", "&", "|", "^", "<", "==", ">="]) {
  run(`bigint ${op}`, "a, b", `return a ${op} b`, [bigs, bigs]);
  run(`asIntN(64) ${op}`, "a, b", `return BigInt.asIntN(64, BigInt.asIntN(64, a) ${op} BigInt.asIntN(64, b))`, [bigs, bigs.filter(b => b)]);
  run(`asUintN(64) ${op}`, "a, b", `return BigInt.asUintN(64, BigInt.asUintN(64, a) ${op} BigInt.asUintN(64, b))`, [bigs, bigs.filter(b => b)]);
  run(`asIntN(32) ${op}`, "a, b", `return BigInt.asIntN(32, BigInt.asIntN(32, a) ${op} BigInt.asIntN(32, b))`, [bigs, bigs.filter(b => b)]);
}
const counts = [0n, 1n, 5n, 31n, 32n, 33n, 63n, 64n, 65n, -1n, -33n];
for (const op of ["<<", ">>"]) {
  run(`bigint ${op}`, "a, b", `return a ${op} b`, [bigs, counts]);
  run(`asIntN(64) ${op}`, "a, b", `return BigInt.asIntN(64, BigInt.asIntN(64, a) ${op} b)`, [bigs, counts]);
  for (const c of [1n, 31n, 32n, 40n, 63n])
    run(`asIntN(64) ${op} ${c}`, "a", `return BigInt.asIntN(64, BigInt.asIntN(64, a) ${op} ${c}n)`, [bigs]);
}
for (const e of ["-a", "~a", "a * 8n", "a * 1000003n", "a + 0x100000001n", "Number(a)"])
  run(`asIntN(64) ${e}`, "a", `a = BigInt.asIntN(64, a); a = ${e}; return typeof a === "bigint" ? BigInt.asIntN(64, a) : a`, [bigs]);
run("Number -> BigInt64Array", "a", "var t = new BigInt64Array(1); t[0] = BigInt(a); return t[0]", [ints]);

for (const T of [Int8Array, Uint8Array, Uint8ClampedArray, Int16Array, Uint16Array,
  Int32Array, Uint32Array, Float32Array, Float64Array]) {
  const make = `var t = globalThis.${T.name}_t ??= new ${T.name}(8);`;
  run(`${T.name} int`, "a, b", `${make} t[b & 7] = a; return t[b & 7]`, [ints, ints]);
  run(`${T.name} double`, "a, b", `${make} t[b & 7] = a; return t[b & 7] + 1`, [doubles, ints]);
}
for (const T of [BigInt64Array, BigUint64Array]) {
  run(T.name, "a, b", `var t = globalThis.${T.name}_t ??= new ${T.name}(8); t[b & 7] = a; return t[b & 7] + t[1]`, [bigs, ints]);
}
for (const m of ["Int8", "Uint16", "Int32", "Uint32", "Float32", "Float64"])
  for (const little of [true, false])
    run(`DataView ${m} ${little}`, "a, b", `var v = globalThis.view ??= new DataView(new ArrayBuffer(32)); v.set${m}(b & 15, a, ${little}); return v.get${m}(b & 15, ${little})`, [doubles, ints]);
for (const T of ["Int8Array", "Uint8Array", "Int16Array", "Uint16Array", "Int32Array", "Uint32Array"]) {
  const make = `var t = globalThis.s${T} ??= new ${T}(new SharedArrayBuffer(64));`;
  for (const f of ["add", "sub", "and", "or", "xor", "exchange", "store"]) {
    run(`Atomics.${f} ${T}`, "a, b", `${make} return Atomics.${f}(t, b & 7, a)`, [ints, ints]);
    run(`Atomics.${f} ${T} effect`, "a, b", `${make} Atomics.${f}(t, b & 7, a); return Atomics.load(t, b & 7)`, [ints, ints]);
  }
  run(`Atomics.compareExchange ${T}`, "a, b", `${make} return Atomics.compareExchange(t, b & 7, t[b & 7], a)`, [ints, ints]);
}
for (const f of ["add", "sub", "and", "or", "xor", "exchange", "store"]) {
  const make = "var t = globalThis.sBig ??= new BigInt64Array(new SharedArrayBuffer(64));";
  run(`Atomics.${f} BigInt64`, "a, b", `${make} return Atomics.${f}(t, b & 7, a)`, [bigs, ints]);
  run(`Atomics.${f} BigInt64 effect`, "a, b", `${make} Atomics.${f}(t, b & 7, a); return Atomics.load(t, b & 7)`, [bigs, ints]);
}
run("Atomics.compareExchange BigInt64", "a, b", "var t = sBig; return Atomics.compareExchange(t, b & 7, t[b & 7], a)", [bigs, ints]);

const cases = Array.from({ length: 12 }, (_, i) => `case ${i - 2}: return ${i * 3};`).join(" ");
run("switch int", "a", `switch (a) { ${cases} default: return -5; }`, [ints]);
run("switch value", "a", `switch (a) { ${cases} default: return -5; }`, [[...ints, "1", null, 1.5, 3, -0, {}, undefined]]);

run("substr", "a, b", "return 'the quick brown fox jumps over the lazy dog'.substring(a & 31, b & 63)", [ints, ints]);
run("charCodeAt", "a, b", "return ('abc\\u1234def' + (b & 3)).charCodeAt(a & 7)", [ints, ints]);
run("compare strings", "a, b", "return ('x' + a) < ('x' + b)", [ints, ints]);
run("many live values", "a, b", `var c = a + 1 | 0, d = a ^ b, e = a & b, f = b - 1 | 0, g = a | b, h = a >> 1, i = b >> 1,
  j = c + d | 0, k = e + f | 0, l = g + h | 0, m = i + j | 0, n = a * 0.5, o = b * 0.25, p = n + o, q = n - o, r = p * q, s = p / 3,
  t = Math.sqrt(r * r), u = p + 1, v = q + 1; return [a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q,r,s,t,u,v].join()`, [ints, ints]);
