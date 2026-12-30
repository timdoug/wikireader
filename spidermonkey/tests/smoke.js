// Language and library features over each part of the C33 port: doubles,
// 64-bit integers, atomics, garbage collection, regular expressions, Intl.
const eq = (a, b) => { if (a !== b) throw new Error(`${a} !== ${b}`); };

eq(0.1 + 0.2, 0.30000000000000004);
eq(Math.sqrt(2) * Math.PI, 4.442882938158366);
eq(Math.sin(1e6), -0.34999350217129294);
eq(Math.fround(16777217), 16777216);
eq((-7) % 3, -1);
eq(2 ** 31 | 0, -2147483648);
eq((123.456).toFixed(2), "123.46");
eq(String(5e-324), "5e-324");
eq((2n ** 200n % 1000000007n).toString(), String(BigInt("1606938044258990275541962092341162602522202993782792835301376") % 1000000007n));
eq(BigInt.asIntN(64, 0xffffffffffffffffn), -1n);

const view = new DataView(new ArrayBuffer(16));
view.setFloat64(1, Math.E);
eq(view.getFloat64(1), Math.E);
eq(new Int32Array(new Float32Array([1]).buffer)[0], 0x3f800000);

const shared = new BigInt64Array(new SharedArrayBuffer(16));
Atomics.add(shared, 1, 1n << 40n);
eq(Atomics.compareExchange(shared, 1, 1n << 40n, 5n), 1n << 40n);
eq(Atomics.load(shared, 1), 5n);

let nodes = [];
for (let i = 0; i < 100000; i++) nodes[i % 1000] = { i, s: "n" + i, next: nodes[(i * 7) % 1000] };
gc();
eq(nodes[999].s, "n99999");

eq("2026-12-29".replace(/(\d+)-(\d+)-(\d+)/u, "$3.$2.$1"), "29.12.2026");
eq("ΑΣ".toLowerCase(), "ας");
eq(JSON.stringify({ a: [1, null, "é"], b: { c: 1.5 } }), '{"a":[1,null,"é"],"b":{"c":1.5}}');
eq([5, 1, 4].toSorted().join(), "1,4,5");

function* fib() { let [a, b] = [0, 1]; for (;;) { yield a; [a, b] = [b, a + b]; } }
eq(fib().drop(50).next().value, 12586269025);
class A { #x = 1; get x() { return this.#x; } }
class B extends A { get x() { return super.x + 1; } }
eq(new B().x, 2);

let depth = 0;
try { (function f() { depth++; f(); })(); } catch (e) { eq(e instanceof InternalError, true); }
eq(depth > 100, true);

let order = [];
(async () => { order.push(1); await null; order.push(3); })();
order.push(2);
drainJobQueue();
eq(order.join(), "1,2,3");

if (typeof Intl === "object")
  eq(new Intl.NumberFormat("de-DE").format(1234567.891), "1.234.567,891");
print("smoke: all passed");
