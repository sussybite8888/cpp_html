// HTMLMediaElement DOM without decoders: Chrome's behaviour for unsupported sources (HTML §4.8.11-§4.8.12).
var ROOT = document.body || document.documentElement;
function connected(name, fn) { if (ROOT) test(fn, name); else test_skip_until('html-elements-core', name, fn); }
function connected_async(name, fn) { if (ROOT) async_test(fn, name); else test_skip_until('html-elements-core', name, function() {}); }

test(function() {
  assert_equals(HTMLMediaElement.NETWORK_EMPTY, 0); assert_equals(HTMLMediaElement.NETWORK_NO_SOURCE, 3);
  assert_equals(HTMLMediaElement.HAVE_NOTHING, 0); assert_equals(HTMLMediaElement.HAVE_ENOUGH_DATA, 4);
  assert_equals(MediaError.MEDIA_ERR_SRC_NOT_SUPPORTED, 4);
  var v = document.createElement('video');
  assert_true(v instanceof HTMLVideoElement); assert_true(v instanceof HTMLMediaElement);
  assert_equals(v.networkState, 0); assert_equals(v.readyState, 0);
  assert_equals(v.paused, true); assert_equals(v.ended, false); assert_equals(v.seeking, false);
  assert_true(isNaN(v.duration)); assert_equals(v.currentTime, 0);
  assert_equals(v.volume, 1); assert_equals(v.muted, false); assert_equals(v.defaultMuted, false);
  assert_equals(v.playbackRate, 1); assert_equals(v.defaultPlaybackRate, 1); assert_equals(v.preservesPitch, true);
  assert_equals(v.error, null); assert_equals(v.currentSrc, ''); assert_equals(v.preload, 'metadata');
  assert_equals(v.canPlayType('video/mp4'), ''); assert_equals(v.canPlayType('audio/mpeg; codecs="mp3"'), '');
  assert_equals(v.videoWidth, 0); assert_equals(v.videoHeight, 0);
  assert_equals(v.buffered.length, 0); assert_equals(v.played.length, 0); assert_equals(v.seekable.length, 0);
  assert_throws_dom('IndexSizeError', function() { v.buffered.start(0); });
  assert_throws_dom('IndexSizeError', function() { v.buffered.end(0); });
}, 'video defaults');

test(function() {
  var v = document.createElement('video');
  assert_throws_dom('IndexSizeError', function() { v.volume = 1.5; });
  assert_throws_dom('IndexSizeError', function() { v.volume = -0.1; });
  v.volume = 0.25; assert_equals(v.volume, 0.25);
  v.muted = true; assert_equals(v.muted, true); v.setAttribute('muted', ''); assert_equals(v.defaultMuted, true);
  v.currentTime = 7; assert_equals(v.currentTime, 7, 'with HAVE_NOTHING the default playback start position is returned');
  v.autoplay = true; v.loop = true; v.controls = true;
  assert_true(v.hasAttribute('autoplay') && v.hasAttribute('loop') && v.hasAttribute('controls'));
  v.preload = ''; assert_equals(v.preload, 'auto'); v.preload = 'NONE'; assert_equals(v.preload, 'none'); v.preload = 'x'; assert_equals(v.preload, 'metadata');
  v.crossOrigin = 'anonymous'; assert_equals(v.crossOrigin, 'anonymous');
  v.playsInline = true; assert_true(v.hasAttribute('playsinline'));
  v.poster = 'p.png'; assert_equals(v.getAttribute('poster'), 'p.png');
  v.width = 320; v.height = 240; assert_equals(v.getAttribute('width'), '320');
  assert_equals(v.loading, 'eager');
  v.playbackRate = 2; assert_equals(v.playbackRate, 2);
}, 'media attribute reflection and ranges');

promise_test(function() {
  var v = document.createElement('video');
  return v.play().then(function() { assert_unreached('play() must reject'); }, function(e) {
    assert_true(e instanceof DOMException);
    assert_equals(e.name, 'NotSupportedError');
    assert_equals(e.message, 'The element has no supported sources.');
    assert_equals(v.paused, true);
    v.pause();
  });
}, 'play() rejects with NotSupportedError');

connected_async('an unsupported src fires loadstart then error with MEDIA_ERR_SRC_NOT_SUPPORTED', function(t) {
  var v = document.createElement('video');
  var events = [];
  ['loadstart', 'error', 'abort', 'emptied'].forEach(function(n) { v.addEventListener(n, function() { events.push(n); }); });
  v.addEventListener('error', t.step_func_done(function() {
    assert_array_equals(events, ['loadstart', 'error']);
    assert_equals(v.error.code, 4);
    assert_true(v.error instanceof MediaError);
    assert_equals(v.networkState, 3);
    assert_equals(v.readyState, 0);
  }));
  v.src = 'movie.mp4';
  ROOT.appendChild(v);
});

connected_async('<source> children each get an error event', function(t) {
  var a = document.createElement('audio'), s1 = document.createElement('source'), s2 = document.createElement('source');
  s1.src = 'a.ogg'; s2.src = 'b.mp3'; s2.type = 'audio/mpeg';
  var seen = [];
  s1.addEventListener('error', function() { seen.push('s1'); });
  s2.addEventListener('error', t.step_func_done(function() {
    seen.push('s2');
    assert_array_equals(seen, ['s1', 's2']);
    assert_equals(a.error, null, 'failed <source> candidates do not set the element error');
    assert_equals(a.networkState, 3);
  }));
  a.addEventListener('error', t.unreached_func('the media element itself gets no error event'));
  a.append(s1, s2);
  ROOT.appendChild(a);
});

test(function() {
  var a = new Audio('t.mp3');
  assert_true(a instanceof HTMLAudioElement);
  assert_equals(a.getAttribute('preload'), 'auto'); assert_equals(a.getAttribute('src'), 't.mp3');
  assert_equals(Audio.length, 0);
  var s = document.createElement('source');
  s.src = 'x.mp4'; s.type = 'video/mp4'; s.media = 'screen'; s.srcset = 'a 1x'; s.sizes = '5px'; s.width = 3; s.height = 4;
  assert_equals(s.getAttribute('type'), 'video/mp4'); assert_equals(s.width, 3);
}, 'Audio() factory and HTMLSourceElement reflection');

test(function() {
  var v = document.createElement('video');
  var tr = document.createElement('track');
  assert_true(tr instanceof HTMLTrackElement);
  assert_equals(HTMLTrackElement.LOADED, 2);
  assert_equals(tr.kind, 'subtitles'); tr.kind = 'captions'; assert_equals(tr.kind, 'captions'); tr.kind = 'zzz'; assert_equals(tr.kind, 'metadata');
  tr.label = 'En'; tr.srclang = 'en'; tr.default = true; tr.src = 't.vtt';
  assert_equals(tr.readyState, 0);
  assert_true(tr.track instanceof TextTrack);
  assert_equals(tr.track.label, 'En'); assert_equals(tr.track.language, 'en'); assert_equals(tr.track.mode, 'disabled');
  assert_equals(tr.track, tr.track, 'the same TextTrack each time');
  v.append(tr);
  assert_equals(v.textTracks.length, 1); assert_equals(v.textTracks[0], tr.track);
  var added = v.addTextTrack('chapters', 'C', 'fr');
  assert_equals(v.textTracks.length, 2); assert_equals(added.kind, 'chapters'); assert_equals(added.mode, 'hidden');
  assert_equals(tr.track.cues, null, 'a disabled track has null cues'); assert_equals(added.cues.length, 0); assert_equals(added.activeCues.length, 0);
  assert_equals(added.cues.getCueById('x'), null);
  assert_equals(v.textTracks.getTrackById(''), v.textTracks[0]);
  tr.remove();
  assert_equals(v.textTracks.length, 1);
  assert_equals(v.audioTracks.length, 0); assert_equals(v.videoTracks.length, 0); assert_equals(v.videoTracks.selectedIndex, -1);
  assert_throws_js(TypeError, function() { v.addTextTrack('bogus'); });
  assert_equals(v.audioTracks.getTrackById('x'), null);
}, 'track elements and TextTrackList');
