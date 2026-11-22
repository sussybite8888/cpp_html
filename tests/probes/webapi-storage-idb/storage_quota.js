// webapi-storage-idb: the exact localStorage quota boundary (UTF-16 code units of key + value) and the error.
const out = {};
localStorage.clear();
function fits(n) { localStorage.clear(); try { localStorage.setItem('k', 'x'.repeat(n)); return true; } catch (e) { return false; } }
let lo = 1, hi = 6 * 1024 * 1024;
while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (fits(mid)) lo = mid; else hi = mid - 1; }
out.maxValueChars = lo;
localStorage.clear();
try { localStorage.setItem('k', 'x'.repeat(lo + 1)); } catch (e) { out.err = [e.name, e.message, e.code, e instanceof DOMException]; }
// two keys: total accounting
localStorage.clear();
localStorage.setItem('a', 'x'.repeat(lo - 1000));
try { localStorage.setItem('b', 'y'.repeat(2000)); out.second = 'ok'; } catch (e) { out.second = e.name; }
localStorage.clear();
// replacing a value: accounting of the old one
localStorage.setItem('a', 'x'.repeat(lo));
try { localStorage.setItem('a', 'y'.repeat(lo)); out.replace = 'ok'; } catch (e) { out.replace = e.name; }
localStorage.clear();
// value with astral chars (2 code units each)
try { localStorage.setItem('k', '\u{1F600}'.repeat(Math.floor(lo / 2))); out.astral = 'ok'; } catch (e) { out.astral = e.name; }
localStorage.clear();
// sessionStorage quota is independent
try { sessionStorage.setItem('k', 'x'.repeat(lo)); out.session = 'ok'; } catch (e) { out.session = e.name; }
sessionStorage.clear();
return out;
