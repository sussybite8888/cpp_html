// Inline script errors and event handler content attributes on handlers.html (HTML §8.1.4.6, §8.1.8.1).
// The parts that need DOM bindings (addEventListener, getElementById, dispatchEvent) run when they exist.
test(() => {
  assert_true(window.__afterError, "the page's next script ran after the error");
}, "an inline script error does not stop the page");

if (typeof window.addEventListener === "function") {
  test(() => {
    assert_equals(window.__errors.length, 1);
    assert_equals(window.__errors[0][1], 9, "the document line of the throwing statement");
  }, "an inline script's error reports its document line");
}

if (typeof document !== "undefined" && document && typeof document.getElementById === "function" &&
    typeof Event === "function") {
  // getElementById returns null for <form> and <button> until html-elements-core binds HTML elements.
  test_skip_until("html-elements-core", () => {
    const form = document.getElementById("f");
    let submitted = 0;
    form.submit = () => { submitted++; };
    const click = new Event("click", { cancelable: true });
    document.getElementById("b").dispatchEvent(click);
    assert_equals(submitted, 1, "onclick=\"submit()\" calls the form's submit");
    assert_equals(window.__clicked, "b");
    assert_true(click.defaultPrevented, "return false cancels");
  }, "onclick=\"submit()\" inside a form calls the form's submit");
}
