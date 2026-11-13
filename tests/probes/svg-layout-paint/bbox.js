var d = document.createElement('div');
d.innerHTML = '<svg><defs><symbol id="s" viewBox="0 0 10 10"><rect width="10" height="10"/></symbol></defs><use id="u" href="#s" width="50" height="50"/><svg id="n" x="5" width="40" height="40" viewBox="0 0 10 10"><rect width="10" height="10"/></svg></svg>';
document.body.appendChild(d);
await new Promise(r => setTimeout(r, 50));
var u = d.querySelector('#u').getBBox(), n = d.querySelector('#n').getBBox();
var r = document.createElementNS('http://www.w3.org/2000/svg','rect'); r.setAttribute('width','7'); r.setAttribute('height','3');
var dn = document.createElementNS('http://www.w3.org/2000/svg','rect'); dn.setAttribute('width','7'); dn.setAttribute('height','3'); dn.style.display='none'; d.firstChild.appendChild(dn);
return {use: [u.x,u.y,u.width,u.height], nested: [n.x,n.y,n.width,n.height], detached: r.getBBox().width, displayNone: dn.getBBox().width};
