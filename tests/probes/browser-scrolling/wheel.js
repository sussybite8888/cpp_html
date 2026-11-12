// Wheel scrolling and chaining: the scroll offsets after each wheel event of wheel.json (input events replay in the engine
// through ScrollManager::scrollByWheel).
await new Promise((r) => setTimeout(r, 400));
// One line per wheel event: x,y,deltaX,deltaY,shift | page x,y | each box's x,y
return window.__snapshots.map((s) => s.at.join(',') + '|' + s.page.join(',') + '|' + s.boxes.map((b) => b.join(',')).join(';'));
