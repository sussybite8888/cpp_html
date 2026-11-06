// Where absolutely positioned children of flex containers go with auto insets: which edge of the box the static position stands
// for (flex_test.cpp FlexStaticPosition reads these numbers).
const containers = ["", "justify-content:center", "justify-content:flex-end", "justify-content:end", "justify-content:space-between", "justify-content:space-around", "justify-content:space-evenly", "justify-content:left", "justify-content:right", "align-items:center", "align-items:flex-end", "align-items:end", "align-items:baseline", "align-items:last baseline", "align-items:stretch", "flex-direction:row-reverse", "flex-direction:row-reverse;justify-content:flex-end", "flex-direction:row-reverse;justify-content:center", "flex-direction:column", "flex-direction:column;justify-content:center;align-items:center", "flex-direction:column;justify-content:flex-end;align-items:flex-end", "flex-direction:column-reverse", "flex-direction:column-reverse;justify-content:flex-end", "flex-wrap:wrap-reverse", "flex-wrap:wrap-reverse;align-items:flex-start", "flex-wrap:wrap-reverse;align-items:flex-end", "flex-wrap:wrap-reverse;align-items:center", "flex-wrap:wrap;align-content:center", "flex-wrap:wrap;align-content:flex-end", "direction:rtl", "direction:rtl;justify-content:flex-end", "direction:rtl;flex-direction:column", "direction:rtl;align-items:center", "writing-mode:vertical-rl", "writing-mode:vertical-rl;justify-content:flex-end;align-items:flex-end", "writing-mode:vertical-lr;flex-direction:column", "writing-mode:vertical-lr;flex-direction:column;justify-content:center", "display:-webkit-box;-webkit-box-pack:end", "display:-webkit-box;-webkit-box-align:center", "display:-webkit-box;-webkit-box-orient:vertical;-webkit-box-pack:center", "display:-webkit-box;-webkit-box-direction:reverse"];
const children = ["", "margin:3px", "margin:auto", "left:5px", "bottom:5px", "height:auto;width:auto"];
const cases = [];
for (const c of containers) {
  for (const k of children)
    cases.push(`<div id=c style="display:flex;position:relative;width:100px;height:60px;padding:1px 2px 3px 4px;box-sizing:border-box;${c}"><div id=i style="width:10px;height:10px"></div><div id=o style="position:absolute;width:5px;height:5px;${k}">x</div></div>`);
}
const style = document.createElement('style');
style.textContent = 'body{margin:0;font:10px/10px monospace}';
document.head.appendChild(style);
const out = [];
for (const c of cases) {
  document.body.innerHTML = c;
  const r = {};
  for (const e of document.body.querySelectorAll('[id]')) {
    const b = e.getBoundingClientRect();
    r[e.id] = [b.x, b.y, b.width, b.height];
  }
  out.push(JSON.stringify({c, r}));  // one line per case in the captured file
}
document.body.innerHTML = '';
return out;
