// Functions with more machine code than the 2 MB range of a branch with one
// prefix. The exit of the loop, the break and the catch are forward branches
// over the whole body, and the end of the loop is a backward branch.
function make(count, statement) {
  const lines = [];
  for (let i = 0; i < count; i++) lines.push(statement(i));
  return new Function("n, o", `let x = 1;
    try {
      for (let i = 0; i < n; i++) {
        if (x === 0.5) break;
        if (i === n - 1 && o.stop) throw x;
        ${lines.join("\n")}
      }
    } catch (e) { return ["caught", e, x].join(); }
    return x;`);
}
function check(name, actual, expected) {
  if (actual !== expected) throw new Error(`${name}: ${actual}, not ${expected}`);
}
for (const [count, loops] of [[100, 40], [4500, 40], [25000, 40]]) {
  const start = Date.now();
  const f = make(count, i => `x = (Math.imul(x, 31) + o.a + ${i}) | 0;`);
  let x = 1;
  for (let j = 0; j < loops; j++)
    for (let i = 0; i < count; i++) x = (Math.imul(x, 31) + 5 + i) | 0;
  for (let k = 0; k < 3; k++) check(count, f(loops, { a: 5 }), x);
  const [, thrown] = f(3, { a: 5, stop: true }).split(",");
  let y = 1;
  for (let j = 0; j < 2; j++)
    for (let i = 0; i < count; i++) y = (Math.imul(y, 31) + 5 + i) | 0;
  check(`${count} throw`, +thrown, y);
  print(count, "statements passed", Date.now() - start, "ms");
}

// One alternative of a regular expression is a failed match that jumps over
// the code of the alternative.
const words = [];
for (let i = 0; i < 12000; i++) words.push(`${(i * 7919 % 100003).toString(36)}[x-z]+(?:a|b)${i}`);
const start = Date.now();
const regexp = new RegExp(`^(?:${words.join("|")})$`);
for (let k = 0; k < 3; k++) {
  const i = 11999 - k;
  const text = `${(i * 7919 % 100003).toString(36)}xyb${i}`;
  check("regexp", regexp.test(text) && !regexp.test(text + "?"), true);
}
print("regexp passed", Date.now() - start, "ms");
