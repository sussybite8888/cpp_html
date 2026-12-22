// webapi-device-stubs: every PermissionName Chrome 159 knows, plus invalid names and push/sysex/extra descriptor members.
// Secure page (stubs_secure.html) -> names.chrome.json; insecure data: URL -> names_insecure.chrome.json.
const names = ['accelerometer','ambient-light-sensor','background-fetch','background-sync','bluetooth','camera','captured-surface-control','clipboard-read','clipboard-write','compute-pressure','device-info','display-capture','file-system-access','fullscreen','geolocation','gyroscope','hid','idle-detection','keyboard-lock','local-fonts','magnetometer','microphone','midi','nfc','notifications','payment-handler','persistent-storage','pointer-lock','push','screen-wake-lock','serial','speaker-selection','storage-access','top-level-storage-access','usb','window-management','window-placement','xr-spatial-tracking','local-network-access','sensors','bogus','','clipboard_read','Camera'];
const out = [];
for (const n of names) {
  try { const s = await navigator.permissions.query({ name: n }); out.push(JSON.stringify(n) + ' ok ' + s.name + ' ' + s.state); }
  catch (e) { out.push(JSON.stringify(n) + ' rej ' + e.name + ' | ' + e.message); }
}
for (const d of [{name:'push'},{name:'push',userVisibleOnly:true},{name:'midi',sysex:true},{name:'camera',extra:1}]) {
  try { const s = await navigator.permissions.query(d); out.push('desc ' + JSON.stringify(d) + ' ok ' + s.name + ' ' + s.state); }
  catch (e) { out.push('desc ' + JSON.stringify(d) + ' rej ' + e.name + ' | ' + e.message); }
}
try { await navigator.permissions.query({}); } catch (e) { out.push('missing rej ' + e.name + ' | ' + e.message); }
try { await navigator.permissions.query(); } catch (e) { out.push('noarg rej ' + e.name + ' | ' + e.message); }
try { await navigator.permissions.query(null); } catch (e) { out.push('null rej ' + e.name + ' | ' + e.message); }
try { await navigator.permissions.query({ get name() { throw new RangeError('boom'); } }); } catch (e) { out.push('getter rej ' + e.name + ' | ' + e.message); }
out.push('isSecureContext ' + isSecureContext);
out.push('clip ' + typeof navigator.clipboard);
return out.join('\n');
