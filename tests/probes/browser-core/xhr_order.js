// ARCHITECTURE.md §8.3: a 3 s timer and a 50 ms XHR started together, under Chrome's pauseIfNetworkFetchesPending. Run on a
// page of tools/http_test_server.py (src/browser/test/browser_core_test.cpp runs the same body against this result).
var log = []; var start = performance.now();
var timer = new Promise(function (done) { setTimeout(function () { log.push('timer'); done(); }, 3000); });
var xhr = new XMLHttpRequest();
var loaded = new Promise(function (done) { xhr.onload = function () { log.push('xhr'); log.push(xhr.status); done(); }; });
xhr.open('GET', '/slow?ms=50'); xhr.send();
await Promise.all([timer, loaded]);
return {log: log, elapsedAboutThreeSeconds: Math.abs(performance.now() - start - 3000) < 100};
