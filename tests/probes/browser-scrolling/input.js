// Keyboard and wheel scrolling: the scrollY samples per frame and the events, after the --input events in input.json
// (arrow down, page down, end, a wheel tick). Compare the distances and the animation shapes.
await new Promise((r) => setTimeout(r, 300));
const log = window.__log;
const moves = [];
let last = 0;
for (const [t, y] of log) { if (y !== last) { moves.push([t, y]); last = y; } }
return {moves, events: window.__events};
