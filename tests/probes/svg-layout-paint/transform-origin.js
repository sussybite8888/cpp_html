// Chrome probe: computed transform-origin of SVG elements (Blink's svg.css `*:not(svg), *:not(foreignObject) > svg`).
var d = document.createElement('div');
d.innerHTML = '<svg id="o" width="100" height="100"><g id="g"><rect id="r" width="10" height="10"/></g><svg id="n"></svg>' +
  '<foreignObject width="50" height="50"><svg id="f" xmlns="http://www.w3.org/2000/svg"></svg></foreignObject></svg>';
document.body.appendChild(d);
var o = {};
for (const id of ['o', 'g', 'r', 'n', 'f']) o[id] = getComputedStyle(d.querySelector('#' + id)).transformOrigin;
return o;
