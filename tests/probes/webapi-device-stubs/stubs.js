// webapi-device-stubs: result or rejection (name and message) of every denial stub, one line per API.
const out = [];
const settle = async (label, fn) => {
  try {
    const v = await fn();
    out.push(label + '\tresolved\t' + (v === undefined ? 'undefined' : typeof v === 'object' && v ? Object.prototype.toString.call(v) + ':' + (v.state ?? '') : JSON.stringify(v)));
  } catch (e) {
    out.push(label + '\trejected\t' + e.name + '\t' + e.message);
  }
};
const sync = (label, fn) => {
  try {
    const v = fn();
    out.push(label + '\treturned\t' + (v === undefined ? 'undefined' : typeof v === 'object' && v ? Object.prototype.toString.call(v) : JSON.stringify(v)));
  } catch (e) {
    out.push(label + '\tthrew\t' + e.name + '\t' + e.message);
  }
};
const cb = (label, fn) => new Promise((resolve) => {
  fn((pos) => { out.push(label + '\tsuccess'); resolve(); },
     (err) => { out.push(label + '\terror\t' + err.code + '\t' + err.message + '\t' + err.PERMISSION_DENIED); resolve(); });
});

await settle('permissions.query geolocation', async () => {
  const s = await navigator.permissions.query({ name: 'geolocation' });
  out.push('  status ' + s.name + ' ' + s.state + ' ' + (s instanceof EventTarget) + ' ' + Object.prototype.toString.call(s));
  return s.state;
});
await settle('permissions.query notifications', async () => (await navigator.permissions.query({ name: 'notifications' })).state);
await settle('permissions.query bogus', () => navigator.permissions.query({ name: 'not-a-permission' }));
await cb('geolocation.getCurrentPosition', (ok, err) => navigator.geolocation.getCurrentPosition(ok, err));
sync('geolocation.watchPosition id', () => { const id = navigator.geolocation.watchPosition(() => {}, () => {}); navigator.geolocation.clearWatch(id); return typeof id; });
sync('Notification.permission', () => Notification.permission);
await settle('Notification.requestPermission', () => Notification.requestPermission());
sync('Notification.maxActions', () => Notification.maxActions);
sync('new Notification', () => new Notification('x'));
sync('navigator.vibrate', () => navigator.vibrate(100));
await settle('clipboard.readText', () => navigator.clipboard.readText());
await settle('clipboard.writeText', () => navigator.clipboard.writeText('x'));
sync('document.fullscreenElement', () => document.fullscreenElement);
await settle('requestFullscreen', () => document.documentElement.requestFullscreen());
await settle('exitFullscreen', () => document.exitFullscreen());
out.push('isSecureContext\t' + isSecureContext);
await settle('requestPointerLock', () => document.documentElement.requestPointerLock());
sync('screen.orientation.type', () => screen.orientation.type);
sync('screen.orientation.angle', () => screen.orientation.angle);
await settle('screen.orientation.lock', () => screen.orientation.lock('landscape'));
sync('screen.orientation.unlock', () => screen.orientation.unlock());
sync('createEvent DeviceMotionEvent', () => document.createEvent('DeviceMotionEvent').constructor.name);
sync('createEvent DeviceOrientationEvent', () => document.createEvent('DeviceOrientationEvent').constructor.name);
return out.join('\n');
