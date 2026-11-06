// When a child frame gets `resize`, what matchMedia sees in a child frame, and MessageEvent.origin on a file: page.
const frames = async () => {
  for (let i = 0; i < 3; i++) await new Promise((r) => requestAnimationFrame(r));
  await new Promise((r) => setTimeout(r, 100));
};
const out = {};
function blank(width) {
  const f = document.createElement('iframe');
  if (width) f.style.width = width;
  document.body.append(f);
  const log = [];
  f.contentWindow.onresize = () => log.push(f.contentWindow.innerWidth);
  return [f, log];
}
function srcdoc(width, name) {
  const f = document.createElement('iframe');
  if (width) f.style.width = width;
  window[name] = [];
  f.srcdoc = `<script>onresize=function(){parent.${name}.push(innerWidth)}<\/script>`;
  document.body.append(f);
  return new Promise((r) => { f.onload = () => r(f); });
}
const [sized, sizedLog] = blank('100px');
const [plain, plainLog] = blank();
await frames();
out.blankSized = [...sizedLog];
out.blankDefault = [...plainLog];
sized.style.width = '130px';
await frames();
out.blankSizedChanged = [...sizedLog];
const sizedDoc = await srcdoc('100px', 'srcdocLog');
await frames();
out.srcdocSized = [...srcdocLog];
sizedDoc.style.width = '130px';
await frames();
out.srcdocSizedChanged = [...srcdocLog];
await srcdoc(null, 'srcdocDefaultLog');
await frames();
out.srcdocDefault = [...srcdocDefaultLog];
out.parsedBlank = [...parsedLog];

out.mqParse = mqParse;
out.mqLogFirst = [...mqLog];
mq.style.width = '600px';
out.mqKeptNow = mqKept.matches;
out.mqNewNow = mq.contentWindow.matchMedia('(min-width:150px)').matches;
await frames();
out.mqLogAfter = [...mqLog];

out.messageOrigin = await new Promise((resolve) => {
  addEventListener('message', (e) => resolve(e.origin), {once: true});
  postMessage(1, '*');
});
out.selfOrigin = self.origin;
out.childMessageOrigin = await new Promise((resolve) => {
  const f = document.createElement('iframe');
  addEventListener('message', (e) => resolve([e.origin, e.source === f.contentWindow]), {once: true});
  f.srcdoc = "<script>parent.postMessage(1, '*')<\/script>";
  document.body.append(f);
});
return out;
