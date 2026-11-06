// XMLHttpRequest event handler attribute dispatch: a throwing handler is reported at the window and does not stop
// the remaining events (HTML §8.1.7.? "report the exception"; WPT xhr/event-error.any.js).
setup({allow_uncaught_exception: true});
promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), order = [];
    window.addEventListener('error', function(e) { e.preventDefault(); order.push('window.error'); }, {once: true});
    x.onreadystatechange = function() { order.push('rs' + x.readyState); if (x.readyState === 4) throw new Error('handler'); };
    x.onload = function() { order.push('load'); };
    x.onloadend = function() { resolve(order.join(',')); };
    x.open('GET', 'data:,z'); x.send();
  }).then(function(o) { assert_equals(o, 'rs1,rs2,rs3,rs4,window.error,load'); });
}, 'XMLHttpRequest survives a throwing handler');
