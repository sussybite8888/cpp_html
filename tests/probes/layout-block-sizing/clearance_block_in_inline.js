// Chrome's rectangles for the end margins of a box whose last child clears floats, for blocks in inlines at the start of
// their parent, and for the positions around them (block_test.cpp BlockFlowClearance and BlockInInline read these numbers).
const cases = [
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:10px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:30px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:29px\"></div><div style=\"height:20px;margin-bottom:30px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:31px\"></div><div style=\"height:20px;margin-bottom:30px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:1px\"></div><div style=\"height:20px;margin-bottom:2px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:3px\"></div><div style=\"height:20px;margin-bottom:2px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:5px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:15px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:15px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:9px\"></div><div style=\"height:20px;margin-bottom:0px\"></div><div id=z style=\"clear:both;margin-bottom:10px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:-5px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:29px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:-5px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:-5px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:15px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin:12px 0 30px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both\"><div id=y style=\"margin:8px 0\"></div></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both\"><div id=y style=\"margin:15px 0\"></div></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:3px\"><div id=y style=\"margin:8px 0\"></div></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div><div id=y style=\"margin-bottom:3px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:9px\"></div><div id=y style=\"margin-bottom:3px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=y style=\"margin-bottom:13px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div><div id=y style=\"overflow:hidden\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:6px\"></div><div id=y style=\"height:7px;margin-top:8px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div>text</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=w><div id=z style=\"clear:both;margin-bottom:6px\"></div></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"padding-bottom:1px\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:15px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"min-height:50px\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"height:25px\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-bottom:7px\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"overflow:hidden\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-bottom:6px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=o><div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;\"></div></div><div id=y style=\"margin-top:3px;height:1px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:both;overflow:hidden;height:0\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><div style=\"float:right;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div><div id=z style=\"clear:left\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=c><div><div style=\"float:left;width:10px;height:11px\"></div><div style=\"height:20px;margin-bottom:10px\"></div></div><div id=z style=\"clear:both;\"></div></div><div id=n style=\"height:5px\"></div>",
"<style>.cf::after{content:\"\";display:block;clear:both}</style><div id=c class=cf><div style=\"float:left;width:10px;height:40px\"></div><p id=x style=\"margin:16px 0\">a</p><p id=y style=\"margin:16px 0\">b</p></div><div id=n style=\"height:5px\"></div>",
"<div id=x style=\"height:10px\"></div><div style=\"float:left;width:10px;height:11px\"></div><div id=z style=\"clear:both;margin-top:20px;margin-bottom:3px\"></div><div id=y style=\"height:1px\"></div>",
"<div id=p style=\"height:30px\"><div style=\"float:left;width:10px;height:37px\"></div></div><div id=c style=\"margin-top:2px\"><div id=s style=\"margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:-5px;margin-bottom:4px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:30px\"><div style=\"float:left;width:10px;height:42px\"></div></div><div id=c style=\"margin-top:2px\"><div id=s style=\"margin-bottom:10px\"></div><div id=z style=\"clear:both;margin-top:-5px\"></div><div id=y style=\"height:3px\"></div></div><div id=n style=\"height:5px\"></div>",
"<div style=\"float:left;width:20px;height:1px\"></div><div style=\"float:right;width:20px;height:25px\"></div><div id=c style=\"clear:both;height:5px\"><div id=a><div id=b style=\"height:20px\"><div id=z style=\"margin-top:3px;margin-bottom:20px;clear:left\"></div><div id=y style=\"margin-top:3px;height:10px;overflow:hidden\"></div></div></div></div>",
"<div id=x style=\"height:5px\"></div><div style=\"float:left;width:10px;height:4px\"></div><div id=c style=\"clear:both;padding-top:1px\"><div style=\"height:2px;margin-bottom:-5px\"></div><div id=z style=\"margin-top:3px\"></div><div id=y style=\"height:1px\"></div></div>",
"<div style=\"float:left;width:10px;height:16px\"></div><div style=\"float:right;width:10px;height:25px\"></div><div id=c style=\"height:20px\"><div id=z style=\"margin-top:20px;clear:left\"><div id=y style=\"clear:both;height:30px\"></div></div></div>",
"<div id=x style=\"height:100px\"></div><div style=\"float:right;width:10px;height:11px\"></div><div id=z style=\"clear:both;margin-top:20px;margin-bottom:3px\"></div><div id=y style=\"height:1px\"></div>",
"<div id=x style=\"height:10px\"></div><div style=\"float:left;width:10px;height:16px\"></div><div id=c style=\"clear:both;margin-top:12px;height:30px\"><div id=z style=\"margin-top:12px;clear:both;height:30px;padding-top:1px;overflow:hidden\"></div></div>",
"<body id=body><a id=a><h1 id=h style=\"margin:21.44px 0;font-size:32px\">Title</h1></a><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><a id=a><h1 id=h style=\"margin:21.44px 0;height:20px\">T</h1></a></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><span id=a><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><span id=a><div id=h style=\"margin:10px 0\">x</div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c> <span id=a> <div id=h style=\"margin:10px 0\">x</div> </span> </div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\">head<span id=a><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"\"><span id=a><div id=h style=\"margin:10px 0\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:3px\"><span id=a><div id=h style=\"margin:10px 0\"></div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:3px\"><span id=a><div id=h style=\"margin:10px 0\"></div><div id=y style=\"margin:12px 0\"></div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:3px\"><span id=a><div id=h style=\"margin:10px 0\"></div> <div id=y style=\"margin:12px 0;height:5px\"></div> </span> tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:3px\"><span id=a><div id=h style=\"margin:10px 0\"></div><b>x</b><div id=y style=\"margin:12px 0;height:5px\"></div></span> tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:3px\"><span id=a><div id=h style=\"margin:10px 0\"></div><span></span><div id=y style=\"margin:12px 0;height:5px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"padding-top:1px\"><span id=a><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"overflow:hidden\"><span id=a><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a style=\"padding:5px\"><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a style=\"background:red\"><div id=h style=\"margin:10px 0\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a><div id=f style=\"float:left;width:10px;height:10px\"></div><div id=h style=\"margin:40px 0;height:5px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a><div id=f style=\"float:left;width:10px;height:10px\"></div><div id=h style=\"margin:40px 0;clear:left;height:5px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a><div id=h style=\"margin:40px 0\"></div><div id=f style=\"float:left;width:10px;height:10px\"></div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a><div id=h style=\"margin:40px 0;overflow:hidden;height:5px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px\"><span id=a><div id=h style=\"margin:40px 0\"> <div id=y style=\"margin:50px 0;height:1px\"></div></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px;margin-bottom:7px\"><span id=a><div id=h style=\"margin:40px 0;height:5px\"></div></span><br></div><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"margin-top:30px;margin-bottom:7px\"><br><span id=a><div id=h style=\"margin:40px 0;height:5px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<ul id=u style=\"margin:30px 0;padding:0 40px\"><li id=c><a id=a><h3 id=h style=\"margin:20px 0\">T</h3></a></li></ul><div id=n style=\"height:5px\"></div>",
"<ul id=u style=\"margin:30px 0;padding:0 40px\"><li id=c style=\"list-style-position:inside\"><a id=a><h3 id=h style=\"margin:20px 0\">T</h3></a></li></ul><div id=n style=\"height:5px\"></div>",
"<div id=c style=\"float:left\"><a id=a><div id=h style=\"margin:40px 0;height:5px\"></div></a></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:40px\"></div></div><div id=c style=\"clear:left\"><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:15px\"></div></div><div id=c style=\"clear:left;margin-top:3px\"><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\">x</div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:15px\"></div></div><div id=c style=\"clear:left;margin-top:8px\"><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:5px\"></div></div><div id=c style=\"clear:left\"><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\">x</div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:40px\"></div></div><div id=c style=\"clear:left\"><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\"></div></span></div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:40px\"></div></div><div id=c style=\"clear:left\"><span id=a><div id=h style=\"margin-bottom:3px\"></div></span>tail</div><div id=n style=\"height:5px\"></div>",
"<div id=p style=\"height:10px\"><div style=\"float:left;width:10px;height:40px\"></div></div><div id=o style=\"clear:left\"><div id=c><span id=a><div id=h style=\"margin-top:20px;margin-bottom:3px\">x</div></span></div></div><div id=n style=\"height:5px\"></div>",
"<div id=f style=\"float:left;width:10px;height:100px\"></div><div id=c style=\"clear:left;margin-top:30px\"><a id=a><div id=h style=\"margin:40px 0;height:5px\"></div></a></div><div id=n style=\"height:5px\"></div>",
"<div id=x style=\"height:40px\"><div style=\"float:left;width:10px;height:50px\"></div><div style=\"height:10px\"></div></div><div style=\"float:left;width:10px;height:5px\"></div><div id=c><span id=a><div id=f style=\"float:right;width:10px;height:5px;margin-top:0\"></div><div id=h style=\"height:5px\"></div></span></div>",
"<div style=\"height:20px\"></div><div id=c style=\"margin-bottom:-5px\"><div id=x style=\"float:left;width:10px;height:11px\"></div></div><span><div id=f style=\"float:right;width:20px;height:1px\"></div><div id=h style=\"height:20px\"></div></span>"
];
const out = [];
const pre = "<!doctype html><html><meta charset=utf-8><style>body{margin:0;font:16px/20px Helvetica}</style><body>";
for (const c of cases) {
  const f = document.createElement('iframe');
  f.style = 'width:1280px;height:720px;border:0';
  document.documentElement.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write(pre + c);
  d.close();
  const r = {};
  for (const e of d.querySelectorAll('[id]')) {
    const b = e.getBoundingClientRect();
    r[e.id] = [b.x, b.y, b.width, b.height];
  }
  out.push({c, r});
  f.remove();
}
return out;
