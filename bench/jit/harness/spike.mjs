// Spike module: an ES module with top-level await, a promise job, and a function the host calls every frame.
await Promise.resolve();
Promise.resolve(41).then(v => { globalThis.pumped = v + 1; });
globalThis.frame = function frame(layer, n) { // n host calls: n/2 getter + n/2 setter round trips
    for (let i = 0; i < n / 2; i++) layer.x = layer.x + 0.5;
    return layer.x;
};
globalThis.rec = function rec(n) { return n ? rec(n - 1) + 1 : 0; };
globalThis.inf = function inf() { return inf() + 1; };
export const ready = true;
