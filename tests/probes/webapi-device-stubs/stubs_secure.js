// webapi-device-stubs, secure context (stubs_secure.html is loaded from file:, which Chrome treats as secure).
// Clipboard, geolocation and permissions answers; one line per call. Captured with Chrome 159.
const out = [];
const settle = async (label, fn) => {
  try {
    const v = await fn();
    out.push(label + '\tresolved\t' + (v === undefined ? 'undefined' : JSON.stringify(v)));
  } catch (e) {
    out.push(label + '\trejected\t' + e.name + '\t' + e.message);
  }
};
out.push('isSecureContext\t' + isSecureContext);
out.push('clipboard\t' + typeof navigator.clipboard + '\t' + (navigator.clipboard && Object.prototype.toString.call(navigator.clipboard)));
await settle('clipboard.readText', () => navigator.clipboard.readText());
await settle('clipboard.read', () => navigator.clipboard.read());
await settle('clipboard.writeText', () => navigator.clipboard.writeText('x'));
await settle('clipboard.write empty', () => navigator.clipboard.write([]));
await settle('permissions.query geolocation', async () => (await navigator.permissions.query({ name: 'geolocation' })).state);
await settle('permissions.query camera', async () => { const s = await navigator.permissions.query({ name: 'camera' }); return [s.name, s.state]; });
await settle('permissions.query push', () => navigator.permissions.query({ name: 'push' }));
await settle('permissions.query push visible', async () => { const s = await navigator.permissions.query({ name: 'push', userVisibleOnly: true }); return [s.name, s.state]; });
await settle('permissions.query usb', () => navigator.permissions.query({ name: 'usb' }));
await new Promise((resolve) => navigator.geolocation.getCurrentPosition(() => { out.push('geolocation\tsuccess'); resolve(); },
  (err) => { out.push('geolocation\terror\t' + err.code + '\t' + err.message); resolve(); }));
return out.join('\n');
