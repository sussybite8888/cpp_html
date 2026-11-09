// Chrome's fragments of grids in a multicol container of 100px wide, 50px tall columns (CSS Grid 2 §13). One string per
// case: the markup in the columns, then a line with the rectangles of the grid's fragments (x,y,width,height, ';' between),
// then one with those of each child of the grid that has an id (id=rect/rect...). A case that starts with '!' has block
// items breaking inside, which layout-multicol-fragmentation brings. grid_test.cpp GridFragmentation reads them.
const cases = [
'<div class=g id=g style="grid-template-rows:40px 40px;row-gap:20px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px 30px"><div id=a></div><div id=b></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px 20px;padding:5px;border:2px solid"><div id=a></div><div id=b></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px;height:170px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px 40px"><div id=a style="grid-row:span 2"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:10px 10px"><div id=a></div><div id=b style="break-before:column"></div></div>',
'<div class=g id=g style="grid-template-rows:10px 10px"><div id=a style="break-after:column"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:10px 10px;grid-template-columns:50px 50px"><div id=a></div><div id=b style="break-before:always"></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a></div><div id=b></div></div>',
'<div style="height:30px"></div><div class=g id=g style="grid-template-rows:40px 40px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px;grid-template-columns:50px 50px"><div id=a></div><div id=b style="grid-row:2;grid-column:2"></div><div id=c style="grid-row:1;grid-column:2;height:10px;align-self:end"></div></div>',
'<div class=g id=g style="grid-template-rows:10px 10px;break-inside:avoid"><div id=a></div><div id=b style="break-before:page"></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px;padding-bottom:20px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b style="overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><img id=b style="height:30px;width:10px"></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b style="break-inside:avoid"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;grid-template-columns:50px 50px"><div id=a style="grid-column:span 2"></div><div id=b style="overflow:auto"></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="overflow:auto"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b style="height:10px;align-self:end;overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b style="height:10px;align-self:start;overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px 30px;position:relative"><div id=a></div><div id=b></div><div id=c style="position:absolute;grid-row:3;inset:0"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b class=g style="grid-template-rows:15px 15px"><div id=b1 style="overflow:hidden"></div><div id=b2 style="overflow:auto"></div></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;row-gap:5px"><div id=a style="grid-row:span 2"></div><div id=b style="overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px 20px;grid-template-columns:50px 50px"><div id=a style="grid-row:span 3"></div><div id=b></div><div id=c style="overflow:auto"></div><div id=d></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;padding-top:10px;border-top:5px solid"><div id=a></div><div id=b style="break-before:column"></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px;min-height:200px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px;height:30px"><div id=a></div><div id=b style="overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:50px 30px;row-gap:10px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:120px 20px;row-gap:10px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px;height:150px;align-content:center"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-auto-rows:20px;grid-template-columns:1fr 1fr;row-gap:5px"><div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div><div id=f></div><div id=h></div><div id=i></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b style="margin-top:10px;height:10px;overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;grid-template-columns:50px 50px"><div id=a style="grid-row:span 2;overflow:auto"></div><div id=b></div><div id=c style="overflow:auto"></div></div>',
'<div class=g id=g style="grid-template-rows:20px 20px;padding:40px 0"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;row-gap:15px;position:relative"><div id=a></div><div id=b></div><div id=c style="position:absolute;grid-row:2;top:0;left:0;width:10px;height:10px"></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="grid-row:2"></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="height:10px;align-self:start"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="height:10px;align-self:start;overflow:auto"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="height:60px;align-self:start;overflow:auto"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 60px 20px"><div id=a></div><div id=b style="overflow:auto"></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px 20px"><div id=a></div><div id=b style="overflow:auto;grid-row:span 2"></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px"><div id=a style="height:30px;align-self:end"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px;row-gap:10px"><div id=a style="overflow:auto"></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:20px 80px 20px"><div id=a></div><div id=b style="overflow:auto"></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px;grid-template-columns:50px 50px"><div id=a style="grid-row:span 2;overflow:auto;height:45px"></div><div id=b></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:80px 20px;grid-template-columns:50px 50px"><div id=a style="overflow:auto"></div><div id=c></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px"><div id=a></div><div id=b></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b class=g style="grid-template-rows:15px 15px"><div id=b1 style="overflow:auto"></div><div id=b2 style="overflow:auto"></div></div></div>',
'<div class=g id=g style="grid-template-rows:30px 30px"><div id=a></div><div id=b class=g style="grid-template-rows:15px 15px;align-self:start"><div id=b1 style="overflow:auto"></div><div id=b2 style="overflow:auto"></div></div></div>',
'!<div class=g id=g style="grid-template-rows:40px 40px 40px;height:30px"><div id=a></div><div id=b></div><div id=c></div></div>',
'<div class=g id=g style="grid-template-rows:40px 40px 40px;height:30px"><div id=a style="overflow:auto"></div><div id=b style="overflow:auto"></div><div id=c style="overflow:auto"></div></div>',
'!<div class=g id=g style="grid-template-rows:40px 40px 40px;max-height:60px;padding-bottom:5px"><div id=a></div><div id=b style="overflow:auto"></div><div id=c></div></div>',
'!<div class=g id=g style="grid-template-rows:40px 40px;height:50px"><div id=a></div><div id=b></div></div>',
'!<div class=g id=g style="grid-template-columns:1fr 1fr"><div id=a>one two three four</div><div id=b>x</div></div>',
];
const out = [];
for (const c of cases) {
  const inner = c.startsWith('!') ? c.slice(1) : c;
  document.body.innerHTML = '<div style="columns:4;column-gap:0;column-fill:auto;height:50px;width:400px">' + inner + '</div>';
  const g = document.getElementById('g');
  const rect = (b) => [b.x, b.y, b.width, b.height].map((v) => Math.round(v * 1000) / 1000).join(',');
  const frags = [...g.getClientRects()].map(rect);
  const items = [...g.children].filter((e) => e.id).map((e) => e.id + '=' + [...e.getClientRects()].map(rect).join('/'));
  out.push(c + '\n' + frags.join(';') + '\n' + items.join(';'));
}
return out;
